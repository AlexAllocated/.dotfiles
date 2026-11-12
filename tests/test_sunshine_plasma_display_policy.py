import copy
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest


source = Path(__file__).parents[1] / "scripts/nixos/sunshine-plasma-display-policy.py"
spec = importlib.util.spec_from_file_location("plasma_policy", source)
policy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(policy)


def output(name="DP-4", identifier=1, width=3440, height=1440, fps=160, scale=1.5, hdr=True, priority=1):
    return {"name": name, "id": identifier, "connected": True, "enabled": True,
            "pos": {"x": 0, "y": 0}, "scale": scale, "rotation": 1,
            "currentModeId": "1", "hdr": hdr, "wcg": hdr, "priority": priority,
            "modes": [{"id": "1", "size": {"width": width, "height": height}, "refreshRate": fps}]}


class FakePlasma:
    def __init__(self, outputs):
        self.outputs = outputs
        self.calls = []
        self.supports_hdr = True
        self.reject_modeset = False
        self.focus_error = False
        self.focus_action_present = True

    def __call__(self, command, **kwargs):
        self.calls.append(command)
        if command == ["kscreen-doctor", "--json"]:
            return SimpleNamespace(stdout=json.dumps({"outputs": list(self.outputs.values())}))
        if command == ["systemctl", "--user", "start", policy.HOLDER_UNIT]:
            if policy.VIRTUAL not in self.outputs:
                identifier = max((output["id"] for output in self.outputs.values()), default=0) + 1
                self.outputs[policy.VIRTUAL] = output(policy.VIRTUAL, identifier, 1920, 1080, 60, 1.75, False,
                                                       priority=len(self.outputs) + 1)
                if not self.supports_hdr:
                    del self.outputs[policy.VIRTUAL]["hdr"]
            return SimpleNamespace(stdout="")
        if command == ["systemctl", "--user", "stop", policy.HOLDER_UNIT]:
            del self.outputs[policy.VIRTUAL]
            return SimpleNamespace(stdout="")
        if command[:len(policy.KWIN_SHORTCUT)] == policy.KWIN_SHORTCUT:
            method = command[len(policy.KWIN_SHORTCUT)]
            if method == "shortcutNames":
                return SimpleNamespace(stdout='as 1 "Switch to Screen 0"' if self.focus_action_present else "as 0")
            if method == "invokeShortcut":
                if self.focus_error:
                    raise subprocess.CalledProcessError(1, command, stderr="KGlobalAccel unavailable")
                return SimpleNamespace(stdout="")
            raise AssertionError(command)
        if command[0] != "kscreen-doctor":
            raise AssertionError(command)
        for arg in command[1:]:
            _, identifier, operation, *values = arg.split(".")
            target = next(output for output in self.outputs.values() if output["id"] == int(identifier))
            if operation == "addCustomMode":
                width, height, fps, _ = values
                target["modes"].append({"id": str(len(target["modes"]) + 1),
                                        "size": {"width": int(width), "height": int(height)},
                                        "refreshRate": int(fps) / 1000})
            elif operation == "mode":
                if self.reject_modeset:
                    raise subprocess.CalledProcessError(1, command, stderr="configuration rejected")
                target["currentModeId"] = values[0]
            elif operation == "scale":
                target["scale"] = float(".".join(values))
            elif operation == "position":
                x, y = map(int, values[0].split(","))
                target["pos"] = {"x": x, "y": y}
            elif operation == "enable":
                target["enabled"] = True
            elif operation in ("primary", "priority"):
                priority = 1 if operation == "primary" else int(values[0])
                others = sorted((item for item in self.outputs.values()
                                 if item is not target and item["connected"] and item["enabled"]),
                                key=lambda item: item["priority"])
                others.insert(min(priority - 1, len(others)), target)
                for rank, item in enumerate(others, 1):
                    item["priority"] = rank
            elif operation in ("hdr", "wcg"):
                target[operation] = values[0] == "enable"
            else:
                raise AssertionError(arg)
        return SimpleNamespace(stdout="")


class Tests(unittest.TestCase):
    def setup_policy(self, outputs):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        fake = FakePlasma(outputs)
        target = policy.Policy(fake, Path(temporary.name) / "selected-output", sleep=lambda _: None)
        target.connectors = ["DP-4", "DP-1"]
        target.hdr = True
        return target, fake

    def test_lg_settings_survive_client_mode_and_hdr_configuration(self):
        physical = output()
        snapshot = copy.deepcopy(physical)
        target, fake = self.setup_policy({"DP-4": physical})
        target.prepare((2732, 2048, 120))
        virtual = fake.outputs[policy.VIRTUAL]
        self.assertEqual(fake.outputs["DP-4"], snapshot)
        self.assertEqual(virtual["priority"], 2)
        self.assertFalse(any(call[:len(policy.KWIN_SHORTCUT)] == policy.KWIN_SHORTCUT for call in fake.calls))
        self.assertEqual(policy.current_mode(virtual)["size"], {"width": 2732, "height": 2048})
        self.assertEqual(policy.current_mode(virtual)["refreshRate"], 120)
        self.assertEqual(virtual["scale"], 1.75)
        self.assertEqual(virtual["pos"], {"x": 2294, "y": 0})
        self.assertTrue(virtual["hdr"])
        self.assertEqual(target.state.read_text(), "Virtual-Moonlight\n")
        target.stop()
        self.assertEqual(fake.outputs["DP-4"], snapshot)

    def test_reconnect_repairs_old_virtual_primary_without_reordering_physical_screens(self):
        target, fake = self.setup_policy({
            "DP-4": output(priority=3),
            "DP-1": output("DP-1", 3, priority=2),
            policy.VIRTUAL: output(policy.VIRTUAL, 4, 2732, 2048, 120, 1.75, True, priority=1),
        })
        target.priorities.write_text(json.dumps({"DP-1": 1, "DP-4": 2}))
        original_modes = copy.deepcopy(fake.outputs[policy.VIRTUAL]["modes"])
        for _ in range(2):
            target.prepare((2732, 2048, 120))
            self.assertEqual(fake.outputs["DP-1"]["priority"], 1)
            self.assertEqual(fake.outputs["DP-4"]["priority"], 2)
            self.assertEqual(fake.outputs[policy.VIRTUAL]["priority"], 3)
            self.assertEqual(fake.outputs[policy.VIRTUAL]["modes"], original_modes)
        self.assertFalse(any(call[:len(policy.KWIN_SHORTCUT)] == policy.KWIN_SHORTCUT for call in fake.calls))
        self.assertEqual(target.state.read_text(), "Virtual-Moonlight\n")

    def test_multiple_physical_screens_keep_user_primary_and_place_stream_beyond_rightmost_screen(self):
        lg = output(priority=2)
        other = output("DP-1", 3, 1920, 1080, 60, 1, True, priority=1)
        other["pos"] = {"x": 2294, "y": 0}
        snapshots = copy.deepcopy({"DP-4": lg, "DP-1": other})
        target, fake = self.setup_policy({"DP-4": lg, "DP-1": other})
        target.prepare((2732, 2048, 120))
        for name, snapshot in snapshots.items():
            self.assertEqual(fake.outputs[name], snapshot)
        self.assertEqual(fake.outputs[policy.VIRTUAL]["priority"], 3)
        self.assertEqual(fake.outputs[policy.VIRTUAL]["pos"], {"x": 4214, "y": 0})

        # A user can select a different physical primary while streaming.
        # Reconnecting must preserve that choice rather than restore the snapshot.
        fake.outputs["DP-4"]["priority"] = 1
        fake.outputs["DP-1"]["priority"] = 2
        snapshots = copy.deepcopy({name: fake.outputs[name] for name in ("DP-4", "DP-1")})
        target.prepare((1920, 1080, 60))
        for name, snapshot in snapshots.items():
            self.assertEqual(fake.outputs[name], snapshot)
        self.assertEqual(fake.outputs[policy.VIRTUAL]["priority"], 3)
        self.assertFalse(any(call[:len(policy.KWIN_SHORTCUT)] == policy.KWIN_SHORTCUT for call in fake.calls))

    def test_unlisted_active_physical_output_keeps_primary_and_allows_cleanup(self):
        physical = output("HDMI-A-1", 5, 2560, 1440, 60, 1, False)
        snapshot = copy.deepcopy(physical)
        disabled = output()
        disabled["enabled"] = False
        disconnected = output("DP-1", 3)
        disconnected["connected"] = False
        target, fake = self.setup_policy({"DP-4": disabled, "DP-1": disconnected, "HDMI-A-1": physical})
        target.prepare((2732, 2048, 120))
        self.assertEqual(fake.outputs["HDMI-A-1"], snapshot)
        self.assertEqual(fake.outputs[policy.VIRTUAL]["priority"], 2)
        self.assertEqual(fake.outputs[policy.VIRTUAL]["pos"], {"x": 2560, "y": 0})
        self.assertFalse(any(call[:len(policy.KWIN_SHORTCUT)] == policy.KWIN_SHORTCUT for call in fake.calls))
        self.assertTrue(target.stop())
        self.assertNotIn(policy.VIRTUAL, fake.outputs)
        self.assertEqual(target.state.read_text(), "HDMI-A-1\n")
        self.assertEqual(fake.outputs["HDMI-A-1"], snapshot)

    def test_last_output_stays_available_after_disconnect(self):
        target, fake = self.setup_policy({})
        target.prepare((2732, 2048, 120))
        before = copy.deepcopy(fake.outputs[policy.VIRTUAL])
        self.assertEqual(before["priority"], 1)
        self.assertEqual(before["pos"], {"x": 0, "y": 0})
        self.assertIn([*policy.KWIN_SHORTCUT, "invokeShortcut", "ss", policy.FOCUS_ACTION, "default"], fake.calls)
        self.assertFalse(target.stop())
        self.assertEqual(fake.outputs[policy.VIRTUAL], before)
        self.assertTrue(target.pending.exists())
        target.idle()
        self.assertEqual(fake.outputs[policy.VIRTUAL], before)

    def test_cleanup_waits_for_a_connected_enabled_physical_output(self):
        target, fake = self.setup_policy({})
        target.prepare((2732, 2048, 120))
        target.stop()
        fake.outputs["DP-4"] = output()
        fake.outputs["DP-4"]["enabled"] = False
        self.assertFalse(target.cleanup())
        fake.outputs["DP-4"]["enabled"] = True
        self.assertTrue(target.cleanup())
        self.assertNotIn(policy.VIRTUAL, fake.outputs)
        self.assertEqual(target.state.read_text(), "DP-4\n")

    def test_reconnect_cancels_old_deferred_cleanup(self):
        target, fake = self.setup_policy({})
        target.prepare((2732, 2048, 120))
        target.stop()
        fake.outputs["DP-4"] = output()
        target.prepare((1920, 1080, 60))
        self.assertFalse(target.pending.exists())
        self.assertTrue(target.cleanup())
        self.assertIn(policy.VIRTUAL, fake.outputs)

    def test_mode_change_reuses_holder_and_existing_custom_modes(self):
        target, fake = self.setup_policy({})
        target.prepare((2732, 2048, 120))
        target.prepare((1920, 1080, 60))
        target.prepare((2732, 2048, 120))
        self.assertEqual(len(fake.outputs[policy.VIRTUAL]["modes"]), 2)
        self.assertFalse(any(call[:3] == ["systemctl", "--user", "stop"] for call in fake.calls))

    def test_stock_kwin_supports_sdr_and_rejects_false_hdr_success(self):
        target, fake = self.setup_policy({})
        fake.supports_hdr = False
        with self.assertRaisesRegex(RuntimeError, "does not advertise HDR"):
            target.prepare((2732, 2048, 120))
        self.assertFalse(target.state.exists())
        target.hdr = False
        target.prepare((2732, 2048, 120))
        self.assertEqual(target.state.read_text(), "Virtual-Moonlight\n")

    def test_rejected_configuration_does_not_publish_capture_target(self):
        target, fake = self.setup_policy({})
        fake.reject_modeset = True
        with self.assertRaisesRegex(RuntimeError, "configuration rejected"):
            target.prepare((2732, 2048, 120))
        self.assertFalse(target.state.exists())

    def test_repeated_prepare_keeps_first_physical_order_and_restores_survivors(self):
        target, fake = self.setup_policy({"DP-4": output(priority=1),
                                          "DP-1": output("DP-1", 3, priority=2)})
        target.prepare((2732, 2048, 120))
        saved = target.priorities.read_text()
        target.prepare((1920, 1080, 60))
        self.assertEqual(target.priorities.read_text(), saved)
        del fake.outputs["DP-4"]
        target.stop()
        self.assertEqual(fake.outputs["DP-1"]["priority"], 1)
        self.assertNotIn(policy.VIRTUAL, fake.outputs)
        self.assertFalse(target.priorities.exists())

    def test_reconnect_does_not_snapshot_streaming_priorities(self):
        target, fake = self.setup_policy({"DP-4": output(), "DP-1": output("DP-1", 3, priority=2)})
        target.prepare((2732, 2048, 120))
        saved = target.priorities.read_text()
        for name in ("DP-4", "DP-1"):
            fake.outputs[name]["connected"] = False
        self.assertFalse(target.stop())
        for name in ("DP-4", "DP-1"):
            fake.outputs[name]["connected"] = True
        target.prepare((2732, 2048, 120))
        self.assertEqual(target.priorities.read_text(), saved)
        target.stop()
        self.assertEqual(fake.outputs["DP-4"]["priority"], 1)
        self.assertEqual(fake.outputs["DP-1"]["priority"], 2)

    def test_missing_focus_service_does_not_block_streaming_alongside_lg(self):
        for missing in (False, True):
            with self.subTest(missing_action=missing):
                physical = output()
                before = copy.deepcopy(physical)
                target, fake = self.setup_policy({"DP-4": physical})
                fake.focus_error = not missing
                fake.focus_action_present = not missing
                target.prepare((2732, 2048, 120))
                self.assertEqual(fake.outputs["DP-4"], before)
                self.assertEqual(fake.outputs[policy.VIRTUAL]["priority"], 2)
                self.assertEqual(target.state.read_text(), "Virtual-Moonlight\n")
                self.assertFalse(any(call[:len(policy.KWIN_SHORTCUT)] == policy.KWIN_SHORTCUT for call in fake.calls))
                self.assertFalse(target.pending.exists())

    def test_headless_focus_failure_preserves_last_output(self):
        target, fake = self.setup_policy({})
        fake.focus_error = True
        with contextlib.redirect_stderr(io.StringIO()) as stderr:
            target.prepare((2732, 2048, 120))
        self.assertIn("native focus unavailable", stderr.getvalue())
        self.assertIn(policy.VIRTUAL, fake.outputs)
        self.assertEqual(fake.outputs[policy.VIRTUAL]["priority"], 1)
        self.assertEqual(target.state.read_text(), "Virtual-Moonlight\n")

    def test_modeset_failure_with_lg_removes_unprepared_holder(self):
        target, fake = self.setup_policy({"DP-4": output()})
        fake.reject_modeset = True
        with self.assertRaisesRegex(RuntimeError, "configuration rejected"):
            target.prepare((2732, 2048, 120))
        self.assertNotIn(policy.VIRTUAL, fake.outputs)
        self.assertEqual(fake.outputs["DP-4"]["priority"], 1)

    def test_dimension_limits_fail_before_any_commands(self):
        for size in [(0, 2048, 120), (2732, 99999, 120), (2732, 2048, 0), (2732, 2048)]:
            with self.subTest(size=size), self.assertRaises(ValueError):
                policy.dimensions(size)


if __name__ == "__main__":
    unittest.main()
