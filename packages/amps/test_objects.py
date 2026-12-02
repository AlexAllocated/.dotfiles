"""Object replacement alongside ordinary applications on the same raw bus."""

import array
import json
import math
import os
import signal
from pathlib import Path
import subprocess
import time


def verify(root, env, children, log, edit):
    build = Path(env["AMPS_TEST_SPATIAL_BUILD"])
    streams, files = [], []

    def start(command, output=log, stdin=None):
        child = subprocess.Popen(
            command, env=env, stdout=output, stderr=log, stdin=stdin
        )
        children.append(child)
        streams.append(child)
        return child

    def graph():
        return json.loads(subprocess.check_output(["pw-dump"], env=env))

    def ports(objects, name, direction):
        parent = next(
            (
                o["id"]
                for o in objects
                if o.get("type") == "PipeWire:Interface:Node"
                and o.get("info", {}).get("props", {}).get("node.name") == name
            ),
            None,
        )
        return {
            o["info"]["props"]["audio.channel"]: o["id"]
            for o in objects
            if parent
            and o.get("type") == "PipeWire:Interface:Port"
            and o.get("info", {}).get("props", {}).get("node.id") == parent
            and o["info"]["props"].get("port.direction") == direction
        }

    def wire(source, target):
        for _ in range(100):
            objects = graph()
            outputs, inputs = (
                ports(objects, source, "out"),
                ports(objects, target, "in"),
            )
            if outputs and inputs:
                break
            time.sleep(0.03)
        assert outputs and inputs, (source, target)
        for channel, output in outputs.items():
            subprocess.run(
                ["pw-link", str(output), str(inputs[channel])], env=env, check=True
            )

    def cat(name, channels, record=False, extra=None, filename="-"):
        props = {
            "node.name": name,
            "node.autoconnect": False,
            "adapter.auto-port-config": {
                "mode": "dsp",
                "monitor": False,
                "position": "preserve",
            },
        }
        props.update(extra or {})
        return [
            "pw-cat",
            "--record" if record else "--playback",
            "--raw",
            "--format",
            "f32",
            "--rate",
            "48000",
            "--channels",
            str(channels),
            "--channel-map",
            "FL,FR,FC,LFE,RL,RR,SL,SR" if channels == 8 else "FL,FR",
            "--properties",
            json.dumps(props),
            filename,
        ]

    def state():
        return json.loads((root / "control-v1/status.json").read_text())[
            "listeningState"
        ]["game"]

    try:
        edit({"kind": "listening", "bus": "game", "mode": "automatic"})
        host = start(
            [str(build / "spatial-host"), str(root / "objects.socket"), "--aligned"]
        )
        for _ in range(100):
            if (root / "objects.socket").exists():
                break
            time.sleep(0.03)
        producer = start(
            [
                str(build / "send-scene"),
                str(root / "objects.socket"),
                "left",
                "--reference",
            ],
            subprocess.PIPE,
        )
        reference = start(
            ["tee", str(root / "object-reference.f32")],
            subprocess.PIPE,
            producer.stdout,
        )
        producer.stdout.close()
        for _ in range(100):
            nodes = [
                o
                for o in graph()
                if o.get("type") == "PipeWire:Interface:Node"
                and o.get("info", {}).get("props", {}).get("spatial.kind")
                == "aligned-objects"
            ]
            if nodes:
                break
            time.sleep(0.03)
        assert len(nodes) == 1
        identity = nodes[0]["info"]["props"]["spatial.stream"]
        filter_name = nodes[0]["info"]["props"]["node.name"]
        start(
            cat(
                "objects.source",
                8,
                extra={
                    "wine.spatial.stream": identity,
                    "application.process.binary": "object-fixture",
                },
            ),
            stdin=reference.stdout,
        )
        reference.stdout.close()
        ordinary = array.array(
            "f",
            (
                value
                for frame in range(48000 * 20)
                for value in (
                    0.025 * math.sin(frame * 0.033),
                    0.018 * math.sin(frame * 0.047),
                )
            ),
        )
        tone = root / "ordinary.f32"
        tone.write_bytes(ordinary.tobytes())
        start(
            cat(
                "ordinary.source",
                2,
                extra={"application.process.binary": "ordinary-fixture"},
                filename=str(tone),
            )
        )
        for name, channels in (("objects.capture", 8), ("objects.listening", 2)):
            output = (root / f"{name}.f32").open("wb")
            files.append(output)
            start(cat(name, channels, True), output)
        wire("objects.source", "amps.game.sink")
        wire("ordinary.source", "amps.game.sink")
        wire("amps.game", "objects.capture")
        wire("fixture.input", "objects.listening")
        for _ in range(100):
            if state()["active"] == "objects":
                break
            time.sleep(0.1)
        assert state()["active"] == "objects", state()
        objects = graph()
        links = {
            (o["info"]["output-port-id"], o["info"]["input-port-id"])
            for o in objects
            if o.get("type") == "PipeWire:Interface:Link"
        }
        raw_in = ports(objects, "amps.game.sink", "in")
        listen_in = ports(objects, "amps.listen.game.input", "in")
        for source in ("objects.source", "ordinary.source"):
            for channel, output in ports(objects, source, "out").items():
                assert (output, raw_in[channel]) in links, "Capture link changed"
                assert ((output, listen_in[channel]) in links) == (
                    source == "ordinary.source"
                )
        assert all(
            (output, listen_in[channel]) not in links
            for channel, output in ports(objects, "amps.game", "out").items()
        ), "Duplicated conventional/object audio"
        destination = ports(objects, "fixture.output", "in")
        assert all(
            (output, destination[channel]) in links
            for channel, output in ports(objects, filter_name, "out").items()
        )
        application = next(
            b["application"] for b in state()["branches"] if b["filter"] == filter_name
        )
        assert application
        for settings, tracking in (
            (
                {"tracking": True, "head_relative": False, "already_binaural": False},
                None,
            ),
            (
                {"tracking": True, "head_relative": True, "already_binaural": False},
                "off",
            ),
            (
                {"tracking": False, "head_relative": False, "already_binaural": True},
                "off",
            ),
            (
                {"tracking": False, "head_relative": False, "already_binaural": False},
                "off",
            ),
        ):
            edit(
                {
                    "kind": "application_listening",
                    "application": application,
                    "settings": settings,
                }
            )
            for _ in range(30):
                time.sleep(0.1)
                branch = next(
                    b for b in state()["branches"] if b["filter"] == filter_name
                )
                if (
                    branch["tracking"] in ("active", "lost", "unavailable")
                    if tracking is None
                    else branch["tracking"] == tracking
                ):
                    break
            assert (
                branch["tracking"] in ("active", "lost", "unavailable")
                if tracking is None
                else branch["tracking"] == tracking
            ), branch
            if settings["already_binaural"]:
                assert not branch["active"], branch
        edit(
            {
                "kind": "application_listening",
                "application": "ordinary-fixture",
                "settings": {
                    "already_binaural": True,
                    "tracking": False,
                    "head_relative": False,
                },
            }
        )
        for mode in ("channels", "objects", "bypass", "automatic"):
            edit({"kind": "listening", "bus": "game", "mode": mode})
            time.sleep(0.4)
            if mode == "channels":
                objects = graph()
                links = {
                    (o["info"]["output-port-id"], o["info"]["input-port-id"])
                    for o in objects
                    if o.get("type") == "PipeWire:Interface:Link"
                }
                dry = ports(objects, "amps.listen.game.dry.input", "in")
                wet = ports(objects, "amps.listen.game.input", "in")
                assert dry and wet
                for channel, output in ports(objects, "ordinary.source", "out").items():
                    assert (output, dry[channel]) in links and (
                        output,
                        wet[channel],
                    ) not in links
                for channel, output in ports(objects, "objects.source", "out").items():
                    assert (output, wet[channel]) in links
                branch = next(
                    b
                    for b in state()["branches"]
                    if b["application"] == "ordinary-fixture"
                )
                assert branch["bypass"] and branch["filter"] == "amps.listen.game.dry"
            offset = (root / "objects.capture.f32").stat().st_size
            time.sleep(0.5)
            captured = array.array("f")
            captured.frombytes((root / "objects.capture.f32").read_bytes()[offset:])
            expected = array.array("f")
            expected.frombytes((root / "object-reference.f32").read_bytes())
            actual_channel = array.array("f", captured[6::8]).tobytes()
            expected_channel = array.array("f", expected[6::8]).tobytes()
            index = expected_channel.find(actual_channel[:128])
            assert len(actual_channel) > 48000 and index >= 0
            comparison = expected_channel[index : index + len(actual_channel)]
            if comparison != actual_channel:
                mismatch = next(
                    (
                        i // 4
                        for i, (a, b) in enumerate(zip(comparison, actual_channel))
                        if a != b
                    ),
                    len(comparison) // 4,
                )
                follow = expected_channel.find(
                    actual_channel[(mismatch + 64) * 4 : (mismatch + 96) * 4]
                )
                raise AssertionError(
                    (
                        mode,
                        "capture mismatch",
                        "frame",
                        mismatch,
                        "lengths",
                        len(comparison) // 4,
                        len(actual_channel) // 4,
                        "next match",
                        follow // 4,
                        "expected",
                        index // 4 + mismatch + 64,
                        "values",
                        list(captured[6 + mismatch * 8 : 6 + (mismatch + 4) * 8 : 8]),
                    )
                )
            assert sum(x * x for x in captured[0::8]) > 0.01, (
                "Ordinary application was muted"
            )
            if mode == "channels":
                objects = graph()
                wet_node = next(
                    o
                    for o in objects
                    if o.get("info", {}).get("props", {}).get("node.name")
                    == "amps.listen.game.input"
                )
                client = next(
                    o
                    for o in objects
                    if o["id"] == wet_node["info"]["props"]["client.id"]
                )
                pid = int(client["info"]["props"]["application.process.id"])
                assert (
                    str(root / "pipewire-game.conf").encode()
                    in Path(f"/proc/{pid}/cmdline").read_bytes()
                )
                os.kill(pid, signal.SIGKILL)
                for _ in range(30):
                    if not state()["available"]:
                        break
                    time.sleep(0.05)
                assert not state()["available"] and state()["active"] == "bypass", (
                    state()
                )
                objects = graph()
                destination = ports(objects, "fixture.output", "in")
                links = {
                    (o["info"]["output-port-id"], o["info"]["input-port-id"])
                    for o in objects
                    if o.get("type") == "PipeWire:Interface:Link"
                }
                assert all(
                    (output, destination[channel]) not in links
                    for channel, output in ports(
                        objects, "amps.listen.game.dry", "out"
                    ).items()
                ), "Bypass doubled during whole-bus fallback"
                for _ in range(60):
                    if state()["available"]:
                        break
                    time.sleep(0.05)
                assert state()["available"], state()

        host.kill()
        host.wait(timeout=5)
        time.sleep(0.6)
        assert state()["active"] == "bypass", state()
        print(
            "PASS: per-stream AMPS replacement, ordinary application preserved, bit-identical capture across modes, renderer-crash fallback",
            flush=True,
        )
    finally:
        for child in reversed(streams):
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
        for file in files:
            file.close()
