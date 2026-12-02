"""Round-trip two scene streams through the diagnostic capture/replay tools."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import zlib


def contents(path):
    data = path.read_bytes()
    assert data[:16] == b"AMPSCN1\0" + struct.pack("<II", 1, 48000)
    offset = 16
    streams = {}
    while offset < len(data):
        size, crc = struct.unpack_from("<II", data, offset)
        body = data[offset + 8 : offset + 8 + size]
        assert len(body) == size and zlib.crc32(body) == crc
        stamp, stream, generation, frame, frames, count = struct.unpack_from(
            "<QQQQII", body
        )
        # Compare exact object data and frame positions. Arrival time and the
        # newly negotiated connection generation intentionally change on replay.
        streams.setdefault(stream, []).append((frame, frames, count, body[40:]))
        offset += size + 8
    return streams


def verify(build):
    with tempfile.TemporaryDirectory(prefix="scene-file-test-") as temp:
        root = Path(temp)
        children = []
        with (root / "log").open("w+") as log:

            def start(args):
                child = subprocess.Popen(args, stdout=log, stderr=log)
                children.append(child)
                return child

            def recorder(name, seconds):
                socket = root / (name + ".sock")
                child = start(
                    [
                        str(build / "spatial-scene"),
                        "capture",
                        str(socket),
                        str(root / (name + ".scene")),
                        str(seconds),
                    ]
                )
                for _ in range(100):
                    if socket.exists():
                        return child, socket
                    time.sleep(0.01)
                raise AssertionError("Recorder did not start")

            try:
                first, socket = recorder("first", 9)
                producers = [
                    start([str(build / "send-scene"), str(socket), side])
                    for side in ("left", "right")
                ]
                for producer in producers:
                    assert producer.wait(timeout=10) == 0
                assert first.wait(timeout=3) == 0
                second, socket = recorder("second", 7)
                replay = start(
                    [
                        str(build / "spatial-scene"),
                        "replay",
                        str(socket),
                        str(root / "first.scene"),
                    ]
                )
                assert replay.wait(timeout=8) == 0
                assert second.wait(timeout=3) == 0
                original, replayed = (
                    contents(root / "first.scene"),
                    contents(root / "second.scene"),
                )
                assert len(original) == 2 and all(
                    len(packets) == 500 for packets in original.values()
                )
                assert original == replayed
                summaries = [
                    json.loads(
                        subprocess.check_output(
                            [
                                str(build / "spatial-scene"),
                                "inspect",
                                str(root / (name + ".scene")),
                            ],
                            text=True,
                        )
                    )
                    for name in ("first", "second")
                ]
                by_identity = [
                    {s["identity"]: s for s in report["streams"]}
                    for report in summaries
                ]
                assert by_identity[0] == by_identity[1]
                assert all(
                    s["dynamic_peak"] == 1
                    and s["moving_dynamic_updates"] == 0
                    and s["nonzero_dynamic_samples"] > 0
                    and s["frame_gaps"] == 0
                    for s in by_identity[0].values()
                )
                print(
                    "PASS: two streams, 1000 complete scene updates, exact PCM and metadata preserved through capture/replay",
                    flush=True,
                )
            except BaseException:
                log.flush()
                print((root / "log").read_text(), flush=True)
                raise
            finally:
                for child in children:
                    if child.poll() is None:
                        child.kill()
                        child.wait(timeout=5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    verify(parser.parse_args().build.resolve())
