#!/usr/bin/env python3
"""Keep adaptive Sunshine attached to one graphical login, with bounded teardown."""

import os
from pathlib import Path
import signal
import stat
import subprocess
import sys
import threading


class SessionUnavailable(RuntimeError):
    pass


def session_identity(socket):
    try:
        info = socket.stat()
        if not stat.S_ISSOCK(info.st_mode):
            raise SessionUnavailable("Wayland socket is no longer a socket")
        result = subprocess.run(
            ["systemctl", "--system", "show", f"user@{os.getuid()}.service",
             "--property=ActiveState", "--property=InvocationID"],
            check=True, capture_output=True, text=True, timeout=2)
    except (OSError, subprocess.SubprocessError) as error:
        raise SessionUnavailable(f"cannot read graphical session identity: {error}") from error
    properties = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)
    invocation = properties.get("InvocationID", "")
    # A NixOS switch reloads the live user manager without replacing its
    # graphical session. Its InvocationID and the compositor socket still
    # identify the same session while the unit reports "reloading".
    if properties.get("ActiveState") not in {"active", "reloading"} or not invocation:
        raise SessionUnavailable("graphical user manager is no longer active")
    # A dead compositor can leave its socket inode behind. Desktop switching
    # also recycles the user manager, whose InvocationID cannot survive relogin.
    return info.st_dev, info.st_ino, invocation


def stop_child(child):
    # Popen owns this unreaped child; never find/kill processes by executable
    # name, process group, or a PID left over from an earlier session.
    if child.poll() is not None:
        return
    try:
        child.terminate()
    except ProcessLookupError:
        pass
    try:
        child.wait(timeout=5)
        return
    except subprocess.TimeoutExpired:
        print("Sunshine did not exit within 5 seconds; killing its owned child.", file=sys.stderr)
    try:
        child.kill()
    except ProcessLookupError:
        pass
    try:
        child.wait(timeout=1)
    except subprocess.TimeoutExpired:
        # Even SIGKILL cannot immediately release an uninterruptible kernel
        # wait. Do not wedge the supervisor; systemd still owns its cgroup.
        print("Sunshine is still awaiting kernel exit after SIGKILL.", file=sys.stderr)
        raise


def supervise(socket, expected_manager, command):
    stopping = threading.Event()
    for number in (signal.SIGTERM, signal.SIGINT):
        signal.signal(number, lambda _number, _frame: stopping.set())
    identity = session_identity(socket)
    if identity[2] != expected_manager:
        raise SessionUnavailable("user manager changed during capture selection")
    if stopping.is_set():
        return 0
    child = subprocess.Popen(command)
    try:
        while True:
            result = child.poll()
            if result is not None:
                return result if result >= 0 else 128 - result
            if stopping.wait(2):
                return 0
            if session_identity(socket) != identity:
                raise SessionUnavailable("graphical session changed")
    finally:
        stop_child(child)


def main():
    if len(sys.argv) < 4:
        print("Usage: sunshine-adaptive-supervise.py WAYLAND_SOCKET MANAGER_ID COMMAND [ARG...]", file=sys.stderr)
        return 64
    try:
        return supervise(Path(sys.argv[1]), sys.argv[2], sys.argv[3:])
    except SessionUnavailable as error:
        print(f"Restarting adaptive Sunshine: {error}.", file=sys.stderr)
        return 75
    except subprocess.TimeoutExpired:
        return 70


if __name__ == "__main__":
    sys.exit(main())
