{ pkgs }:
let
  tests = import ./tests.nix { inherit pkgs; };
  wine = import ./. { inherit pkgs; };
  windows = pkgs.pkgsCross.mingwW64.windows;
in
pkgs.runCommand "spatial-windows-reference-0.1.0"
  {
    nativeBuildInputs = [
      pkgs.zip
      pkgs.python3
    ];
  }
  ''
    mkdir -p bundle/source/headers bundle/licenses "$out"
    cp ${tests}/bin/observe*.exe ${tests}/bin/collect-reference.ps1 ${tests}/bin/REFERENCE.md bundle/
    cp ${./observe.c} bundle/source/observe.c
    cp ${./base.json} bundle/source/wine-base.json
    for name in spatialaudioclient spatialaudiohrtf spatialaudiometadata; do
      cp ${wine}/include/wine/windows/$name.h bundle/source/headers/
    done
    cp ${./spatialaudiohrtf.idl} ${./spatialaudiometadata.idl} bundle/source/
    tar -xzf ${wine.src} --wildcards '*/include/spatialaudioclient.idl'
    cp wine-*/include/spatialaudioclient.idl bundle/source/
    cp ${./0002-spatial-client2.patch} bundle/source/
    cp ${../COPYING.LIB} bundle/licenses/Wine-LGPL-2.1.txt
    cp ${./COPYING.MIT} bundle/licenses/Observer-MIT.txt
    cp ${windows.mcfgthreads.src}/LICENSE.TXT bundle/licenses/MCF-Gthread.txt
    cp ${windows.mcfgthreads.src}/licenses/*.txt bundle/licenses/
    tar -xjf ${windows.mingw_w64.src} --wildcards '*/COPYING*' '*/DISCLAIMER*'
    cp -r mingw-w64-*/COPYING* mingw-w64-*/DISCLAIMER* bundle/licenses/
    cat > bundle/source/BUILD.txt <<'EOF'
    Observer: MIT. Public Wine interface declarations: LGPL-2.1-or-later.
    Generated headers use the Wine revision in wine-base.json and the included
    Client2 patch and HRTF/metadata declarations. They require MinGW system headers.
    Runtime: MinGW-w64 ${windows.mingw_w64.version}, GCC ${pkgs.pkgsCross.mingwW64.stdenv.cc.version}, MCF Gthread ${windows.mcfgthreads.version}.
    MCF Gthread and GCC runtime permissions include the GCC Runtime Library
    Exception 3.1; their notices are in ../licenses.

    Build with the corresponding i686/x86_64 MinGW GCC toolchain:
      gcc -O2 -Wall -Wextra -Iheaders observe.c -static -lole32 -luuid -ladvapi32 -o observe.exe
    The Nix cross toolchain supplies MCF Gthread in its library search path.
    The repository's pinned flake builds both architectures with:
      nix build .#spatial-windows-reference

    These are observation tools. Successful execution under Wine is not native
    Windows evidence. See ../REFERENCE.md for collection instructions.
    EOF
    python3 - <<'PY'
    import hashlib
    import json
    from pathlib import Path
    root = Path('bundle')
    records = {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
               for p in sorted(root.rglob('*')) if p.is_file()}
    (root / 'SHA256.json').write_text(json.dumps(records, indent=2) + '\n')
    PY
    find bundle -exec touch -h -t 198001010000 {} +
    cd bundle
    find . -type f | LC_ALL=C sort | zip -X -q "$out/spatial-windows-reference.zip" -@
  ''
