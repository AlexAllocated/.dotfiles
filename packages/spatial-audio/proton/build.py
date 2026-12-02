#!/usr/bin/env python3
"""Build a complete, pinned compatibility tool without changing Steam installs."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess


HERE = Path(__file__).resolve().parent
COMPONENT = HERE.parent


def run(*args, cwd=None, capture=False):
    return subprocess.run(
        args,
        cwd=cwd,
        check=True,
        text=True,
        stdout=subprocess.PIPE if capture else None,
    ).stdout


def prepare(source, base, sofa_library, sofa):
    if not source.exists():
        run("git", "clone", "--no-checkout", base["repository"], str(source))
        run("git", "checkout", "--detach", base["revision"], cwd=source)
    if (
        run("git", "rev-parse", "HEAD", cwd=source, capture=True).strip()
        != base["revision"]
    ):
        raise RuntimeError(
            "Source checkout differs from the pin; use a separate build directory"
        )
    if run(
        "git",
        "diff",
        "HEAD",
        "--name-only",
        "--ignore-submodules=all",
        cwd=source,
        capture=True,
    ).strip():
        raise RuntimeError(
            "Proton has local source changes; preserving them and stopping"
        )
    run(
        "git", "submodule", "update", "--init", "--recursive", "--jobs", "8", cwd=source
    )
    actual = run("git", "submodule", "status", "--recursive", cwd=source, capture=True)
    expected = (HERE / "submodules.txt").read_text()

    # Decorations describe local branches and tags; object IDs and paths are the pin.
    def pins(text):
        return [line.strip().split()[:2] for line in text.splitlines()]

    if pins(actual) != pins(expected):
        raise RuntimeError("Submodule revisions differ from the recorded release")
    for _, path in pins(actual):
        if (
            path != "wine"
            and run(
                "git",
                "diff",
                "HEAD",
                "--name-only",
                "--ignore-submodules=all",
                cwd=source / path,
                capture=True,
            ).strip()
        ):
            raise RuntimeError(
                f"Submodule {path} has local source changes; preserving them and stopping"
            )
    wine = source / "wine"
    patch = (HERE / "wine.patch").read_text()
    changes = run("git", "diff", "HEAD", "--binary", cwd=wine, capture=True)
    if changes and changes != patch:
        raise RuntimeError(
            "Wine has changes outside this patch; preserving them and stopping"
        )
    if not changes:
        run("git", "apply", "--check", str(HERE / "wine.patch"), cwd=wine)
        # Include added IDL files in subsequent diff/provenance checks too.
        run("git", "apply", "--intent-to-add", str(HERE / "wine.patch"), cwd=wine)
    destination = wine / "dlls/mmdevapi"
    files = {
        "export.h": "export.h",
        "render.c": "spatial_render.c",
        "emitter.h": "emitter.h",
        "spatial.h": "spatial.h",
        "scene.h": "scene.h",
        "transport.h": "transport.h",
        "wine/spatial_unix.c": "spatial_unix.c",
        "wine/spatial_unix.h": "spatial_unix.h",
    }
    for original, target in files.items():
        shutil.copyfile(COMPONENT / original, destination / target)
    for name in ("transport", "export"):
        (destination / f"spatial_{name}.c").write_text(
            '#if 0\n#pragma makedep unix\n#endif\n#include "config.h"\n#ifdef __linux__\n'
            + (COMPONENT / f"{name}.c").read_text()
            + "\n#endif\n"
        )
    run(
        "python3",
        str(COMPONENT / "generate_hrtf.py"),
        str(sofa_library),
        str(sofa),
        str(destination / "hrtf_data.h"),
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path, help="Dedicated source/build directory")
    parser.add_argument("--mysofa", type=Path, required=True)
    parser.add_argument("--sofa", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--prepare-only", action="store_true")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    base = json.loads((HERE / "base.json").read_text())
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    source, build = work / "source", work / "build"
    prepare(source, base, args.mysofa.resolve(), args.sofa.resolve())
    wine = source / "wine"
    changed = run(
        "git", "diff", "HEAD", "--name-only", cwd=wine, capture=True
    ).splitlines()
    additions = [
        "spatial_export.c",
        "export.h",
        "spatial_render.c",
        "emitter.h",
        "spatial.h",
        "scene.h",
        "transport.h",
        "spatial_transport.c",
        "spatial_unix.c",
        "spatial_unix.h",
        "hrtf_data.h",
    ]
    inputs = sorted(set(changed + ["dlls/mmdevapi/" + name for name in additions]))

    def input_hashes():
        return {
            name: hashlib.sha256((wine / name).read_bytes()).hexdigest()
            for name in inputs
        }

    prepared_hashes = input_hashes()
    if args.prepare_only:
        return
    build.mkdir(exist_ok=True)
    # Proton invokes /bin/bash internally. NixOS supplies that through steam-run.
    prefix = ["steam-run"] if not Path("/bin/bash").exists() else []
    configure = [
        str(source / "configure.sh"),
        "--container-engine=docker",
        "--build-name=" + base["build_name"],
        "--proton-sdk-image=" + base["sdk"],
    ]
    makefile = build / "Makefile"
    signature = "# Generated by: " + " ".join(configure)
    if not makefile.exists() or makefile.read_text().splitlines()[0] != signature:
        run(*prefix, *configure, cwd=build)
    run(*prefix, "make", f"-j{args.jobs}", f"J={args.jobs}", "redist", cwd=build)
    if input_hashes() != prepared_hashes:
        raise RuntimeError(
            "Wine source changed during the build; rebuild before recording provenance"
        )
    output = build / "redist"
    for required in (
        "proton",
        "compatibilitytool.vdf",
        "toolmanifest.vdf",
        "files/bin/wine",
    ):
        if not (output / required).is_file():
            raise RuntimeError(f"Incomplete compatibility tool: missing {required}")
    documentation = output / "files/share/doc/amps-spatial"
    documentation.mkdir(parents=True, exist_ok=True)
    for filename in ("ATTRIBUTION.md", "README.md", "COPYING.LIB"):
        shutil.copyfile(COMPONENT / filename, documentation / filename)
    manifest = dict(base)
    manifest["wine_inputs_sha256"] = prepared_hashes
    manifest["wine_patch_sha256"] = hashlib.sha256(
        (HERE / "wine.patch").read_bytes()
    ).hexdigest()
    manifest["sofa_sha256"] = hashlib.sha256(args.sofa.read_bytes()).hexdigest()
    (documentation / "build.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Built {base['build_name']}: {output}")
    print(
        "Not installed. Copy this complete directory into Steam's compatibilitytools.d to select it."
    )


if __name__ == "__main__":
    main()
