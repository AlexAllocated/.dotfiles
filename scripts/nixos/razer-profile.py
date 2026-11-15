#!/usr/bin/env python3

import argparse
from contextlib import closing
import errno
import fcntl
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import uuid


class MouseInterfaceUnavailable(RuntimeError):
    pass


class ProfilePreparationFailed(RuntimeError):
    def __init__(self, error, mouse_attempted):
        super().__init__(str(error))
        self.mouse_attempted = mouse_attempted


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def run(*command):
    result = subprocess.run(command, text=True, capture_output=True, timeout=45)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or result.stdout.strip() or repr(command))
    return result.stdout.strip()


def bus(method, signature=None, *args):
    command = ["busctl", "--system", "call", "inputremapper.Control",
               "/inputremapper/Control", "inputremapper.Control", method]
    if signature:
        command.extend([signature, *args])
    return run(*command)


def selected(state, manifest):
    try:
        value = (state / "current").read_text().strip()
    except FileNotFoundError:
        value = "DEFAULT"
    return value if value in manifest["profiles"] else "DEFAULT"


def connected(manifest, available):
    result = {}
    for kind, name in manifest["devices"].items():
        aliases = [name]
        if kind == "mouse":
            aliases.append("Razer Razer Basilisk V3 Pro 35K")
        for alias in aliases:
            if alias in available:
                result[kind] = alias
                break
    return result


def mouse_interfaces(group):
    from evdev import InputDevice, list_devices

    result = []
    for path in list_devices():
        try:
            with closing(InputDevice(path)) as device:
                if device.name == group:
                    capabilities = device.capabilities(absinfo=False)
                    identity = hashlib.md5((str(capabilities) + device.name).encode()).hexdigest()
                    result.append((capabilities, identity))
        except OSError as error:
            # Rebinding HID recreates event nodes before udev has assigned
            # their permissions. Another device can also disappear mid-scan.
            if error.errno not in (errno.ENOENT, errno.ENODEV, errno.EACCES):
                raise
    return result


def bind_mouse_inputs(mappings, interfaces):
    for mapping in mappings:
        for event in mapping["input_combination"]:
            candidates = [(caps, identity) for caps, identity in interfaces
                          if event["code"] in caps.get(event["type"], [])]
            if not candidates:
                raise MouseInterfaceUnavailable(f"Mouse interface unavailable for {event}")
            keyboard = event["type"] == 1 and event["code"] < 256
            candidates.sort(key=lambda pair: (
                (17 in pair[0]) != keyboard,
                not {0, 1}.issubset(pair[0].get(2, [])) if not keyboard else False,
            ))
            event["origin_hash"] = candidates[0][1]
    return mappings


def bind_mouse_presets(folder, group, timeout=10):
    # libusb releases and reattaches the input driver when the hardware
    # command exits. Wait for accessible event nodes and their capabilities,
    # without reprogramming the mouse or starting a rollback while udev settles.
    deadline = time.monotonic() + timeout
    while True:
        interfaces = mouse_interfaces(group)
        try:
            presets = {
                preset: bind_mouse_inputs(json.loads(preset.read_text()), interfaces)
                for preset in folder.glob("*.json")
            }
            break
        except MouseInterfaceUnavailable as error:
            if time.monotonic() >= deadline:
                raise MouseInterfaceUnavailable(
                    f"Mouse interfaces did not become ready within {timeout}s: {error}"
                ) from error
            time.sleep(.1)
    for preset, mappings in presets.items():
        preset.write_text(json.dumps(mappings, indent=2))


def prepare(source, state, manifest, name, devices):
    transaction = state / "transactions" / uuid.uuid4().hex
    transaction.mkdir(parents=True, mode=0o700)
    shutil.copytree(source, transaction / "source")
    for kind, group in devices.items():
        folder = source / "presets" / manifest["devices"][kind]
        target = transaction / "presets" / group
        target.mkdir(parents=True)
        for preset in folder.glob("*.json"):
            value = preset.read_text().replace("razer_hypershift", f"razer_hypershift_{transaction.name}")
            (target / preset.name).write_text(value)
    (transaction / "config.json").write_text(json.dumps({
        "version": "2.2.0", "autoload": dict.fromkeys(devices.values(), name)
    }))
    return transaction


def bind_keypad_thumb_presets(folder, group):
    # Tartarus Pro's main keys use the multifunction interface, but its
    # thumb controls emit on the boot keyboard interface. Both advertise
    # these keycodes, so Input Remapper's fallback can pick the wrong one.
    interfaces = mouse_interfaces(group)
    presets = {}
    for preset in folder.glob("*.json"):
        presets[preset] = bind_keypad_thumb_inputs(json.loads(preset.read_text()), interfaces)
    for preset, mappings in presets.items():
        preset.write_text(json.dumps(mappings, indent=2))


def bind_keypad_thumb_inputs(mappings, interfaces):
    interfaces = [(caps, identity) for caps, identity in interfaces if 17 in caps]
    for mapping in mappings:
        for event in mapping["input_combination"]:
            if event["type"] == 1 and event["code"] in (56, 103, 105, 106, 108):
                candidates = [identity for caps, identity in interfaces
                              if event["code"] in caps.get(1, [])]
                if len(candidates) != 1:
                    raise RuntimeError(f"Tartarus thumb keyboard interface unavailable or ambiguous for {event}")
                event["origin_hash"] = candidates[0]
    return mappings


def tree_fingerprint(root):
    digest = hashlib.sha256()
    files = sorted(path for path in root.rglob("*") if path.is_file())
    if not files:
        raise RuntimeError(f"Empty Razer configuration: {root}")
    for path in files:
        digest.update(str(path.relative_to(root)).encode() + b"\0")
        digest.update(path.read_bytes() + b"\0")
    return digest.hexdigest()


def process_identity(pid, proc=Path("/proc")):
    # comm may contain spaces and parentheses; starttime is field 22 after it.
    fields = (proc / str(pid) / "stat").read_text().rsplit(")", 1)[1].split()
    return {"pid": int(pid), "start_ticks": int(fields[19])}


def daemon_identity():
    def query(method):
        value = run("busctl", "--system", "call", "org.freedesktop.DBus",
                    "/org/freedesktop/DBus", "org.freedesktop.DBus", method,
                    "s", "inputremapper.Control")
        return json.loads(value.split(" ", 1)[1])

    owner = query("GetNameOwner")
    pid = query("GetConnectionUnixProcessID")
    children = (Path("/proc") / str(pid) / "task" / str(pid) / "children").read_text().split()
    result = {
        "boot_id": Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
        "owner": owner,
        "process": process_identity(pid),
        "children": sorted((process_identity(child) for child in children), key=lambda item: item["pid"]),
    }
    if owner != query("GetNameOwner"):
        raise RuntimeError("Input Remapper restarted while checking its identity")
    return result


def physical_device_identities(devices, sys_input=Path("/sys/class/input"), dev_input=Path("/dev/input")):
    identities = {kind: [] for kind in devices}
    for event in sorted(sys_input.glob("event*")):
        physical = (event / "device").resolve()
        if "virtual" in physical.parts:
            continue
        try:
            group = (event / "device/name").read_text().strip()
        except FileNotFoundError:
            continue
        for kind, expected in devices.items():
            if group != expected:
                continue
            stat = (dev_input / event.name).stat()
            identities[kind].append({
                "event": event.name, "sysfs": str(physical),
                "rdev": stat.st_rdev, "inode": stat.st_ino,
            })
    if any(not entries for entries in identities.values()):
        raise RuntimeError("A connected Razer device has no physical input interfaces")
    return identities


def runtime_snapshot(source, state, config, manifest, name):
    if selected(state, manifest) != name:
        raise RuntimeError("The selected Razer profile has changed")
    applied = json.loads((state / "applied.json").read_text())
    transaction = config.resolve(strict=True)
    devices = connected(manifest, run("input-remapper-control", "--list-devices").splitlines())
    if (not devices or applied["profile"] != name or applied["devices"] != devices
            or Path(applied["config"]) != transaction):
        raise RuntimeError("The published Razer transaction is not the selected connected profile")
    daemon = daemon_identity()
    physical = physical_device_identities(devices)
    source_digest = tree_fingerprint(source)
    if tree_fingerprint(transaction / "source") != source_digest:
        raise RuntimeError("The Razer profile source has changed")
    expected_config = {"version": "2.2.0", "autoload": dict.fromkeys(devices.values(), name)}
    if json.loads((transaction / "config.json").read_text()) != expected_config:
        raise RuntimeError("The published Input Remapper configuration has changed")
    for kind, group in devices.items():
        raw = (source / "presets" / manifest["devices"][kind] / f"{name}.json").read_text()
        expected = json.loads(raw.replace("razer_hypershift", f"razer_hypershift_{transaction.name}"))
        if kind == "mouse":
            expected = bind_mouse_inputs(expected, mouse_interfaces(group))
        elif kind == "keypad":
            expected = bind_keypad_thumb_inputs(expected, mouse_interfaces(group))
        if json.loads((transaction / "presets" / group / f"{name}.json").read_text()) != expected:
            raise RuntimeError(f"The published Razer preset has changed for {group}")
        injector = bus("get_state", "s", group)
        if ((expected and injector != 's "RUNNING"')
                or (not expected and injector not in ('s "STOPPED"', 's "UNKNOWN"'))):
            raise RuntimeError(f"Razer injector state needs reconciliation for {group}: {injector}")
    transaction_digest = tree_fingerprint(transaction)
    if (daemon != daemon_identity() or physical != physical_device_identities(devices)
            or devices != connected(manifest, run("input-remapper-control", "--list-devices").splitlines())):
        raise RuntimeError("Razer devices or injectors changed while checking the active profile")
    return {
        "schema": 1, "profile": name, "config": str(transaction), "devices": devices,
        "source_sha256": source_digest, "transaction_sha256": transaction_digest,
        "daemon": daemon, "physical": physical,
    }


def record_runtime(source, state, config, manifest, name):
    snapshot = runtime_snapshot(source, state, config, manifest, name)
    pending = state / "runtime.new"
    pending.write_text(json.dumps(snapshot, indent=2) + "\n")
    os.replace(pending, state / "runtime.json")


def reapply_is_current(source, state, config, manifest, name):
    # An old success record has no daemon/device identity. Never infer one:
    # only a receipt captured after a verified application can authorize a skip.
    try:
        receipt = json.loads((state / "runtime.json").read_text())
        return receipt == runtime_snapshot(source, state, config, manifest, name)
    except (OSError, ValueError, KeyError, IndexError, RuntimeError, subprocess.SubprocessError):
        return False


def apply_mouse_profile(source, state_file, name, hardware, attempts):
    run(hardware, "--profiles-dir", str(source / "hardware"),
        "--state-file", str(state_file),
        "--attempts", str(attempts), "apply-profile", name)


def apply(source, state, manifest, name, hardware, attempts):
    mouse_attempted = False
    try:
        devices = connected(manifest, run("input-remapper-control", "--list-devices").splitlines())
        if not devices:
            raise RuntimeError("No supported Razer devices are connected")
        transaction = prepare(source, state, manifest, name, devices)
        if "keypad" in devices:
            bind_keypad_thumb_presets(transaction / "presets" / devices["keypad"], devices["keypad"])
        if "mouse" in devices:
            # A sleeping wireless mouse still exposes its receiver. Finish its
            # fallible hardware work before stopping unrelated working inputs.
            mouse_attempted = True
            apply_mouse_profile(source, transaction / "hardware-current", name, hardware, attempts)
            bind_mouse_presets(transaction / "presets" / devices["mouse"], devices["mouse"])
    except Exception as error:
        raise ProfilePreparationFailed(error, mouse_attempted) from error
    for group in devices.values():
        bus("stop_injecting", "s", group)
    bus("set_config_dir", "s", str(transaction))
    started = []
    try:
        for group in devices.values():
            if not json.loads((transaction / "presets" / group / f"{name}.json").read_text()):
                continue
            if bus("start_injecting", "ss", group, name) != "b true":
                raise RuntimeError(f"Input Remapper rejected {name} for {group}")
            started.append(group)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            states = {group: bus("get_state", "s", group) for group in started}
            if all(value == 's "RUNNING"' for value in states.values()):
                break
            if any(value not in ('s "RUNNING"', 's "STARTING"') for value in states.values()):
                raise RuntimeError(f"Razer profile did not activate: {states}")
            time.sleep(.1)
        else:
            raise RuntimeError(f"Timed out activating Razer profile: {states}")
    except Exception:
        for group in started:
            bus("stop_injecting", "s", group)
        raise
    pending = sorted(set(manifest["devices"]) - devices.keys())
    (state / "applied.json").write_text(json.dumps({
        "profile": name, "devices": devices, "pending": pending,
        "config": str(transaction), "fallbacks": manifest["defaults"][name],
    }, indent=2) + "\n")
    return transaction


def publish_config(config, transaction, state):
    config.parent.mkdir(parents=True, exist_ok=True)
    temporary = config.with_name(f".{config.name}-{uuid.uuid4().hex}")
    temporary.symlink_to(transaction, target_is_directory=True)
    try:
        if config.is_dir() and not config.is_symlink():
            backup = state / f"legacy-input-remapper-{uuid.uuid4().hex}"
            shutil.move(str(config), backup)
            print(f"Previous Input Remapper configuration saved to {backup}", file=sys.stderr)
        os.replace(temporary, config)
    finally:
        temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--state", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--hardware", required=True)
    parser.add_argument("--definitions", type=Path)
    parser.add_argument("--importer", type=Path)
    parser.add_argument("--editor-model", type=Path)
    parser.add_argument("--attempts", type=int, default=3)
    parser.add_argument("command", choices=["list-profiles", "status", "apply-profile", "reapply-profile", "validate", "editor-state", "edit"])
    parser.add_argument("profile", nargs="?")
    args = parser.parse_args()
    args.state.mkdir(parents=True, exist_ok=True, mode=0o700)
    with (args.state / "apply.lock").open("a") as lock:
        if args.command not in ("list-profiles", "status", "editor-state"):
            fcntl.flock(lock, fcntl.LOCK_EX)
        with tempfile.TemporaryDirectory(prefix="razer-profiles-") as temporary:
            if args.definitions:
                model = load_module("editor_model", args.editor_model)
                importer = load_module("profile_importer", args.importer)
                baseline = json.loads(args.definitions.read_text())
                overlay = args.state / "editor-overrides.json"
                overrides = json.loads(overlay.read_text()) if overlay.exists() else []
                source = model.merge(baseline, overrides)
                names = sorted({e["profile"]["name"] for e in source["profiles"]})
                if args.command == "list-profiles":
                    print("\n".join(names))
                    return
                if args.command == "status":
                    print(selected(args.state, {"profiles": names}))
                    return
                if args.command == "editor-state":
                    print(json.dumps({"source": source, "profiles": names,
                                      "current": selected(args.state, {"profiles": names}),
                                      "revision": model.revision(overrides)}))
                    return
                if args.command == "edit":
                    overrides = model.update(baseline, overrides, json.load(sys.stdin), importer)
                    source = model.merge(baseline, overrides)
                args.source = Path(temporary)
                importer.generate(source, args.source)
                if args.command == "edit":
                    run(args.hardware, "--profiles-dir", str(args.source / "hardware"), "validate")
                    if overlay.exists():
                        backups = args.state / "editor-backups"
                        backups.mkdir(exist_ok=True)
                        shutil.copy2(overlay, backups / f"{time.time_ns()}.json")
                    staged = overlay.with_suffix(".new")
                    staged.write_text(json.dumps(overrides, indent=2) + "\n")
                    os.replace(staged, overlay)
                    print("Saved. Apply the profile to activate these changes.")
                    return
            execute(args)


def execute(args):
    manifest = json.loads((args.source / "manifest.json").read_text())
    if args.command == "list-profiles":
        print("\n".join(manifest["profiles"]))
        return
    previous = selected(args.state, manifest)
    if args.command == "status":
        print(previous)
        return
    if args.command == "validate":
        run(args.hardware, "--profiles-dir", str(args.source / "hardware"), "validate")
        print(f'{len(manifest["profiles"])} unified profiles validated')
        return
    name = args.profile if args.command == "apply-profile" else previous
    if name not in manifest["profiles"]:
        raise ValueError(f"Unknown profile: {name!r}")
    args.state.mkdir(parents=True, exist_ok=True, mode=0o700)
    previous = selected(args.state, manifest)
    if args.command == "reapply-profile":
        name = previous
        if reapply_is_current(args.source, args.state, args.config, manifest, name):
            print(f"{name} (already active; input devices unchanged)")
            return
    rollback_source = args.config.resolve() / "source"
    if not (rollback_source / "manifest.json").exists():
        rollback_source = args.source
    rollback_manifest = json.loads((rollback_source / "manifest.json").read_text())
    run(args.hardware, "--profiles-dir", str(args.source / "hardware"), "validate")
    try:
        transaction = apply(args.source, args.state, manifest, name, args.hardware, args.attempts)
        publish_config(args.config, transaction, args.state)
    except ProfilePreparationFailed as error:
        # No software injection was switched. A full rollback would needlessly
        # stop the keypad again and can fail on the same unavailable mouse.
        detail = f"Profile preparation failed before switching input mappings: {error}"
        if error.mouse_attempted:
            # A failed command may have reached the mouse before reporting an
            # error. Restore that hardware only, and distrust the old receipt.
            (args.state / "runtime.json").unlink(missing_ok=True)
            try:
                with tempfile.TemporaryDirectory(prefix="hardware-restore-", dir=args.state) as temporary:
                    apply_mouse_profile(rollback_source, Path(temporary) / "current",
                                        previous, args.hardware, args.attempts)
            except Exception as rollback:
                raise RuntimeError(f"{detail}; mouse restore failed: {rollback}") from error
            detail += f"; restored mouse profile {previous}"
        raise RuntimeError(detail) from error
    except Exception as error:
        try:
            restored = apply(rollback_source, args.state, rollback_manifest, previous, args.hardware, args.attempts)
            publish_config(args.config, restored, args.state)
        except Exception as rollback:
            raise RuntimeError(f"Profile failed: {error}; restore failed: {rollback}") from error
        raise RuntimeError(f"Profile failed; restored {previous}: {error}") from error
    temporary = args.state / "current.new"
    temporary.write_text(name + "\n")
    os.replace(temporary, args.state / "current")
    try:
        record_runtime(args.source, args.state, args.config, manifest, name)
    except (OSError, ValueError, KeyError, IndexError, RuntimeError, subprocess.SubprocessError) as error:
        # The profile is already applied. Missing identity evidence must prevent
        # the next skip, not roll back working input or leave a stale receipt.
        (args.state / "runtime.json").unlink(missing_ok=True)
        print(f"Razer runtime receipt unavailable: {error}", file=sys.stderr)
    print(name)


if __name__ == "__main__":
    main()
