"""Exercise installed Wine's Unix bridge; uses a fresh prefix and silent sink."""
import argparse
import array
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import time


def verify(wine, client, host, configuration):
    with tempfile.TemporaryDirectory(prefix="spatial-wine-test-") as temporary:
        root = Path(temporary)
        sink = f"spatial_contract_{os.getpid()}"
        module = subprocess.check_output(["pactl", "load-module", "module-null-sink",
            f"sink_name={sink}", "rate=48000", "channels=8",
            "channel_map=front-left,front-right,front-center,lfe,rear-left,rear-right,side-left,side-right"], text=True).strip()
        env = dict(os.environ, WINEPREFIX=str(root / "prefix"), WINEDEBUG="-all",
            WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree,mshtml=d", PULSE_SINK=sink,
            WINE_SPATIAL_SOCKET=str(root / "socket"))
        pw_env = dict(os.environ, XDG_RUNTIME_DIR=temporary, PIPEWIRE_CONFIG_DIR=str(configuration))
        children, handles = [], []
        with (root / "log").open("w+") as log:
            def start(command, environment, output=log):
                process = subprocess.Popen(command, env=environment, stdout=output, stderr=log)
                children.append(process)
                return process

            def graph():
                return json.loads(subprocess.check_output(["pw-dump"], env=pw_env))

            try:
                start(["pipewire"], pw_env)
                for _ in range(100):
                    if (root / "pipewire-0").exists():
                        break
                    time.sleep(.05)
                receiver = start([str(host), str(root / "socket")], pw_env)
                for _ in range(100):
                    if (root / "socket").exists():
                        break
                    time.sleep(.05)
                subprocess.run([str(wine), "wineboot", "-u"], env=env, stdout=log, stderr=log, timeout=90, check=True)
                raw = (root / "raw.f32").open("wb")
                handles.append(raw)
                start(["parec", f"--device={sink}.monitor", "--format=float32le", "--rate=48000", "--channels=8"], os.environ.copy(), raw)
                application = start([str(wine), str(client)], env)
                for _ in range(100):
                    objects = graph()
                    nodes = [o for o in objects if o.get("type") == "PipeWire:Interface:Node" and
                        o.get("info", {}).get("props", {}).get("spatial.kind") == "objects"]
                    inputs = json.loads(subprocess.check_output(["pactl", "--format=json", "list", "sink-inputs"], text=True))
                    tagged = [i for i in inputs if i.get("properties", {}).get("wine.spatial.stream")]
                    if nodes and tagged:
                        break
                    if application.poll() is not None:
                        raise AssertionError("Wine client exited before exporting a scene")
                    time.sleep(.03)
                assert len(nodes) == 1, nodes
                identity = nodes[0]["info"]["props"]["spatial.stream"]
                assert any(i["properties"]["wine.spatial.stream"] == identity for i in tagged), (identity, tagged)
                time.sleep(1)
                nodes = [o for o in graph() if o.get("type") == "PipeWire:Interface:Node" and
                    o.get("info", {}).get("props", {}).get("spatial.stream") == identity]
                assert len(nodes) == 1 and nodes[0]["info"]["props"].get("spatial.active") is True, nodes
                receiver.kill()
                receiver.wait(timeout=5)
                offset = (root / "raw.f32").stat().st_size
                assert application.wait(timeout=30) == 0
                time.sleep(.2)
                pcm = array.array("f")
                pcm.frombytes((root / "raw.f32").read_bytes()[offset:])
                assert len(pcm) > 48000 * 8 and all(math.isfinite(x) for x in pcm)
                assert sum(x*x for x in pcm) > .001, "Conventional audio stopped when receiver died"
                print(f"PASS {client.name}: matched Wine/host stream identity, received objects, conventional output survives renderer crash", flush=True)
                log.flush()
                result = [line for line in (root / "log").read_text(errors="replace").splitlines() if line.startswith(("PASS", "capacity="))]
                print("\n".join(result), flush=True)
            except BaseException:
                log.flush()
                print((root / "log").read_text(errors="replace")[-10000:])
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
                subprocess.run([str(wine.with_name("wineserver")), "-k"], env=env, timeout=10)
                subprocess.run(["pactl", "unload-module", module], timeout=10)
                for handle in handles:
                    handle.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for argument in ("wine", "client", "host", "pipewire_configuration"):
        parser.add_argument(argument, type=Path)
    args = parser.parse_args()
    verify(args.wine.resolve(), args.client.resolve(), args.host.resolve(), args.pipewire_configuration.resolve())
