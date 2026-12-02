{ pkgs }:
let
  wine = import ./. { inherit pkgs; };
  build =
    cross: bits:
    cross.stdenv.mkDerivation {
      pname = "spatial-windows-tests-${bits}";
      version = "0.1.0";
      src = pkgs.lib.cleanSource ./.;
      buildInputs = [ cross.windows.mcfgthreads ];
      dontConfigure = true;
      buildPhase = ''
        runHook preBuild
        mkdir -p headers
        for name in spatialaudioclient spatialaudiohrtf spatialaudiometadata; do
          cp ${wine}/include/wine/windows/$name.h headers/
        done
        for name in test-client test-hrtf test-listening observe; do
          $CC -O2 -Wall -Wextra -Iheaders "$name.c" -static \
            -lole32 -luuid -ladvapi32 -o "''${name}${bits}.exe"
        done
        runHook postBuild
      '';
      installPhase = ''
        mkdir -p "$out/bin"
        cp *.exe "$out/bin/"
        cp collect-reference.ps1 REFERENCE.md "$out/bin/"
      '';
    };
in
pkgs.symlinkJoin {
  name = "spatial-windows-tests-0.1.0";
  paths = [
    (build pkgs.pkgsCross.mingw32 "32")
    (build pkgs.pkgsCross.mingwW64 "64")
  ];
}
