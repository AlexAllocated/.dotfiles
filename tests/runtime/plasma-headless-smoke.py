#!/usr/bin/env python3
"""Private KWin/PipeWire smoke test. Never connects to the live desktop bus/socket."""

import argparse
import importlib.util
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time


def wait_for(function, description):
    for _ in range(100):
        try:
            result = function()
            if result:
                return result
        except (OSError, subprocess.SubprocessError, ValueError):
            pass
        time.sleep(0.1)
    raise RuntimeError(f"Timed out waiting for {description}")


def private_processes(runtime_path):
    marker = f"XDG_RUNTIME_DIR={runtime_path}".encode()
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            if marker in (entry / "environ").read_bytes().split(b"\0"):
                yield int(entry.name)
        except (OSError, ProcessLookupError):
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", type=Path, required=True)
    parser.add_argument("--kwin", required=True)
    parser.add_argument("--holder", required=True)
    parser.add_argument("--kscreen", required=True)
    parser.add_argument("--probe")
    parser.add_argument("--sunshine")
    parser.add_argument("--hdr", action="store_true")
    arguments = parser.parse_args()
    directory = arguments.directory.resolve()
    directory.mkdir(parents=True, exist_ok=False)
    for name in ("config", "data", "cache", "state"):
        (directory / name).mkdir(mode=0o700)
    # Long registered artifact paths exceed the Unix socket108-byte limit.
    # Only transient sockets live here; logs/config/evidence stay registered.
    runtime = tempfile.TemporaryDirectory(prefix="plasma-smoke-")
    runtime_path = Path(runtime.name)
    environment = dict(os.environ)
    environment.update({"XDG_CONFIG_HOME": str(directory / "config"),
                        "XDG_DATA_HOME": str(directory / "data"),
                        "XDG_CACHE_HOME": str(directory / "cache"),
                        "XDG_STATE_HOME": str(directory / "state"),
                        "XDG_RUNTIME_DIR": str(runtime_path),
                        "WAYLAND_DISPLAY": "wayland-smoke", "QT_QPA_PLATFORM": "wayland",
                        "XDG_CURRENT_DESKTOP": "KDE", "KWIN_WAYLAND_NO_PERMISSION_CHECKS": "1",
                        "KWIN_DOTFILES_HDR_OUTPUT": "Virtual-Moonlight" if arguments.hdr else "",
                        "KWIN_COMPOSE": "O2", "KSCREEN_BACKEND": "KWayland",
                        "GIO_USE_VFS": "local", "GTK_USE_PORTAL": "0", "NO_AT_BRIDGE": "1",
                        "QT_FORCE_STDERR_LOGGING": "1", "QT_LOGGING_RULES": "kwin*.debug=true;kscreen*.debug=true"})
    for name in ("DISPLAY", "NIRI_SOCKET", "DBUS_SESSION_BUS_ADDRESS", "PIPEWIRE_REMOTE", "KWIN_DRM_DEVICES"):
        environment.pop(name, None)
    for name in list(environment):
        if name.startswith("SUNSHINE_"):
            environment.pop(name)
    children = []
    logs = []

    def start(name, command):
        log = (directory / f"{name}.log").open("w")
        logs.append(log)
        process = subprocess.Popen(command, env=environment, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        children.append(process)
        return process

    def command(args, **kwargs):
        return subprocess.run(args, env=environment, **kwargs)

    holder = None
    try:
        address_file = directory / "dbus-address"
        # print-address goes to a private regular file; the daemon and every
        # activated service inherit the isolated XDG directories above.
        with address_file.open("w") as address:
            bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1"],
                                   env=environment, stdout=address, stderr=subprocess.DEVNULL, start_new_session=True)
        children.append(bus)
        environment["DBUS_SESSION_BUS_ADDRESS"] = wait_for(lambda: address_file.read_text().strip(), "private DBus")
        # Sunshine must not publish mDNS through the real system Avahi daemon.
        environment["DBUS_SYSTEM_BUS_ADDRESS"] = environment["DBUS_SESSION_BUS_ADDRESS"]
        start("pipewire", ["pipewire"])
        wait_for(lambda: (runtime_path / "pipewire-0").exists(), "private PipeWire")
        # The policy-only profile links test streams without opening any host
        # audio, Bluetooth, or camera devices.
        start("wireplumber", ["wireplumber", "--profile", "policy"])
        compositor = start("kwin", [arguments.kwin, "--virtual", "--socket", "wayland-smoke", "--width", "1280", "--height", "720", "--no-lockscreen"])
        wait_for(lambda: (runtime_path / "wayland-smoke").exists(), "private KWin")

        source = Path(__file__).parents[2] / "scripts/nixos/sunshine-plasma-display-policy.py"
        spec = importlib.util.spec_from_file_location("plasma_policy", source)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)

        def policy_command(args, **kwargs):
            nonlocal holder
            if args[:3] == ["systemctl", "--user", "start"]:
                if not holder or holder.poll() is not None:
                    holder = start("holder", [arguments.holder])
                return subprocess.CompletedProcess(args, 0, stdout="")
            if args[:3] == ["systemctl", "--user", "stop"]:
                holder.terminate()
                holder.wait(timeout=5)
                return subprocess.CompletedProcess(args, 0, stdout="")
            if args[0] == "kscreen-doctor":
                args = [arguments.kscreen, *args[1:]]
                # Keep the real policy's backend choice while preserving the
                # test's separate desktop socket and bus environment.
                options = kwargs.pop("env", {})
                environment.update({key: options[key] for key in ("KSCREEN_BACKEND", "KSCREEN_BACKEND_INPROCESS") if key in options})
            result = command(args, **kwargs)
            with (directory / "policy-commands.jsonl").open("a") as log:
                log.write(json.dumps({"command": args, "stdout": result.stdout, "stderr": result.stderr}) + "\n")
            return result

        policy = module.Policy(policy_command, directory / "selected-output")
        policy.connectors = []  # The initial private Virtual-0 is not a physical monitor.
        policy.hdr = arguments.hdr
        wait_for(policy.outputs, "KScreen connection")
        evidence = {"hdr_requested": arguments.hdr, "initial_outputs": policy.outputs()}
        policy.prepare((2732, 2048, 120))
        evidence["ipad_outputs"] = policy.outputs()
        holder_pid = holder.pid
        if arguments.probe:
            white = start("white-surface", [arguments.probe, "paint"])
            time.sleep(0.5)
            def capture(mode, highlight=False, alpha=False, label=None):
                name = f"{mode}-{label or ('highlight' if highlight else ('alpha' if alpha else 'white'))}"
                try:
                    probe = command([arguments.probe, mode], capture_output=True, text=True, timeout=30)
                except subprocess.TimeoutExpired as error:
                    (directory / f"probe-{name}.log").write_bytes(error.stderr or b"")
                    raise
                (directory / f"probe-{name}.log").write_text(probe.stderr)
                (directory / f"probe-{name}.json").write_text(probe.stdout)
                probe.check_returncode()
                result = json.loads(probe.stdout)
                assert (result["width"], result["height"]) == (2732, 2048), result
                if mode == "hdr":
                    # ST2084(203 nits) * 1023 is about594;1000nit highlightis769.
                    # KWin blends physical HDR outputs in gamma2.2 as well:
                    # 203*(128/255)^2.2 nits encodes as PQ439 for half-alpha.
                    low, high = (430, 450) if alpha else ((750, 790) if highlight else (580, 610))
                    assert all(low <= result[channel] <= high for channel in ("r", "g", "b")), result
                else:
                    low, high = (125, 131) if alpha else (250, 255)
                    assert all(low <= result[channel] <= high for channel in ("r", "g", "b")), result
                return result
            evidence["capture"] = capture("hdr" if arguments.hdr else "sdr")
            if arguments.hdr:
                evidence["sdr_capture_on_hdr_output"] = capture("sdr")
                white.terminate()
                white.wait(timeout=5)
                alpha = start("alpha-surface", [arguments.probe, "paint-alpha"])
                time.sleep(0.5)
                evidence["alpha_white_over_black"] = capture("hdr", alpha=True)
                evidence["sdr_alpha_reference"] = capture("sdr", alpha=True)
                alpha.terminate()
                alpha.wait(timeout=5)
                pattern = start("pattern-surface", [arguments.probe, "paint-pattern"])
                time.sleep(0.5)
                evidence["orientation"] = capture("hdr", label="orientation")
                corners = evidence["orientation"]["corners"]
                for index in range(3):
                    assert all(corners[index][index] > value + 50 for channel, value in enumerate(corners[index]) if channel != index), corners
                assert all(value < 10 for value in corners[3]), corners
                pattern.terminate()
                pattern.wait(timeout=5)
                start("hdr-surface", [arguments.probe, "paint-hdr"])
                time.sleep(0.5)
                evidence["hdr_highlight"] = capture("hdr", highlight=True)
            assert holder.poll() is None, "second capture closed the output owner"
            assert module.VIRTUAL in policy.outputs(), "capture teardown removed the output"
        assert policy.stop() is False, "headless disconnect removed the last usable output"
        assert holder.poll() is None
        policy.prepare((1920, 1080, 60))
        evidence["resized_outputs"] = policy.outputs()
        policy.prepare((2732, 2048, 120))
        assert holder.pid == holder_pid and holder.poll() is None, "resize restarted the virtual output owner"
        policy.idle()
        assert module.current_mode(policy.outputs()[module.VIRTUAL])["size"] == {"width": 2732, "height": 2048}
        assert compositor.poll() is None
        if arguments.sunshine:
            render_nodes = [f"/dev/dri/{node.name}" for node in Path("/sys/class/drm").glob("renderD*")
                            if (node / "device/driver").resolve().name == "nvidia"]
            assert len(render_nodes) == 1, render_nodes
            sunshine_directory = directory / "sunshine"
            sunshine_directory.mkdir(mode=0o700)
            (sunshine_directory / "apps.json").write_text('{"apps": [], "env": {}}\n')
            settings = {"capture": "kwin", "encoder": "nvenc", "output_name": "Virtual-Moonlight",
                        "adapter_name": render_nodes[0], "port": str(58000 + os.getpid() % 1000),
                        "bind_address": "127.0.0.1", "address_family": "ipv4", "upnp": "disabled",
                        "sunshine_name": "Private Plasma HDR validation", "min_log_level": "0",
                        "mouse": "disabled", "keyboard": "disabled", "controller": "disabled", "stream_audio": "disabled",
                        "file_apps": str(sunshine_directory / "apps.json"),
                        "file_state": str(sunshine_directory / "state.json"),
                        "credentials_file": str(sunshine_directory / "credentials.json"),
                        "pkey": str(sunshine_directory / "private-key.pem"),
                        "cert": str(sunshine_directory / "certificate.pem"),
                        "log_path": str(sunshine_directory / "sunshine.log")}
            config = sunshine_directory / "sunshine.conf"
            config.write_text("".join(f"{key} = {value}\n" for key, value in settings.items()))
            encoder = start("sunshine-process", [arguments.sunshine, str(config)])
            log_path = sunshine_directory / "sunshine.log"
            for _ in range(600):
                if encoder.poll() is not None:
                    raise RuntimeError(f"Private Sunshine exited {encoder.returncode}; see {log_path}")
                text = log_path.read_text() if log_path.exists() else ""
                if "Found AV1 encoder" in text and "Found HEVC encoder" in text:
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError(f"Private Sunshine encoder probe timed out; see {log_path}")
            encoder.terminate()
            encoder.wait(timeout=10)
            assert "[pipewire] using DMA-BUF buffers" in text, text[-4000:]
            if arguments.hdr:
                assert "Color coding: HDR (Rec. 2020 + SMPTE 2084 PQ)" in text, text[-4000:]
                for codec in ("hevc", "av1"):
                    block = re.search(rf"------\s+{codec}\s+------(.*?)-------------------", text, re.S)
                    assert block and "DYNAMIC_RANGE: supported" in block.group(1), text[-6000:]
            evidence["sunshine"] = {"log": str(log_path), "dma_buf": True,
                                    "hevc_av1_probed": True, "hdr": arguments.hdr}
        evidence["same_holder_after_resize"] = True
        evidence["retained_on_disconnect"] = True
        (directory / "evidence.json").write_text(json.dumps(evidence, indent=2) + "\n")
    finally:
        for process in reversed(children):
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait(timeout=5)
        for log in logs:
            log.close()
        # D-Bus activations may start their own process groups. Their exact
        # private runtime directory identifies them without touching the user's
        # existing portal, GVfs, compositor, or streaming processes.
        for sig in (signal.SIGTERM, signal.SIGKILL):
            for pid in list(private_processes(runtime_path)):
                try:
                    os.kill(pid, sig)
                except ProcessLookupError:
                    pass
            time.sleep(0.2)
        # A desktop-activated GVfs/document portal can leave a private FUSE
        # mount after its bus disappears. Unmount only descendants of our
        # freshly-created runtime dir before removing that owned directory.
        for line in Path("/proc/self/mountinfo").read_text().splitlines():
            mounted = Path(line.split()[4])
            if runtime_path in mounted.parents:
                subprocess.run(["fusermount3", "-uz", str(mounted)], capture_output=True, timeout=5)
        runtime.cleanup()
    print(json.dumps({"result": "pass", "evidence": str(directory / "evidence.json")}))


if __name__ == "__main__":
    main()
