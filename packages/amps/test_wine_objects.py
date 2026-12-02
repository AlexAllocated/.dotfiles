"""Real IMMDevice activation through Wine, Pulse, the scene bridge and AMPS."""

import array
import json
from pathlib import Path
import subprocess
import time


def verify(root, env, children, log, edit):
    wine = Path(env["AMPS_TEST_WINE"]).resolve()
    client = Path(env["AMPS_TEST_WINE_CLIENT"]).resolve()
    build = Path(env["AMPS_TEST_SPATIAL_BUILD"])
    environment = dict(
        env,
        PULSE_SERVER=f"unix:{root}/pulse/native",
        XDG_CONFIG_HOME=str(root / "wine-config"),
        XDG_STATE_HOME=str(root / "wine-state"),
        XDG_CACHE_HOME=str(root / "wine-cache"),
        WINEPREFIX=str(root / "wine-prefix"),
        WINEDEBUG="-all",
        DISPLAY="",
        WAYLAND_DISPLAY="",
        WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=d",
        WINE_SPATIAL_SOCKET=str(root / "wine-scenes.socket"),
    )
    streams, handles = [], []

    def start(command, output=log):
        process = subprocess.Popen(command, env=environment, stdout=output, stderr=log)
        children.append(process)
        streams.append(process)
        return process

    def wait(test, seconds=10):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            value = test()
            if value:
                return value
            time.sleep(0.05)
        raise AssertionError("Timed out waiting for the Wine listening path")

    def graph():
        return json.loads(subprocess.check_output(["pw-dump"], env=environment))

    def nodes(key, value=None):
        return [
            o
            for o in graph()
            if o.get("type") == "PipeWire:Interface:Node"
            and (
                o.get("info", {}).get("props", {}).get(key) == value
                if value is not None
                else o.get("info", {}).get("props", {}).get(key)
            )
        ]

    def ports(objects, name, direction):
        parent = next(
            (
                o["id"]
                for o in objects
                if o.get("info", {}).get("props", {}).get("node.name") == name
            ),
            None,
        )
        return {
            o["info"]["props"]["audio.channel"]: o["id"]
            for o in objects
            if parent is not None
            and o.get("type") == "PipeWire:Interface:Port"
            and o.get("info", {}).get("props", {}).get("node.id") == parent
            and o["info"]["props"].get("port.direction") == direction
        }

    def wire(source, target):
        outputs = wait(lambda: ports(graph(), source, "out"))
        inputs = wait(lambda: ports(graph(), target, "in"))
        assert outputs.keys() == inputs.keys(), (outputs, inputs)
        for channel, output in outputs.items():
            subprocess.run(
                ["pw-link", str(output), str(inputs[channel])],
                env=environment,
                check=True,
            )

    def state():
        return json.loads((root / "control-v1/status.json").read_text())[
            "listeningState"
        ]["game"]

    try:
        start(["pipewire-pulse"])
        wait(lambda: (root / "pulse/native").exists())
        # Pulse stream negotiation needs a policy manager. This profile does
        # not load hardware monitors, and its persistent state is private.
        start(["wireplumber", "--profile", "policy"])
        wait(
            lambda: any(
                o.get("props", {}).get("metadata.name") == "default" for o in graph()
            )
        )
        # This private endpoint gives the fixture a conventional 7.1 device.
        # The separate Proton test covers activation against a stereo device.
        subprocess.run(
            [
                "pactl",
                "load-module",
                "module-null-sink",
                "sink_name=wine_fixture",
                "rate=48000",
                "channels=8",
                "channel_map=front-left,front-right,front-center,lfe,rear-left,rear-right,side-left,side-right",
            ],
            env=environment,
            stdout=log,
            stderr=log,
            check=True,
        )
        wait(lambda: nodes("node.name", "wine_fixture"))
        subprocess.run(
            ["pactl", "set-default-sink", "wine_fixture"], env=environment, check=True
        )
        environment["PULSE_SINK"] = "wine_fixture"
        subprocess.run(
            [str(wine), "wineboot", "-u"],
            env=environment,
            stdout=log,
            stderr=log,
            timeout=90,
            check=True,
        )
        edit({"kind": "listening", "bus": "game", "mode": "automatic"})
        receiver = start(
            [
                str(build / "spatial-host"),
                environment["WINE_SPATIAL_SOCKET"],
                "--aligned",
            ]
        )
        wait(lambda: Path(environment["WINE_SPATIAL_SOCKET"]).exists())
        application = start([str(wine), str(client)])
        source = wait(lambda: nodes("wine.spatial.stream"), 60)[0]
        source_name = source["info"]["props"]["node.name"]
        identity = source["info"]["props"]["wine.spatial.stream"]
        matching = wait(lambda: nodes("spatial.stream", identity))
        assert len(matching) == 1
        for name in ("wine.direct", "wine.capture"):
            handle = (root / f"{name}.f32").open("wb")
            handles.append(handle)
            start(
                [
                    "pw-cat",
                    "--record",
                    "--raw",
                    "--format",
                    "f32",
                    "--rate",
                    "48000",
                    "--channels",
                    "8",
                    "--channel-map",
                    "FL,FR,FC,LFE,RL,RR,SL,SR",
                    "--properties",
                    json.dumps(
                        {
                            "node.name": name,
                            "node.autoconnect": False,
                            "adapter.auto-port-config": {
                                "mode": "dsp",
                                "monitor": False,
                                "position": "preserve",
                            },
                        }
                    ),
                    "-",
                ],
                handle,
            )
        wire(source_name, "amps.game.sink")
        wire(source_name, "wine.direct")
        wire("amps.game", "wine.capture")
        try:
            wait(lambda: state()["active"] == "objects")
            assert any(
                42.6 < (branch.get("bufferingMs") or 0) < 42.7
                for branch in state()["branches"]
            )
        except AssertionError:
            print("Wine listening state:", state(), flush=True)
            print("Receiver:", nodes("spatial.stream", identity), flush=True)
            raise
        for mode in ("channels", "bypass", "objects", "automatic"):
            edit({"kind": "listening", "bus": "game", "mode": mode})
            time.sleep(0.3)
            offset = (root / "wine.capture.f32").stat().st_size
            time.sleep(0.6)
            capture = array.array("f")
            capture.frombytes((root / "wine.capture.f32").read_bytes()[offset:])
            direct = array.array("f")
            direct.frombytes((root / "wine.direct.f32").read_bytes())
            actual = array.array("f", capture[3::8]).tobytes()
            reference = array.array("f", direct[3::8]).tobytes()
            assert len(actual) > 48000, (mode, len(actual))
            index = reference.find(actual[:128])
            assert index >= 0 and reference[index : index + len(actual)] == actual, (
                mode,
                "raw capture changed",
            )
            # The nonperiodic LFE identifies the frame offset; compare all eight
            # channels, including the independently moving object's signal.
            frame = index // 4
            assert (
                direct[frame * 8 : frame * 8 + len(capture)].tobytes()
                == capture.tobytes()
            ), (mode, "channel capture changed")
            assert application.poll() is None, "Windows client stopped unexpectedly"
        receiver.kill()
        receiver.wait(timeout=5)
        wait(lambda: state()["active"] == "bypass")
        before = (root / "wine.capture.f32").stat().st_size
        time.sleep(0.6)
        pcm = array.array("f")
        pcm.frombytes((root / "wine.capture.f32").read_bytes()[before:])
        assert len(pcm) > 48000 and sum(x * x for x in pcm) > 0.01
        print(
            "PASS: real Wine scene positively aligned in AMPS; raw capture bit-identical across listening modes; capture survives receiver crash",
            flush=True,
        )
    finally:
        # Only this fixture's prefix and private Pulse/PipeWire are affected.
        subprocess.run(
            [str(wine.with_name("wineserver")), "-k"], env=environment, timeout=10
        )
        for process in reversed(streams):
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        for handle in handles:
            handle.close()
