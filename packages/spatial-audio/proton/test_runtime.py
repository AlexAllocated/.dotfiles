"""Exercise the complete compatibility tool in a fresh prefix and silent sink."""

import argparse
import array
import math
import time
import json
import os
import shutil
import signal
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tool", type=Path)
    parser.add_argument("client64", type=Path)
    parser.add_argument("client32", type=Path)
    parser.add_argument("--sink-channels", type=int, choices=(2, 8), default=8)
    parser.add_argument(
        "--host",
        type=Path,
        help="Test scene export, renderer crash and same-stream recovery",
    )
    parser.add_argument("--pipewire-configuration", type=Path)
    parser.add_argument("--inside", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    # A single FHS instance shares the wineserver socket and fsync memory between
    # launches. Separate steam-run calls give each process a different /dev/shm.
    if not args.inside and not Path("/bin/bash").exists():
        runtime = (
            Path.home() / ".local/share/Steam/steamapps/common/SteamLinuxRuntime_4/run"
        )
        if not runtime.is_file():
            raise RuntimeError(
                "Install Steam Linux Runtime 4 before testing this Proton build"
            )
        environment = dict(os.environ)
        for name in ("pactl", "pipewire", "pw-dump", "parec"):
            environment["SPATIAL_TEST_" + name.upper().replace("-", "_")] = str(
                Path(shutil.which(name)).resolve()
            )
        options = ["--sink-channels", str(args.sink_channels)]
        if args.host:
            options += [
                "--host",
                str(args.host.resolve()),
                "--pipewire-configuration",
                str(args.pipewire_configuration.resolve()),
            ]
        subprocess.run(
            [
                "steam-run",
                str(runtime),
                "--terminate-idle-timeout=1",
                "--terminate-timeout=5",
                "--",
                "python3",
                str(Path(__file__).resolve()),
                str(args.tool.resolve()),
                str(args.client64.resolve()),
                str(args.client32.resolve()),
                "--inside",
                *options,
            ],
            check=True,
            env=environment,
        )
        return
    with tempfile.TemporaryDirectory(prefix="spatial-proton-") as temporary:
        root = Path(temporary)
        sink = "spatial_proton_" + str(os.getpid())
        pactl = os.environ.get("SPATIAL_TEST_PACTL", "pactl")
        module = subprocess.check_output(
            [
                pactl,
                "load-module",
                "module-null-sink",
                "sink_name=" + sink,
                "rate=48000",
                "channels=" + str(args.sink_channels),
                "channel_map="
                + (
                    "front-left,front-right"
                    if args.sink_channels == 2
                    else "front-left,front-right,front-center,lfe,rear-left,rear-right,side-left,side-right"
                ),
            ],
            text=True,
        ).strip()
        env = dict(
            os.environ,
            STEAM_COMPAT_DATA_PATH=str(root),
            STEAM_COMPAT_CLIENT_INSTALL_PATH=str(Path.home() / ".local/share/Steam"),
            SteamAppId="0",
            SteamGameId="0",
            PULSE_SINK=sink,
            WINEDEBUG="-all",
            WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=d",
        )
        reports = []
        processes = []
        application_groups = []
        prefixes = []

        def cleanup_prefix(prefix):
            cleanup = dict(env, WINEPREFIX=str(prefix))
            subprocess.run(
                [str(args.tool.resolve() / "files/bin/wineserver"), "-k"],
                env=cleanup,
                timeout=10,
            )
            # Wine's service processes can survive their server after a failed
            # startup. Scope cleanup to this fixture's exact temporary prefix,
            # even if a service has detached from our original process group.
            expected = os.fsencode(str(prefix).rstrip("/"))
            for process in Path("/proc").iterdir():
                if not process.name.isdigit():
                    continue
                descriptor = None
                try:
                    descriptor = os.pidfd_open(int(process.name))
                    values = (process / "environ").read_bytes().split(b"\0")
                    if any(
                        value.startswith(b"WINEPREFIX=")
                        and value[11:].rstrip(b"/") == expected
                        for value in values
                    ):
                        signal.pidfd_send_signal(descriptor, signal.SIGKILL)
                except (ProcessLookupError, PermissionError, FileNotFoundError):
                    pass
                finally:
                    if descriptor is not None:
                        os.close(descriptor)

        receiver = None
        report = root / "not-started.txt"
        log = (root / "host.log").open("w+")
        pw_env = dict(
            os.environ,
            XDG_RUNTIME_DIR=str(root),
            PIPEWIRE_CONFIG_DIR=str(args.pipewire_configuration),
        )

        def start(command, environment, output=log):
            process = subprocess.Popen(
                command, env=environment, stdout=output, stderr=log
            )
            processes.append(process)
            return process

        def host():
            return start([str(args.host.resolve()), str(root / "scene.sock")], pw_env)

        def graph():
            return json.loads(
                subprocess.check_output(
                    [os.environ.get("SPATIAL_TEST_PW_DUMP", "pw-dump")], env=pw_env
                )
            )

        def wait_for(test, seconds=15):
            end = time.monotonic() + seconds
            while time.monotonic() < end:
                value = test()
                if value:
                    return value
                time.sleep(0.025)
            raise AssertionError("Timed out waiting for spatial transport state")

        def streams():
            return [
                o
                for o in graph()
                if o.get("type") == "PipeWire:Interface:Node"
                and o.get("info", {}).get("props", {}).get("spatial.active") is True
            ]

        try:
            if args.host:
                if not args.pipewire_configuration:
                    raise ValueError("--host requires --pipewire-configuration")
                start([os.environ.get("SPATIAL_TEST_PIPEWIRE", "pipewire")], pw_env)
                wait_for(lambda: (root / "pipewire-0").exists())
                receiver = host()
                wait_for(lambda: (root / "scene.sock").exists())
                env["WINE_SPATIAL_SOCKET"] = str(root / "scene.sock")
            for bits, client in ((64, args.client64), (32, args.client32)):
                compat = root / f"compat-{bits}"
                compat.mkdir()
                env["STEAM_COMPAT_DATA_PATH"] = str(compat)
                prefixes.append(compat / "pfx")
                report = root / f"result-{bits}.txt"
                env["SPATIAL_TEST_LOG"] = "Z:" + str(report).replace("/", "\\")
                application = subprocess.Popen(
                    [
                        str(args.tool.resolve() / "proton"),
                        "waitforexitandrun",
                        str(client.resolve()),
                    ],
                    env=env,
                    start_new_session=True,
                )
                processes.append(application)
                application_groups.append(application.pid)
                capture = None
                raw = None
                try:
                    if args.host:
                        first = wait_for(lambda: streams(), 60)[0]
                        identity = first["info"]["props"]["spatial.stream"]
                        epoch = first["info"]["props"]["spatial.generation"]
                        inputs = json.loads(
                            subprocess.check_output(
                                [pactl, "--format=json", "list", "sink-inputs"],
                                text=True,
                            )
                        )
                        tagged = [
                            i
                            for i in inputs
                            if i.get("properties", {}).get("wine.spatial.stream")
                            == identity
                        ]
                        assert len(tagged) == 1
                        assert len(tagged[0]["channel_map"].split(",")) == 8, tagged[0][
                            "channel_map"
                        ]
                        subprocess.run(
                            [pactl, "move-sink-input", str(tagged[0]["index"]), sink],
                            check=True,
                        )
                        raw = (root / f"capture-{bits}.f32").open("wb")
                        capture = start(
                            [
                                os.environ.get("SPATIAL_TEST_PAREC", "parec"),
                                "--record",
                                f"--device={sink}.monitor",
                                "--format=float32le",
                                "--rate=48000",
                                "--channels=8",
                            ],
                            os.environ.copy(),
                            raw,
                        )
                        time.sleep(0.15)
                        receiver.kill()
                        receiver.wait(timeout=5)
                        offset = raw.tell()
                        (root / "scene.sock").unlink()
                        time.sleep(0.15)
                        receiver = host()
                        renewed = wait_for(
                            lambda: [
                                o
                                for o in streams()
                                if o["info"]["props"]["spatial.stream"] == identity
                                and o["info"]["props"]["spatial.generation"] != epoch
                            ],
                            2,
                        )[0]
                        assert renewed["info"]["props"]["spatial.generation"] != epoch
                        print(
                            f"{bits}-bit: Steam runtime scene export recovered with the same stream identity and a fresh generation",
                            flush=True,
                        )
                    code = application.wait(timeout=90)
                finally:
                    if capture:
                        capture.terminate()
                        capture.wait(timeout=5)
                        raw.close()
                if args.host:
                    pcm = array.array("f")
                    pcm.frombytes((root / f"capture-{bits}.f32").read_bytes()[offset:])
                    energy = sum(x * x for x in pcm)
                    assert (
                        len(pcm) > 48000
                        and all(math.isfinite(x) for x in pcm)
                        and energy > 0.0001
                    ), (len(pcm), energy, offset)
                result = subprocess.CompletedProcess(application.args, code)
                text = (
                    report.read_text()
                    if report.exists()
                    else "No client report was produced"
                )
                print(
                    f"{bits}-bit client, exit {result.returncode}: {text}", flush=True
                )
                result.check_returncode()
                assert "capacity=16" in text and "PASS" in text, text
                reports.append({"bits": bits, "report": text})
                cleanup_prefix(compat / "pfx")
            print(json.dumps(reports, indent=2), flush=True)
        except BaseException:
            log.flush()
            print((root / "host.log").read_text(errors="replace")[-8000:], flush=True)
            if report.exists():
                print(report.read_text(), flush=True)
            raise
        finally:
            for process in reversed(processes):
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait(timeout=5)
            log.close()
            # This prefix belongs exclusively to the test; leave no wineserver
            # behind after its namespace and temporary files disappear.
            for prefix in prefixes:
                cleanup_prefix(prefix)
            for group in application_groups:
                try:
                    os.killpg(group, signal.SIGTERM)
                except ProcessLookupError:
                    pass
            subprocess.run([pactl, "unload-module", module], timeout=10)


if __name__ == "__main__":
    main()
