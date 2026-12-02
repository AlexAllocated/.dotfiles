"""Test measured object replacement with a separate, unchanged capture branch."""
import argparse
import array
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import time


def verify(build, configuration):
    with tempfile.TemporaryDirectory(prefix="spatial-aligned-") as directory:
        root = Path(directory)
        env = dict(os.environ, XDG_RUNTIME_DIR=directory, PIPEWIRE_CONFIG_DIR=str(configuration))
        children, files = [], []
        with (root / "log").open("w+") as log:
            def start(command, stdout=log, stdin=None):
                child = subprocess.Popen(command, env=env, stdout=stdout, stderr=log, stdin=stdin)
                children.append(child)
                return child

            def graph():
                return json.loads(subprocess.check_output(["pw-dump"], env=env))

            def node(objects, name):
                return next((o for o in objects if o.get("type") == "PipeWire:Interface:Node"
                             and o.get("info", {}).get("props", {}).get("node.name") == name), None)

            def ports(objects, name, direction):
                n = node(objects, name)
                return {o["info"]["props"]["audio.channel"]: str(o["id"]) for o in objects
                        if n and o.get("type") == "PipeWire:Interface:Port"
                        and o.get("info", {}).get("props", {}).get("node.id") == n["id"]
                        and o["info"]["props"].get("port.direction") == direction}

            def connect(source, destination, channels):
                for _ in range(100):
                    objects = graph()
                    outputs, inputs = ports(objects, source, "out"), ports(objects, destination, "in")
                    if len(outputs) == len(inputs) == channels:
                        break
                    time.sleep(.02)
                assert set(outputs) == set(inputs) and len(outputs) == channels, (outputs, inputs)
                for channel in outputs:
                    subprocess.run(["pw-link", outputs[channel], inputs[channel]], env=env, check=True)

            def cat(name, channels, record=False):
                return ["pw-cat", "--record" if record else "--playback", "--raw", "--format", "f32",
                        "--rate", "48000", "--channels", str(channels), "--channel-map",
                        "FL,FR,FC,LFE,RL,RR,SL,SR" if channels == 8 else "FL,FR",
                        "--properties", json.dumps({"node.name": name, "node.autoconnect": False,
                            "adapter.auto-port-config": {"mode": "dsp", "monitor": False,
                                                         "position": "preserve"}}), "-"]

            try:
                start(["pipewire"])
                for _ in range(100):
                    if (root / "pipewire-0").exists():
                        break
                    time.sleep(.03)
                host = start([str(build / "spatial-host"), str(root / "socket"), "--aligned"])
                for _ in range(100):
                    if (root / "socket").exists():
                        break
                    time.sleep(.03)
                producer = start([str(build / "send-scene"), str(root / "socket"), "left", "--reference"], subprocess.PIPE)
                reference = start(["tee", str(root / "reference.f32")], subprocess.PIPE, producer.stdout)
                producer.stdout.close()
                start(cat("conventional", 8), stdin=reference.stdout)
                reference.stdout.close()
                for name, channels in (("capture", 8), ("listening", 2)):
                    output = (root / f"{name}.f32").open("wb")
                    files.append(output)
                    start(cat(name, channels, True), output)
                for _ in range(100):
                    objects = graph()
                    spatial = [o for o in objects if o.get("type") == "PipeWire:Interface:Node"
                               and o.get("info", {}).get("props", {}).get("spatial.kind") == "aligned-objects"]
                    if spatial:
                        break
                    time.sleep(.03)
                assert len(spatial) == 1
                name = spatial[0]["info"]["props"]["node.name"]
                connect("conventional", "capture", 8)
                connect("conventional", name, 8)
                connect(name, "listening", 2)
                active = 0
                for _ in range(45):
                    time.sleep(.1)
                    current = node(graph(), name)
                    if current and current["info"]["props"].get("spatial.active") is True:
                        active += 1
                assert host.poll() is None and active >= 5, f"No sustained measured alignment: {active} observations"
                samples = array.array("f")
                samples.frombytes((root / "listening.f32").read_bytes())
                assert len(samples) > 48000 and all(math.isfinite(x) for x in samples)
                energy = [sum(x*x for x in samples[c::2]) for c in range(2)]
                assert energy[0] > 1.5 * energy[1] and energy[1] > .001, energy
                raw = array.array("f")
                raw.frombytes((root / "capture.f32").read_bytes())
                assert len(raw) > 48000 * 8 and all(math.isfinite(x) for x in raw)
                # Left-side objects pan only to SL in the conventional 7.1 renderer.
                energies = [sum(x*x for x in raw[c::8]) for c in range(8)]
                assert energies[6] > 1 and all(e < 1e-10 for c, e in enumerate(energies) if c != 6), energies
                captured = raw.tobytes()
                expected = (root / "reference.f32").read_bytes()
                first = next(i for i in range(len(raw)//8) if abs(raw[i*8+6]) > 1e-8) * 32
                position = expected.find(captured[first:first+32*16])
                assert position >= 0 and position % 32 == 0, "Capture differs from conventional PCM"
                length = min(len(expected)-position, len(captured)-first)
                assert length > 48000*32 and captured[first:first+length] == expected[position:position+length]
                print(f"PASS: actual PipeWire alignment ({active} observations), headphone direction, {length//32} bit-identical capture frames", flush=True)
            except BaseException:
                log.flush()
                print((root / "log").read_text(errors="replace")[-12000:])
                raise
            finally:
                for child in reversed(children):
                    if child.poll() is None:
                        child.terminate()
                        try:
                            child.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            child.kill()
                            child.wait()
                for file in files:
                    file.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=Path)
    parser.add_argument("pipewire_configuration", type=Path)
    args = parser.parse_args()
    verify(args.build.resolve(), args.pipewire_configuration.resolve())
