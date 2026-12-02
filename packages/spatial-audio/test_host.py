"""Exercise two isolated native object streams through a private PipeWire server."""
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
    with tempfile.TemporaryDirectory(prefix="spatial-host-test-") as temporary:
        root = Path(temporary)
        env = dict(os.environ, XDG_RUNTIME_DIR=temporary, PIPEWIRE_CONFIG_DIR=str(configuration))
        children, recordings = [], []
        with (root / "log").open("w+") as log:
            def start(command, output=log):
                process = subprocess.Popen(command, env=env, stdout=output, stderr=log)
                children.append(process)
                return process

            def graph():
                return json.loads(subprocess.check_output(["pw-dump"], env=env))

            def ports(objects, name, direction):
                node = next((o["id"] for o in objects if o.get("type") == "PipeWire:Interface:Node" and o.get("info", {}).get("props", {}).get("node.name") == name), None)
                return {o["info"]["props"].get("audio.channel"): str(o["id"]) for o in objects
                    if o.get("type") == "PipeWire:Interface:Port"
                    and o.get("info", {}).get("props", {}).get("node.id") == node
                    and o["info"]["props"].get("port.direction") == direction}

            try:
                start(["pipewire"])
                for _ in range(100):
                    if (root / "pipewire-0").exists():
                        break
                    time.sleep(.05)
                host = start([str(build / "spatial-host"), str(root / "socket")])
                for _ in range(100):
                    if (root / "socket").exists():
                        break
                    time.sleep(.05)
                producers = []
                for side in ("left", "right"):
                    existing = {o["id"] for o in graph()}
                    producers.append(start([str(build / "send-scene"), str(root / "socket"), side]))
                    for _ in range(100):
                        objects = graph()
                        new = [o for o in objects if o.get("type") == "PipeWire:Interface:Node" and o["id"] not in existing and
                            o.get("info", {}).get("props", {}).get("spatial.kind") == "objects"]
                        if new:
                            break
                        time.sleep(.02)
                    assert len(new) == 1, new
                    props = new[0]["info"]["props"]
                    source = props["node.name"]
                    assert source == "spatial." + props["spatial.stream"]
                    recording = (root / f"{side}.f32").open("wb")
                    recordings.append(recording)
                    start(["pw-cat", "--record", "--raw", "--format", "f32", "--rate", "48000", "--channels", "2",
                        "--properties", json.dumps({"node.name": side, "node.autoconnect": False,
                        "adapter.auto-port-config": {"mode": "dsp", "monitor": False, "position": "preserve"}}), "-"], recording)
                    for _ in range(100):
                        objects = graph()
                        output, incoming = ports(objects, source, "out"), ports(objects, side, "in")
                        if len(output) == len(incoming) == 2:
                            break
                        time.sleep(.02)
                    assert set(output) == set(incoming) == {"FL", "FR"}, (output, incoming, [o for o in objects if o.get("type") == "PipeWire:Interface:Port"])
                    for channel in output:
                        subprocess.run(["pw-link", output[channel], incoming[channel]], env=env, check=True)
                time.sleep(4)
                assert host.poll() is None
                nodes = [o for o in graph() if o.get("type") == "PipeWire:Interface:Node" and o.get("info", {}).get("props", {}).get("spatial.kind") == "objects"]
                assert len(nodes) == 2
                for side in ("left", "right"):
                    samples = array.array("f")
                    samples.frombytes((root / f"{side}.f32").read_bytes())
                    assert len(samples) > 48000 and all(math.isfinite(x) for x in samples)
                    energy = [sum(x*x for x in samples[channel::2]) for channel in (0, 1)]
                    near, far = energy if side == "left" else energy[::-1]
                    assert near > .01 and near > 1.5 * far, (side, energy)
                    print(f"Verified {side} object stream: independent identity, finite PCM, near/far energy {near/far:.2f}", flush=True)
                for producer in producers:
                    producer.terminate()
                    producer.wait(timeout=5)
                time.sleep(.2)
                assert not [o for o in graph() if o.get("type") == "PipeWire:Interface:Node" and o.get("info", {}).get("props", {}).get("spatial.kind") == "objects"]
                print("PASS: native multi-stream rendering and disconnect cleanup", flush=True)
            except BaseException:
                log.flush()
                print((root / "log").read_text()[-10000:])
                raise
            finally:
                for process in reversed(children):
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait()
                for recording in recordings:
                    recording.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=Path)
    parser.add_argument("pipewire_configuration", type=Path)
    args = parser.parse_args()
    verify(args.build.resolve(), args.pipewire_configuration.resolve())
