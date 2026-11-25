import importlib.util
import errno
import json
import os
from pathlib import Path
from types import SimpleNamespace
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


IMPORTER = module("razer_import", "scripts/nixos/razer-import-profiles.py")
CONTROL = module("razer_control", "scripts/nixos/razer-profile.py")
REAL_DEVICE_IDENTITIES = CONTROL.physical_device_identities


class RazerProfiles(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.generated = self.root / "generated"
        self.source = json.loads((ROOT / "razer/synapse-profiles.json").read_text())
        IMPORTER.generate(self.source, self.generated)
        self.manifest = json.loads((self.generated / "manifest.json").read_text())

    def mappings(self, device, profile):
        path = self.generated / "presets" / IMPORTER.DEVICES[device] / f"{profile}.json"
        return {m["name"]: m for m in json.loads(path.read_text())}

    def test_all_profiles_apply_to_all_three_devices(self):
        self.assertEqual(len(self.manifest["profiles"]), 18)
        for name in self.manifest["profiles"]:
            for device in IMPORTER.DEVICES:
                self.assertTrue((self.generated / "presets" / IMPORTER.DEVICES[device] / f"{name}.json").exists())
                if device != "mouse":
                    self.assertTrue(self.mappings(device, name))
        self.assertEqual(self.manifest["defaults"]["BG3"]["keypad"], "DEFAULT")
        self.assertEqual(self.manifest["defaults"]["Heroes"]["keypad"], "Heroes")

    def test_keyboard_swap_survives_every_game(self):
        for name in self.manifest["profiles"]:
            mappings = self.mappings("keyboard", name)
            self.assertEqual(mappings["Synapse: KEY_ESC"]["output_symbol"], "KEY_CAPSLOCK")
            self.assertEqual(mappings["Synapse: KEY_CAPS_LOCK"]["output_symbol"], "KEY_ESC")

    def test_hypershift_is_shared_and_held(self):
        mouse = self.mappings("mouse", "Satisfactory")
        keypad = self.mappings("keypad", "Satisfactory")
        self.assertEqual(mouse["Synapse: DKM_SB_02"]["output_symbol"],
                         "set(razer_hypershift, 1).hold().set(razer_hypershift, 0)")
        self.assertIn("$razer_hypershift", keypad["Synapse: KEY_3"]["output_symbol"])
        self.assertIn("hold_keys(KEY_LEFTCTRL, KEY_C)", keypad["Synapse: KEY_3"]["output_symbol"])
        self.assertIn("hold_keys(KEY_LEFTALT, KEY_F10)", mouse["Synapse: DKM_SB_03"]["output_symbol"])

    def test_macro_preserves_order_and_delays(self):
        mapping = self.mappings("mouse", "DEFAULT (1)")["Synapse: Button5"]
        self.assertEqual(mapping["target_uinput"], "keyboard + mouse")
        self.assertEqual(mapping["output_symbol"],
                         "key_down(BTN_RIGHT).key_down(KEY_SPACE).wait(200).key_up(KEY_SPACE).wait(300).key_up(BTN_RIGHT).wait(20)")

    def test_unknown_mapping_rejected(self):
        with self.assertRaises(ValueError):
            IMPORTER.compile_mappings([{"inputID": "KEY_A", "outputType": "unknown"}], {}, "keypad")

    def test_hardware_bridge_only_for_software_actions(self):
        for preset in (self.generated / "hardware").glob("*.json"):
            for mapping in json.loads(preset.read_text()):
                if mapping["name"].startswith("Synapse bridge:"):
                    self.assertIn(mapping["output_symbol"], ["KEY_F13", "KEY_F14", "KEY_F15", "KEY_F16"])

    def test_heroes_simple_actions_programmed_directly(self):
        self.assertEqual(self.mappings("mouse", "Heroes"), {})
        hardware = {m["name"]: m for m in json.loads((self.generated / "hardware/Heroes.json").read_text())}
        for source, key in [("RepeatScrollLeft", "KEY_Z"), ("RepeatScrollRight", "KEY_B"),
                            ("DKM_SB_02", "KEY_LEFTALT")]:
            self.assertEqual(hardware[f"Synapse direct: {source}"]["output_symbol"], key)

    def test_all_simple_mouse_actions_match_synapse_directly(self):
        checked = 0
        for entry in self.source["profiles"]:
            if entry["device"] != "mouse":
                continue
            profile = entry["profile"]
            hardware = {m["name"]: m for m in json.loads(
                (self.generated / "hardware" / f'{profile["name"]}.json').read_text())}
            software = self.mappings("mouse", profile["name"])
            shifted = {m["inputID"] for m in profile["mappings"] if m.get("isHyperShift")}
            for mapping in profile["mappings"]:
                source = mapping["inputID"]
                value = mapping.get("mapping", [mapping])[0]
                if mapping.get("isHyperShift") or source in shifted or value.get("outputType") != "keyboardGroup":
                    continue
                keys = value["keyboardGroup"]
                if not keys.get("key"):
                    continue
                expected = " + ".join(IMPORTER.ALIASES.get(key, key)
                                      for key in [*keys.get("modifiers", []), keys["key"]])
                with self.subTest(profile=profile["name"], source=source):
                    self.assertEqual(hardware[f"Synapse direct: {source}"]["output_symbol"], expected)
                    self.assertNotIn(f"Synapse: {source}", software)
                checked += 1
        self.assertGreater(checked, 80)

    def test_live_interface_enumeration_closes_devices(self):
        class Device:
            name = IMPORTER.DEVICES["mouse"]
            closed = False

            def capabilities(self, absinfo):
                return {1: [184], 17: [0]}

            def close(self):
                self.closed = True

        device = Device()
        with patch("evdev.list_devices", return_value=["/dev/input/test"]), \
             patch("evdev.InputDevice", return_value=device):
            result = CONTROL.mouse_interfaces(device.name)
        self.assertEqual(len(result), 1)
        self.assertTrue(device.closed)

    def test_interface_scan_tolerates_hotplug_and_pending_permissions(self):
        for error in (errno.ENOENT, errno.ENODEV, errno.EACCES):
            with self.subTest(error=error), \
                 patch("evdev.list_devices", return_value=["/dev/input/test"]), \
                 patch("evdev.InputDevice", side_effect=OSError(error, "not ready")):
                self.assertEqual(CONTROL.mouse_interfaces(IMPORTER.DEVICES["mouse"]), [])
        with patch("evdev.list_devices", return_value=["/dev/input/test"]), \
             patch("evdev.InputDevice", side_effect=OSError(errno.EIO, "I/O error")):
            with self.assertRaises(OSError):
                CONTROL.mouse_interfaces(IMPORTER.DEVICES["mouse"])

    def test_mouse_bridge_uses_keyboard_interface_with_leds(self):
        interfaces = [({1: [184], 2: [6]}, "consumer"),
                      ({1: [184], 17: [0, 1]}, "keyboard"),
                      ({1: [275], 2: [6]}, "mouse")]
        mappings = [{"input_combination": [{"type": 1, "code": 184}]}]
        CONTROL.bind_mouse_inputs(mappings, interfaces)
        self.assertEqual(mappings[0]["input_combination"][0]["origin_hash"], "keyboard")

    def test_missing_mouse_interface_rejected(self):
        with self.assertRaisesRegex(RuntimeError, "interface unavailable"):
            CONTROL.bind_mouse_inputs([{"input_combination": [{"type": 1, "code": 184}]}], [])

    def test_mouse_scroll_uses_pointer_interface(self):
        interfaces = [({1: [184], 2: [6]}, "consumer"),
                      ({1: [275], 2: [0, 1, 6]}, "mouse")]
        mappings = [{"input_combination": [{"type": 2, "code": 6}]}]
        CONTROL.bind_mouse_inputs(mappings, interfaces)
        self.assertEqual(mappings[0]["input_combination"][0]["origin_hash"], "mouse")

    def test_tartarus_thumb_uses_boot_keyboard_without_changing_main_keys(self):
        folder = self.generated / "presets" / IMPORTER.DEVICES["keypad"]
        keys = list(range(256))
        interfaces = [({1: keys, 2: [8], 3: [0, 1]}, "multifunction"),
                      ({1: keys, 17: [0, 1]}, "boot-keyboard")]
        with patch.object(CONTROL, "mouse_interfaces", return_value=interfaces):
            CONTROL.bind_keypad_thumb_presets(folder, IMPORTER.DEVICES["keypad"])
        count = 0
        for preset in folder.glob("*.json"):
            for mapping in json.loads(preset.read_text()):
                for event in mapping["input_combination"]:
                    if event["type"] == 1 and event["code"] in (56, 103, 105, 106, 108):
                        self.assertEqual(event["origin_hash"], "boot-keyboard")
                        count += 1
                    else:
                        self.assertNotIn("origin_hash", event)
        self.assertGreater(count, 50)

    def test_tartarus_thumb_rejects_missing_or_ambiguous_keyboard(self):
        folder = self.generated / "presets" / IMPORTER.DEVICES["keypad"]
        before = {p: p.read_bytes() for p in folder.glob("*.json")}
        keyboard = {1: list(range(256)), 17: [0, 1]}
        for interfaces in ([], [(keyboard, "one"), (keyboard, "two")]):
            with self.subTest(interfaces=interfaces), \
                 patch.object(CONTROL, "mouse_interfaces", return_value=interfaces):
                with self.assertRaisesRegex(RuntimeError, "unavailable or ambiguous"):
                    CONTROL.bind_keypad_thumb_presets(folder, IMPORTER.DEVICES["keypad"])
            self.assertEqual(before, {p: p.read_bytes() for p in folder.glob("*.json")})

    def test_direct_mouse_profile_does_not_start_injector(self):
        state = self.root / "state"
        interfaces = [({1: list(range(256)), 17: [0]}, "keyboard"),
                      ({1: list(range(256, 280)), 2: [0, 1, 6]}, "mouse")]
        with patch.object(CONTROL, "bus") as bus, \
             patch.object(CONTROL, "run", return_value=IMPORTER.DEVICES["mouse"]), \
             patch.object(CONTROL, "mouse_interfaces", return_value=interfaces):
            CONTROL.apply(self.generated, state, self.manifest, "Heroes", "hardware", 1)
        self.assertNotIn("start_injecting", [call.args[0] for call in bus.call_args_list])
        self.assertEqual(json.loads((state / "applied.json").read_text())["profile"], "Heroes")

    def published_wow(self):
        state = self.root / "state"
        state.mkdir()
        transaction = CONTROL.prepare(self.generated, state, self.manifest, "WoW", IMPORTER.DEVICES)
        config = self.root / "config"
        CONTROL.publish_config(config, transaction, state)
        (state / "current").write_text("WoW\n")
        (state / "applied.json").write_text('{"profile":"WoW"}\n')
        (state / "runtime.json").write_text('{"receipt":"previous"}\n')
        args = SimpleNamespace(source=self.generated, state=state, config=config,
                               command="apply-profile", profile="Heroes", hardware="hardware", attempts=1)
        return args, transaction

    def test_mouse_timeout_keeps_published_profile_and_unaffected_injectors(self):
        args, transaction = self.published_wow()
        # The receiver's newly discovered alias differs from the published one.
        available = ["Razer Razer Basilisk V3 Pro 35K", IMPORTER.DEVICES["keypad"]]
        hardware_profiles = []
        def run(*command):
            if command[0] == "input-remapper-control":
                return "\n".join(available)
            if command[-1] == "validate":
                return ""
            hardware_profiles.append(command[-1])
            raise RuntimeError("receiver Status.TIMEOUT")
        with patch.object(CONTROL, "run", side_effect=run), \
             patch.object(CONTROL, "bus") as bus, \
             patch.object(CONTROL, "mouse_interfaces", return_value=[({1: list(range(256)), 17: [0]}, "boot")]):
            with self.assertRaisesRegex(RuntimeError, "before switching input mappings.*mouse restore failed"):
                CONTROL.execute(args)
        bus.assert_not_called()
        self.assertEqual(hardware_profiles, ["Heroes", "WoW"])
        self.assertEqual(args.config.resolve(), transaction)
        self.assertEqual((args.state / "current").read_text(), "WoW\n")
        self.assertEqual((args.state / "applied.json").read_text(), '{"profile":"WoW"}\n')
        self.assertFalse((args.state / "runtime.json").exists())

    def test_mouse_rebind_failure_restores_hardware_without_switching_inputs(self):
        args, transaction = self.published_wow()
        hardware_profiles = []
        def run(*command):
            if command[0] == "input-remapper-control":
                return IMPORTER.DEVICES["mouse"]
            if command[-1] != "validate":
                hardware_profiles.append(command[-1])
            return ""
        with patch.object(CONTROL, "run", side_effect=run), \
             patch.object(CONTROL, "bus") as bus, \
             patch.object(CONTROL, "bind_mouse_presets", side_effect=CONTROL.MouseInterfaceUnavailable("udev timeout")):
            with self.assertRaisesRegex(RuntimeError, "before switching input mappings.*restored mouse profile WoW"):
                CONTROL.execute(args)
        bus.assert_not_called()
        self.assertEqual(hardware_profiles, ["Heroes", "WoW"])
        self.assertEqual(args.config.resolve(), transaction)
        self.assertEqual((args.state / "current").read_text(), "WoW\n")
        self.assertFalse((args.state / "runtime.json").exists())

    def test_invalid_keypad_interface_leaves_hardware_and_injectors_alone(self):
        args, transaction = self.published_wow()
        with patch.object(CONTROL, "run", return_value="\n".join(IMPORTER.DEVICES.values())) as run, \
             patch.object(CONTROL, "bus") as bus, \
             patch.object(CONTROL, "mouse_interfaces", return_value=[]):
            with self.assertRaisesRegex(RuntimeError, "before switching input mappings.*Tartarus thumb"):
                CONTROL.execute(args)
        bus.assert_not_called()
        self.assertFalse(any("apply-profile" in call.args for call in run.call_args_list))
        self.assertEqual(args.config.resolve(), transaction)
        self.assertEqual((args.state / "runtime.json").read_text(), '{"receipt":"previous"}\n')

    def test_hardware_preparation_precedes_input_switch_with_current_mouse_alias(self):
        state = self.root / "state"
        alias = "Razer Razer Basilisk V3 Pro 35K"
        available = [alias, IMPORTER.DEVICES["keypad"]]
        events = []
        def run(*command):
            if command[0] == "input-remapper-control":
                return "\n".join(available)
            events.append(("hardware", command[-1]))
            return ""
        def bus(method, signature=None, *arguments):
            events.append((method, *arguments))
            return "b true" if method == "start_injecting" else 's "RUNNING"'
        interfaces = [({1: list(range(256)), 17: [0]}, "boot"),
                      ({1: list(range(256, 280)), 2: [0, 1, 6]}, "mouse")]
        with patch.object(CONTROL, "run", side_effect=run), \
             patch.object(CONTROL, "bus", side_effect=bus), \
             patch.object(CONTROL, "mouse_interfaces", return_value=interfaces):
            transaction = CONTROL.apply(self.generated, state, self.manifest, "WoW", "hardware", 1)
        self.assertEqual(events[0], ("hardware", "WoW"))
        self.assertIn(("stop_injecting", alias), events)
        self.assertIn(("start_injecting", IMPORTER.DEVICES["keypad"], "WoW"), events)
        self.assertTrue((transaction / "presets" / alias / "WoW.json").exists())
        applied = json.loads((state / "applied.json").read_text())
        self.assertEqual(applied["devices"]["mouse"], alias)

    def test_hid_rebind_waits_without_reapplying_hardware(self):
        keyboard = ({1: list(range(256)), 17: [0]}, "keyboard")
        pointer = ({1: list(range(256, 280)), 2: [0, 1, 6]}, "mouse")
        state = self.root / "state"
        with patch.object(CONTROL, "bus"), \
             patch.object(CONTROL, "run", return_value=IMPORTER.DEVICES["mouse"]) as run, \
             patch.object(CONTROL, "mouse_interfaces", side_effect=[[], [keyboard], [keyboard, pointer]]) as scan, \
             patch.object(CONTROL.time, "sleep"):
            CONTROL.apply(self.generated, state, self.manifest, "Heroes", "hardware", 1)
        self.assertEqual(scan.call_count, 3)
        self.assertEqual(sum(call.args[0] == "hardware" for call in run.call_args_list), 1)
        self.assertEqual(json.loads((state / "applied.json").read_text())["profile"], "Heroes")

    def test_missing_interfaces_time_out_without_publishing_partial_presets(self):
        folder = self.generated / "presets" / IMPORTER.DEVICES["mouse"]
        before = {p: p.read_bytes() for p in folder.glob("*.json")}
        with patch.object(CONTROL, "mouse_interfaces", return_value=[]), \
             patch.object(CONTROL.time, "monotonic", side_effect=[0, 0, 11]), \
             patch.object(CONTROL.time, "sleep"):
            with self.assertRaisesRegex(CONTROL.MouseInterfaceUnavailable, "within 10s"):
                CONTROL.bind_mouse_presets(folder, IMPORTER.DEVICES["mouse"])
        self.assertEqual(before, {p: p.read_bytes() for p in folder.glob("*.json")})

    def test_sync_retries_are_bounded_and_stop_after_success(self):
        commands = self.root / "bin"
        commands.mkdir()
        attempts = self.root / "attempts"
        sleeps = self.root / "sleeps"
        profile = commands / "razer-profile"
        profile.write_text(f'#!{shutil.which("bash")}\n'
                           'echo attempt >> "$ATTEMPTS"\n'
                           '[[ "$(wc -l < "$ATTEMPTS")" -ge "$SUCCEED_AFTER" ]]\n')
        sleep = commands / "sleep"
        sleep.write_text(f'#!{shutil.which("bash")}\necho "$*" >> "$SLEEPS"\n')
        profile.chmod(0o755)
        sleep.chmod(0o755)
        for succeed_after, expected_calls, expected_sleeps, expected_status in (
                (1, 1, 0, 0), (2, 2, 1, 0), (99, 3, 2, 1)):
            with self.subTest(succeed_after=succeed_after):
                attempts.unlink(missing_ok=True)
                sleeps.unlink(missing_ok=True)
                env = {**os.environ, "PATH": f'{commands}:{os.environ["PATH"]}',
                       "ATTEMPTS": str(attempts), "SLEEPS": str(sleeps),
                       "SUCCEED_AFTER": str(succeed_after)}
                result = subprocess.run(["bash", str(ROOT / "scripts/nixos/razer-profile-sync.sh")],
                                        env=env, capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, expected_status, result.stderr)
                self.assertEqual(len(attempts.read_text().splitlines()), expected_calls)
                self.assertEqual(sleeps.read_text().splitlines() if sleeps.exists() else [],
                                 ["30"] * expected_sleeps)

    def test_mouse_alias_and_missing_devices(self):
        self.assertEqual(CONTROL.connected(self.manifest, ["Razer Razer Basilisk V3 Pro 35K"]),
                         {"mouse": "Razer Razer Basilisk V3 Pro 35K"})
        self.assertEqual(CONTROL.connected(self.manifest, ["Generic Mouse"]), {})

    def test_cable_takes_priority_with_receiver_still_connected(self):
        wired = self.manifest["devices"]["mouse"]
        receiver = "Razer Razer Basilisk V3 Pro 35K"
        for available in ([receiver, wired], [wired, receiver]):
            with self.subTest(available=available):
                self.assertEqual(CONTROL.connected(self.manifest, available), {"mouse": wired})
        self.assertEqual(CONTROL.connected(self.manifest, [receiver]), {"mouse": receiver})

    def test_each_transaction_has_unique_shift_state_and_all_presets(self):
        devices = self.manifest["devices"]
        first = CONTROL.prepare(self.generated, self.root, self.manifest, "Satisfactory", devices)
        second = CONTROL.prepare(self.generated, self.root, self.manifest, "Satisfactory", devices)
        for device in devices.values():
            self.assertEqual(len(list((first / "presets" / device).glob("*.json"))), 18)
        file = Path("presets") / devices["mouse"] / "Satisfactory.json"
        self.assertNotEqual((first / file).read_text(), (second / file).read_text())
        self.assertIn(f"razer_hypershift_{first.name}", (first / file).read_text())

    def test_previous_config_backed_up_and_symlink_updates(self):
        config = self.root / "config"
        config.mkdir()
        (config / "custom.json").write_text("original")
        first = self.root / "first"
        first.mkdir()
        CONTROL.publish_config(config, first, self.root)
        backups = list(self.root.glob("legacy-input-remapper-*"))
        self.assertEqual(len(backups), 1)
        self.assertEqual((backups[0] / "custom.json").read_text(), "original")
        second = self.root / "second"
        second.mkdir()
        CONTROL.publish_config(config, second, self.root)
        self.assertEqual(config.resolve(), second)
        self.assertTrue(first.exists())

    def test_rejected_injector_is_not_reported_applied(self):
        calls = []
        def bus(method, signature=None, *args):
            calls.append((method, args))
            return "b false" if method == "start_injecting" else ""
        state = self.root / "state"
        with patch.object(CONTROL, "bus", bus), patch.object(CONTROL, "run", return_value=IMPORTER.DEVICES["keyboard"]):
            with self.assertRaisesRegex(RuntimeError, "rejected"):
                CONTROL.apply(self.generated, state, self.manifest, "Heroes", "hardware", 1)
        self.assertFalse((state / "applied.json").exists())


class ReapplyGuard(unittest.TestCase):
    def setUp(self):
        RazerProfiles.setUp(self)
        self.state = self.root / "state"
        self.state.mkdir()
        self.config = self.root / "config"
        self.devices = {"keyboard": IMPORTER.DEVICES["keyboard"]}
        self.transaction = CONTROL.prepare(self.generated, self.state, self.manifest, "WoW", self.devices)
        (self.state / "applied.json").write_text(json.dumps({
            "profile": "WoW", "devices": self.devices, "config": str(self.transaction),
        }))
        (self.state / "current").write_text("WoW\n")
        CONTROL.publish_config(self.config, self.transaction, self.state)
        self.daemon = {"boot_id": "boot-one", "owner": ":1.33",
                       "process": {"pid": 50, "start_ticks": 100},
                       "children": [{"pid": 51, "start_ticks": 110}]}
        self.physical = {"keyboard": [{"event": "event14", "sysfs": "/devices/input17",
                                      "rdev": 123, "inode": 200}]}
        self.mock_run = self.enterContext(patch.object(CONTROL, "run", return_value=self.devices["keyboard"]))
        self.mock_bus = self.enterContext(patch.object(CONTROL, "bus", return_value='s "RUNNING"'))
        self.mock_daemon = self.enterContext(patch.object(CONTROL, "daemon_identity", side_effect=lambda: json.loads(json.dumps(self.daemon))))
        self.mock_physical = self.enterContext(patch.object(CONTROL, "physical_device_identities", side_effect=lambda devices: json.loads(json.dumps(self.physical))))

    def record(self):
        CONTROL.record_runtime(self.generated, self.state, self.config, self.manifest, "WoW")

    def current(self):
        return CONTROL.reapply_is_current(self.generated, self.state, self.config, self.manifest, "WoW")

    def args(self, command):
        return SimpleNamespace(source=self.generated, state=self.state, config=self.config,
                               command=command, profile="WoW", hardware="hardware", attempts=1)

    def test_legacy_success_is_not_automatically_adopted(self):
        self.assertFalse(self.current())
        self.assertFalse((self.state / "runtime.json").exists())
        self.mock_run.assert_not_called()

    def test_healthy_reapply_does_not_touch_input_or_hardware(self):
        self.record()
        self.mock_run.reset_mock()
        self.mock_bus.reset_mock()
        with patch.object(CONTROL, "apply") as apply, patch.object(CONTROL, "publish_config") as publish:
            CONTROL.execute(self.args("reapply-profile"))
        apply.assert_not_called()
        publish.assert_not_called()
        self.assertEqual([call.args[0] for call in self.mock_run.call_args_list], ["input-remapper-control"] * 2)
        self.assertEqual([call.args[0] for call in self.mock_bus.call_args_list], ["get_state"])

    def test_explicit_apply_bypasses_healthy_guard_and_records_after_publication(self):
        self.record()
        actions = []
        def publish(config, transaction, state):
            actions.append("publish")
            (state / "current").write_text("old\n")
        def record(*args):
            self.assertEqual((self.state / "current").read_text(), "WoW\n")
            actions.append("record")
        with patch.object(CONTROL, "reapply_is_current") as guard, \
             patch.object(CONTROL, "apply", return_value=self.transaction) as apply, \
             patch.object(CONTROL, "publish_config", side_effect=publish), \
             patch.object(CONTROL, "record_runtime", side_effect=record):
            CONTROL.execute(self.args("apply-profile"))
        guard.assert_not_called()
        apply.assert_called_once()
        self.assertEqual(actions, ["publish", "record"])

    def test_source_preset_and_config_edits_invalidate_receipt(self):
        self.record()
        paths = [self.generated / "hardware/WoW.json",
                 self.transaction / "presets" / self.devices["keyboard"] / "WoW.json",
                 self.transaction / "config.json",
                 self.transaction / "source/manifest.json"]
        for path in paths:
            with self.subTest(path=path):
                original = path.read_bytes()
                path.write_text('[]\n')
                self.assertFalse(self.current())
                path.write_bytes(original)
                self.assertTrue(self.current())

    def test_profile_and_published_transaction_must_match(self):
        self.record()
        self.assertFalse(CONTROL.reapply_is_current(self.generated, self.state, self.config, self.manifest, "Heroes"))
        original = (self.state / "applied.json").read_text()
        applied = json.loads(original)
        for key, value in [("profile", "Heroes"), ("devices", {}), ("config", str(self.root / "other"))]:
            with self.subTest(key=key):
                (self.state / "applied.json").write_text(json.dumps({**applied, key: value}))
                self.assertFalse(self.current())
        (self.state / "applied.json").write_text(original)
        self.assertTrue(self.current())

    def test_reconnect_reboot_and_injector_replacement_invalidate_receipt(self):
        self.record()
        for mapping, key, value in [(self.daemon, "boot_id", "boot-two"),
                                    (self.daemon, "owner", ":1.44"),
                                    (self.daemon, "process", {"pid": 50, "start_ticks": 900}),
                                    (self.daemon, "children", [{"pid": 52, "start_ticks": 200}]),
                                    (self.physical["keyboard"][0], "sysfs", "/devices/input18"),
                                    (self.physical["keyboard"][0], "inode", 201)]:
            with self.subTest(key=key):
                original = mapping[key]
                mapping[key] = value
                self.assertFalse(self.current())
                mapping[key] = original
                self.assertTrue(self.current())

    def test_added_or_missing_device_cannot_skip(self):
        self.record()
        for value in ["", "\n".join(self.manifest["devices"].values())]:
            with self.subTest(devices=value):
                self.mock_run.return_value = value
                self.assertFalse(self.current())

    def test_both_cable_transitions_require_reapply_with_receiver_still_present(self):
        # Both transports can belong to the same logical device group. Merely
        # checking that the group is RUNNING misses an injector on the old cable.
        wired = {"event": "event20", "sysfs": "/devices/usb/wired/input20",
                 "rdev": 124, "inode": 201}
        self.physical["keyboard"].append(wired)
        self.record()
        self.physical["keyboard"].remove(wired)
        self.assertFalse(self.current())
        # Once the surviving transport is reconciled, duplicate events are safe.
        self.record()
        self.assertTrue(self.current())
        # Plugging the cable back in must also invalidate the wireless receipt,
        # even if input-remapper merges both transports under one group name.
        self.physical["keyboard"].append(wired)
        self.assertFalse(self.current())
        self.record()
        self.assertTrue(self.current())

    def test_unhealthy_injector_or_missing_observation_cannot_skip(self):
        self.record()
        for value in ['s "STOPPED"', 's "STARTING"', 's "ERROR"', 's "UNKNOWN"']:
            with self.subTest(state=value):
                self.mock_bus.return_value = value
                self.assertFalse(self.current())
        self.mock_bus.return_value = 's "RUNNING"'
        for error in [FileNotFoundError("reconnected"), PermissionError("unavailable"), RuntimeError("D-Bus unavailable")]:
            with self.subTest(error=error):
                self.mock_daemon.side_effect = error
                self.assertFalse(self.current())

    def test_identity_change_during_snapshot_cannot_skip(self):
        self.record()
        changed = {**self.daemon, "children": []}
        self.mock_daemon.side_effect = [self.daemon, changed]
        self.assertFalse(self.current())

    def test_device_change_during_snapshot_cannot_seed_receipt(self):
        self.mock_physical.side_effect = [self.physical, {"keyboard": []}]
        with self.assertRaisesRegex(RuntimeError, "changed while checking"):
            self.record()
        self.assertFalse((self.state / "runtime.json").exists())

    def test_seed_rejects_selected_profile_mismatch(self):
        (self.state / "current").write_text("Heroes\n")
        with self.assertRaisesRegex(RuntimeError, "selected Razer profile has changed"):
            self.record()
        self.assertFalse((self.state / "runtime.json").exists())

    def test_permission_reconciliation_does_not_change_physical_identity(self):
        sys_input = self.root / "sys"
        dev_input = self.root / "dev"
        (sys_input / "event14/device").mkdir(parents=True)
        dev_input.mkdir()
        (sys_input / "event14/device/name").write_text(self.devices["keyboard"])
        event = dev_input / "event14"
        event.touch()
        # Call the real scanner rather than the snapshot fixture's mock.
        before = REAL_DEVICE_IDENTITIES(self.devices, sys_input, dev_input)
        event.chmod(0o600)
        after = REAL_DEVICE_IDENTITIES(self.devices, sys_input, dev_input)
        self.assertEqual(before, after)

    def test_same_generated_source_at_new_store_path_still_skips(self):
        self.record()
        relocated = self.root / "new-store-path"
        shutil.copytree(self.generated, relocated)
        self.assertTrue(CONTROL.reapply_is_current(relocated, self.state, self.config, self.manifest, "WoW"))

    def test_failed_receipt_does_not_roll_back_working_input_or_keep_stale_receipt(self):
        self.record()
        with patch.object(CONTROL, "apply", return_value=self.transaction) as apply, \
             patch.object(CONTROL, "record_runtime", side_effect=RuntimeError("device disappeared")):
            CONTROL.execute(self.args("apply-profile"))
        apply.assert_called_once()
        self.assertFalse((self.state / "runtime.json").exists())

    def test_empty_hardware_only_mapping_requires_no_running_injector(self):
        mouse = {"mouse": self.manifest["devices"]["mouse"]}
        transaction = CONTROL.prepare(self.generated, self.state, self.manifest, "Heroes", mouse)
        (self.state / "applied.json").write_text(json.dumps({
            "profile": "Heroes", "devices": mouse, "config": str(transaction),
        }))
        (self.state / "current").write_text("Heroes\n")
        CONTROL.publish_config(self.config, transaction, self.state)
        self.mock_run.return_value = mouse["mouse"]
        self.mock_physical.side_effect = None
        self.mock_physical.return_value = {"mouse": [{"event": "event10"}]}
        with patch.object(CONTROL, "mouse_interfaces", return_value=[]):
            for state in ['s "STOPPED"', 's "UNKNOWN"']:
                self.mock_bus.return_value = state
                CONTROL.record_runtime(self.generated, self.state, self.config, self.manifest, "Heroes")
                self.assertTrue(CONTROL.reapply_is_current(self.generated, self.state, self.config, self.manifest, "Heroes"))
            self.mock_bus.return_value = 's "RUNNING"'
            self.assertFalse(CONTROL.reapply_is_current(self.generated, self.state, self.config, self.manifest, "Heroes"))


if __name__ == "__main__":
    unittest.main()
