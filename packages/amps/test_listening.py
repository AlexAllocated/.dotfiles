"""Real PCM invariance checks, called inside the private PipeWire test server."""
import array
import json
import math
import os
from pathlib import Path
import signal
import subprocess
import time


def verify(root, env, children, log, edit):
    def objects():
        return json.loads(subprocess.check_output(["pw-dump"], env=env))

    def ports(name, direction):
        graph = objects()
        parent = next((o["id"] for o in graph if o.get("info", {}).get("props", {}).get("node.name") == name), None)
        return {o["info"]["props"].get("audio.channel"): str(o["id"]) for o in graph
                if o.get("type") == "PipeWire:Interface:Port"
                and o.get("info", {}).get("props", {}).get("node.id") == parent
                and o["info"]["props"].get("port.direction") == direction}

    assert set(ports("amps.game", "out")) == {"FL", "FR", "FC", "LFE", "RL", "RR", "SL", "SR"}
    assert len(ports("amps.music", "out")) == 2
    assert ports("amps.listen.music", "out"), "Listening filters must be enabled for this test"
    source = array.array("f", (sample for i in range(48000 * 20) for sample in (
        .07 * math.sin(i * 2 * math.pi * 443.17 / 48000),
        .05 * math.sin(i * 2 * math.pi * 719.83 / 48000)))).tobytes()
    tone = root / "listening-tone.f32"
    tone.write_bytes(source)
    streams, files = [], []
    try:
        for name, mode, path in [("listening.raw", "--record", "-"),
                                 ("listening.wet", "--record", "-"),
                                 ("listening.source", "--playback", str(tone))]:
            output = (root / f"{name}.f32").open("wb") if mode == "--record" else log
            if mode == "--record":
                files.append(output)
            child = subprocess.Popen(["pw-cat", mode, "--raw", "--format", "f32", "--rate", "48000",
                "--channels", "2", "--properties", json.dumps({"node.name": name, "node.autoconnect": False,
                "adapter.auto-port-config": {"mode": "dsp", "monitor": False, "position": "preserve"}}), path],
                env=env, stdout=output, stderr=log)
            children.append(child)
            streams.append(child)
        for _ in range(100):
            if all(ports(name, direction) for name, direction in [
                ("listening.raw", "in"), ("listening.wet", "in"), ("listening.source", "out")]):
                break
            time.sleep(.05)
        for sender, receiver in [("listening.source", "amps.music.sink"),
                                 ("amps.music", "listening.raw"), ("amps.listen.music", "listening.wet")]:
            output, incoming = ports(sender, "out"), ports(receiver, "in")
            assert set(output) == set(incoming) == {"FL", "FR"}, (output, incoming)
            for channel in output:
                subprocess.run(["pw-link", output[channel], incoming[channel]], env=env, check=True)
        for mode in ("bypass", "channels", "automatic", "channels", "bypass"):
            edit({"kind": "listening", "bus": "music", "mode": mode})
            time.sleep(.5)
            paths = [root / "listening.raw.f32", root / "listening.wet.f32"]
            start = [p.stat().st_size for p in paths]
            time.sleep(.5)
            segments = [p.read_bytes()[offset:] for p, offset in zip(paths, start)]
            raw, wet = segments
            assert len(raw) >= 48000, (mode, len(raw))
            index = source.find(raw[:256])
            assert index >= 0 and index % 8 == 0, (mode, "raw signal changed")
            assert source[index:index + len(raw)] == raw, (mode, "capture differs from source PCM")
            assert len(wet) >= 48000
            index = source.find(wet[:256])
            if mode == "channels":
                assert index < 0, "Headphone rendering did not change the listening signal"
                pcm = array.array("f")
                pcm.frombytes(wet)
                assert all(math.isfinite(x) for x in pcm) and max(map(abs, pcm)) > .001
            else:
                assert index >= 0 and source[index:index + len(wet)] == wet, "Bypass changed listening PCM"
            print(f"Verified {mode}: {len(raw) // 8} raw stereo frames bit-identical to source", flush=True)
        # Only kill the filter owned by this private test configuration.
        graph = objects()
        old = next(o for o in graph if o.get("info", {}).get("props", {}).get("node.name") == "amps.listen.music.input")
        client_id = old["info"]["props"]["client.id"]
        client = next(o for o in graph if o["id"] == client_id)
        pid = int(client["info"]["props"]["application.process.id"])
        assert str(root / "pipewire-music.conf").encode() in Path(f"/proc/{pid}/cmdline").read_bytes()
        raw_path = root / "listening.raw.f32"
        offset = raw_path.stat().st_size
        os.kill(pid, signal.SIGKILL)
        state_path = root / "control-v1/status.json"
        for _ in range(30):
            state = json.loads(state_path.read_text())
            if not state["listeningState"]["music"]["available"]:
                break
            time.sleep(.05)
        assert not state["listeningState"]["music"]["available"], state
        time.sleep(.5)
        raw = raw_path.read_bytes()[offset:]
        index = source.find(raw[:256])
        assert len(raw) > 48000 and index >= 0 and source[index:index+len(raw)] == raw
        for _ in range(100):
            current = next((o for o in objects() if o.get("info", {}).get("props", {}).get("node.name") == "amps.listen.music.input"), None)
            state = json.loads(state_path.read_text())
            if current and current["info"]["props"].get("object.serial") != old["info"]["props"].get("object.serial") and state["listeningState"]["music"]["available"]:
                break
            time.sleep(.05)
        else:
            raise AssertionError("Listening filter did not recover")
        print("Verified renderer crash/restart: engine stayed online and raw capture remained bit-identical", flush=True)
    finally:
        for child in reversed(streams):
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
        for output in files:
            output.close()
