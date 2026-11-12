"""Own only Moonlight's virtual output; leave physical Plasma display settings alone."""

import fcntl
import json
import math
import os
from pathlib import Path
import shlex
import subprocess
import sys
import time


VIRTUAL = "Virtual-Moonlight"
VIRTUAL_SCALE = 1.75
HOLDER_UNIT = "sunshine-plasma-virtual-output.service"
FOCUS_ACTION = "Switch to Screen 0"
KWIN_SHORTCUT = ["busctl", "--user", "call", "org.kde.kglobalaccel", "/component/kwin",
                 "org.kde.kglobalaccel.Component"]


def dimensions(arguments):
    values = tuple(map(int, arguments or (1920, 1080, 60)))
    if len(values) != 3 or not (
        320 <= values[0] <= 7680
        and 240 <= values[1] <= 4320
        and 10 <= values[2] <= 240
    ):
        raise ValueError("Unsupported client dimensions or refresh rate")
    return values


def current_mode(output):
    return next((mode for mode in output.get("modes", [])
                 if str(mode["id"]) == str(output.get("currentModeId"))), {})


def physical_output(outputs, connectors):
    fallback = sorted((name for name in outputs if not name.startswith("Virtual-")),
                      key=lambda name: outputs[name].get("priority", 100))
    for name in [*connectors, *fallback]:
        output = outputs.get(name, {})
        if output.get("connected") and output.get("enabled") and current_mode(output):
            return name
    return None


def matching_mode(output, size):
    width, height, fps = size
    return next((mode for mode in output.get("modes", [])
                 if mode["size"] == {"width": width, "height": height}
                 and abs(mode["refreshRate"] - fps) <= 0.1), None)


def right_edge(output):
    mode = current_mode(output)
    if not mode:
        return 0
    dimension = "height" if output.get("rotation") in (2, 8) else "width"
    return output.get("pos", {}).get("x", 0) + math.ceil(mode["size"][dimension] / output.get("scale", 1))


class Policy:
    def __init__(self, run=subprocess.run, state=None, sleep=time.sleep):
        self.run = run
        self.sleep = sleep
        self.state = Path(state or os.environ["SUNSHINE_SELECTED_OUTPUT_FILE"])
        self.pending = self.state.with_suffix(".plasma-pending-cleanup")
        self.priorities = self.state.with_suffix(".plasma-output-priorities")
        self.connectors = os.environ.get("SUNSHINE_PHYSICAL_OUTPUTS", "DP-4").split()
        self.hdr = os.environ.get("SUNSHINE_PLASMA_HDR", "0") == "1"

    def command(self, *arguments):
        try:
            options = {}
            if arguments[0] == "kscreen-doctor":
                # libkscreen's D-Bus serializer omits customModes. Use its
                # native Wayland backend directly so addCustomMode survives.
                # The lowercase spelling also matches backend->name(); a
                # differently cased name reloads it and invalidates output IDs.
                options["env"] = {**os.environ, "KSCREEN_BACKEND": "kwayland", "KSCREEN_BACKEND_INPROCESS": "1"}
            return self.run(list(arguments), check=True, capture_output=True, text=True, timeout=15, **options).stdout
        except subprocess.CalledProcessError as error:
            raise RuntimeError(f"Plasma display command failed: {arguments}: {error.stderr.strip()}") from error
        except subprocess.TimeoutExpired as error:
            raise RuntimeError(f"Plasma display command timed out: {arguments}") from error

    def outputs(self):
        return {output["name"]: output for output in json.loads(self.command("kscreen-doctor", "--json"))["outputs"]}

    def save(self, selected):
        temporary = self.state.with_suffix(".tmp")
        temporary.write_text(selected + "\n")
        temporary.replace(self.state)

    def remember_priorities(self, outputs):
        if self.priorities.exists():
            return
        # Keep the original physical order for cleanup, including state left
        # by older policy versions that made the virtual screen primary.
        physical = {name: output.get("priority", 100) for name, output in outputs.items()
                    if not name.startswith("Virtual-") and output.get("connected")
                    and output.get("enabled") and current_mode(output)}
        temporary = self.priorities.with_suffix(".tmp")
        temporary.write_text(json.dumps(physical))
        temporary.replace(self.priorities)

    def restore_priorities(self, outputs):
        if not self.priorities.exists():
            return
        original = json.loads(self.priorities.read_text())
        surviving = [name for name in sorted(original, key=original.get)
                     if outputs.get(name, {}).get("connected") and outputs[name].get("enabled")
                     and current_mode(outputs[name])]
        if surviving:
            # KScreen normalizes priorities to a contiguous order. Put surviving
            # physical outputs first, preserving their original relative order.
            self.command("kscreen-doctor", *(f"output.{outputs[name]['id']}.priority.{rank}"
                                            for rank, name in enumerate(surviving, 1)))

    def focus_virtual(self):
        # invokeShortcut is void and silently ignores missing actions. Check
        # registration first so a starting or absent KGlobalAccel is detected.
        names = shlex.split(self.command(*KWIN_SHORTCUT, "shortcutNames", "s", "default"))
        if FOCUS_ACTION not in names[2:]:
            raise RuntimeError("KWin's screen-focus action is not ready")
        self.command(*KWIN_SHORTCUT, "invokeShortcut", "ss", FOCUS_ACTION, "default")

    def wait_output(self, predicate):
        for _ in range(50):
            output = self.outputs().get(VIRTUAL, {})
            if output and predicate(output):
                return output
            self.sleep(0.1)
        raise RuntimeError("Plasma Moonlight output did not become ready")

    def prepare(self, size):
        self.pending.unlink(missing_ok=True)
        try:
            return self.configure_virtual(size)
        except RuntimeError:
            # Failure before publishing a target must not leave a phantom
            # primary screen alongside the LG. cleanup preserves the last output.
            self.stop()
            raise

    def configure_virtual(self, size):
        self.command("systemctl", "--user", "start", HOLDER_UNIT)
        output = self.wait_output(lambda output: output.get("connected"))
        if self.hdr and "hdr" not in output:
            raise RuntimeError("Plasma Moonlight output does not advertise HDR; the KWin HDR patch is required")
        if not matching_mode(output, size):
            width, height, fps = size
            self.command("kscreen-doctor", f"output.{output['id']}.addCustomMode.{width}.{height}.{fps * 1000}.full")
            output = self.wait_output(lambda output: matching_mode(output, size))
        mode = matching_mode(output, size)
        outputs = self.outputs()
        self.remember_priorities(outputs)
        # Capturing the virtual screen does not require it to be primary.
        # Keep local panels and window placement on the physical desktop;
        # the sole headless screen still receives primary status and focus.
        active_others = [item for name, item in outputs.items()
                         if name != VIRTUAL and item.get("connected")
                         and item.get("enabled") and current_mode(item)]
        active_physical = [item for item in active_others
                           if not item["name"].startswith("Virtual-")]
        x = max((right_edge(item) for item in active_physical), default=0)
        priority = len(active_others) + 1 if active_physical else 1
        prefix = f"output.{output['id']}"
        changes = [f"{prefix}.mode.{mode['id']}", f"{prefix}.scale.{VIRTUAL_SCALE}",
                   f"{prefix}.position.{x},0", f"{prefix}.enable", f"{prefix}.priority.{priority}"]
        # Only our virtual output's HDR state is changed. Capture must keep SDR
        # available for ordinary clients and physical screen sharing.
        if "hdr" in output:
            changes.extend([f"{prefix}.hdr.{'enable' if self.hdr else 'disable'}",
                            f"{prefix}.wcg.{'enable' if self.hdr else 'disable'}"])
        self.command("kscreen-doctor", *changes)
        self.wait_output(lambda output: output.get("enabled")
                         and matching_mode({"modes": [current_mode(output)]} if current_mode(output) else {}, size)
                         and abs(output.get("scale", 0) - VIRTUAL_SCALE) < 0.001
                         and output.get("pos") == {"x": x, "y": 0}
                         and output.get("priority") == priority
                         and (not self.hdr or (output.get("hdr") is True and output.get("wcg") is True)))
        if not active_physical:
            try:
                self.focus_virtual()
            except RuntimeError as error:
                # The sole headless output is already the placement target;
                # do not strand it while Plasma's shortcut service starts.
                print(f"Plasma headless screen is ready; native focus unavailable: {error}", file=sys.stderr)
        self.save(VIRTUAL)
        return VIRTUAL

    def idle(self):
        outputs = self.outputs()
        physical = physical_output(outputs, self.connectors)
        if physical:
            self.stop()
            self.save(physical)
        elif VIRTUAL in outputs and outputs[VIRTUAL].get("enabled"):
            # A Sunshine restart must not shrink a running headless desktop.
            self.save(VIRTUAL)
            self.stop()
        else:
            self.prepare((1920, 1080, 60))
            self.stop()

    def stop(self):
        self.pending.touch()
        return self.cleanup()

    def cleanup(self):
        if not self.pending.exists():
            return True
        outputs = self.outputs()
        physical = physical_output(outputs, self.connectors)
        if VIRTUAL not in outputs:
            self.restore_priorities(outputs)
            self.priorities.unlink(missing_ok=True)
            self.pending.unlink(missing_ok=True)
            return True
        if physical:
            self.restore_priorities(outputs)
            self.command("systemctl", "--user", "stop", HOLDER_UNIT)
            self.save(physical)
            self.priorities.unlink(missing_ok=True)
            self.pending.unlink(missing_ok=True)
            return True
        # Removing the last output would strand the headless session.
        return False

    def defer_cleanup(self):
        arguments = ["systemd-run", "--user", "--quiet", "--collect",
                     f"--unit=sunshine-plasma-display-cleanup-{time.time_ns()}",
                     "--property=PartOf=graphical-session.target",
                     f"--setenv=SUNSHINE_SELECTED_OUTPUT_FILE={self.state}",
                     f"--setenv=SUNSHINE_PHYSICAL_OUTPUTS={' '.join(self.connectors)}"]
        for name in ("WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP", "QT_QPA_PLATFORM", "PATH"):
            if name in os.environ:
                arguments.append(f"--setenv={name}={os.environ[name]}")
        self.run([*arguments, sys.executable, str(Path(__file__).resolve()), "wait"], check=True, timeout=15)


def main():
    policy = Policy()
    with policy.state.with_suffix(".lock").open("a") as lock:
        if sys.argv[1:] == ["wait"]:
            while True:
                fcntl.flock(lock, fcntl.LOCK_EX)
                try:
                    if policy.cleanup():
                        return
                finally:
                    fcntl.flock(lock, fcntl.LOCK_UN)
                time.sleep(2)
        fcntl.flock(lock, fcntl.LOCK_EX)
        if sys.argv[1:] == ["stop"]:
            policy.stop()
        elif sys.argv[1:] == ["idle"]:
            policy.idle()
        else:
            policy.prepare(dimensions(sys.argv[1:]))
        if policy.pending.exists():
            policy.defer_cleanup()


if __name__ == "__main__":
    main()
