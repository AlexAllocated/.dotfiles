"""Exercise the real adaptive supervisor without a desktop or Sunshine daemon."""

import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest


SOURCE = Path(__file__).parents[1] / "scripts/nixos/sunshine-adaptive-supervise.py"
MANAGER = "a" * 32


class AdaptiveSupervisorTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.socket_path = self.root / "wayland-0"
        self.wayland = socket.socket(socket.AF_UNIX)
        self.wayland.bind(str(self.socket_path))
        self.addCleanup(self.wayland.close)
        self.manager = self.root / "manager"
        self.manager.write_text(f"ActiveState=active\nInvocationID={MANAGER}\n")
        self.ready = self.root / "ready"
        self.terminated = self.root / "terminated"
        systemctl = self.root / "systemctl"
        systemctl.write_text(f"#!{sys.executable}\n"
                            "import os,pathlib,time\n"
                            "value=pathlib.Path(os.environ['TEST_MANAGER']).read_text()\n"
                            "if value == 'hang': time.sleep(30)\n"
                            "print(value)\n")
        systemctl.chmod(0o755)
        self.fake_child = self.root / "child.py"
        self.fake_child.write_text(
            "import os,pathlib,signal,sys,time\n"
            "def stop(*args):\n"
            " pathlib.Path(os.environ['TEST_TERMINATED']).touch()\n"
            " if os.environ['TEST_MODE'] != 'ignore': sys.exit(0)\n"
            "signal.signal(signal.SIGTERM, stop)\n"
            "pathlib.Path(os.environ['TEST_READY']).write_text(str(os.getpid()))\n"
            "if os.environ['TEST_MODE'] == 'exit': sys.exit(23)\n"
            "while True: time.sleep(.05)\n")
        self.unrelated = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self.addCleanup(self.finish, self.unrelated)

    @staticmethod
    def finish(process):
        if process.poll() is None:
            process.kill()
        process.wait(timeout=3)

    def launch(self, mode="cooperate", expected_manager=MANAGER, wait_ready=True):
        environment = os.environ | {
            "PATH": str(self.root) + os.pathsep + os.environ["PATH"],
            "TEST_MANAGER": str(self.manager), "TEST_READY": str(self.ready),
            "TEST_TERMINATED": str(self.terminated), "TEST_MODE": mode}
        process = subprocess.Popen(
            [sys.executable, str(SOURCE), str(self.socket_path), expected_manager,
             sys.executable, str(self.fake_child)], env=environment,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
        self.addCleanup(self.finish_group, process)
        if wait_ready:
            deadline = time.monotonic() + 3
            while not self.ready.exists():
                self.assertIsNone(process.poll(), "supervisor failed before starting its child")
                self.assertLess(time.monotonic(), deadline, "child did not become ready")
                time.sleep(.01)
        return process

    @staticmethod
    def finish_group(process):
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        process.communicate(timeout=3)

    def assert_finished(self, process, status, timeout=5):
        _, errors = process.communicate(timeout=timeout)
        self.assertEqual(process.returncode, status, errors)
        self.assertIsNone(self.unrelated.poll(), "cleanup killed an unrelated process")
        if self.ready.exists():
            self.assertFalse(Path("/proc", self.ready.read_text()).exists(), "owned child survived cleanup")
        return errors

    def test_cooperative_child_stops_on_supervisor_term(self):
        process = self.launch()
        process.terminate()
        self.assert_finished(process, 0)
        self.assertTrue(self.terminated.exists())

    def test_term_ignoring_child_is_killed_after_bounded_grace(self):
        process = self.launch("ignore")
        started = time.monotonic()
        process.terminate()
        errors = self.assert_finished(process, 0, timeout=9)
        self.assertGreaterEqual(time.monotonic() - started, 4.5)
        self.assertLess(time.monotonic() - started, 8)
        self.assertIn("killing its owned child", errors)
        self.assertTrue(self.terminated.exists())

    def test_manager_restart_releases_child_even_when_socket_is_unchanged(self):
        process = self.launch()
        inode = self.socket_path.stat().st_ino
        self.manager.write_text("ActiveState=active\nInvocationID=" + "b" * 32 + "\n")
        self.assert_finished(process, 75)
        self.assertEqual(self.socket_path.stat().st_ino, inode)
        self.assertTrue(self.terminated.exists())

    def test_manager_reload_keeps_child_in_the_same_session(self):
        process = self.launch()
        child_pid = self.ready.read_text()
        self.manager.write_text(f"ActiveState=reloading\nInvocationID={MANAGER}\n")
        # Remain alive past the supervisor's two-second identity check.
        with self.assertRaises(subprocess.TimeoutExpired):
            process.wait(timeout=3)
        self.assertEqual(self.ready.read_text(), child_pid)
        self.assertTrue(Path("/proc", child_pid).exists())
        self.assertFalse(self.terminated.exists())
        process.terminate()
        self.assert_finished(process, 0)

    def test_reloading_manager_can_start_child(self):
        self.manager.write_text(f"ActiveState=reloading\nInvocationID={MANAGER}\n")
        process = self.launch("exit")
        self.assert_finished(process, 23)

    def test_unavailable_manager_identity_does_not_start_child(self):
        for state, identity in (("inactive", MANAGER), ("failed", MANAGER),
                                ("active", ""), ("reloading", "")):
            with self.subTest(state=state, identity=identity):
                self.manager.write_text(f"ActiveState={state}\nInvocationID={identity}\n")
                process = self.launch(wait_ready=False)
                self.assert_finished(process, 75)
                self.assertFalse(self.ready.exists())

    def test_manager_read_timeout_releases_child(self):
        process = self.launch()
        self.manager.write_text("hang")
        self.assert_finished(process, 75, timeout=7)
        self.assertTrue(self.terminated.exists())

    def test_manager_changed_before_launch_does_not_start_child(self):
        process = self.launch(expected_manager="b" * 32, wait_ready=False)
        self.assert_finished(process, 75)
        self.assertFalse(self.ready.exists())

    def test_normal_child_exit_status_is_preserved(self):
        process = self.launch("exit")
        self.assert_finished(process, 23)
        self.assertFalse(self.terminated.exists())


if __name__ == "__main__":
    unittest.main()
