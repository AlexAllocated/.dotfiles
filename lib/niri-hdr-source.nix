{ pkgs, upstream }:
let
  niri = pkgs.applyPatches {
    name = "niri-experimental-hdr-source";
    src = upstream;
    patches = [
      ../patches/niri-adaptive-upstream.patch
      ../patches/niri-experimental-hdr.patch
    ];
  };
  smithay = pkgs.applyPatches {
    name = "smithay-experimental-hdr-source";
    src = pkgs.fetchFromGitHub {
      owner = "Smithay";
      repo = "smithay";
      rev = "65aa86fa5236e41775c313408102a5d5c2d1e2ca";
      hash = "sha256-YD7P5iZAr+0XdeURhq6DkRkFws6Dpn0zSU5Y9qvsyZQ=";
    };
    patches = [ ../patches/smithay-experimental-hdr.patch ];
  };
in
pkgs.runCommand "niri-with-hdr-smithay-source" { } ''
  cp -r ${niri} "$out"
  chmod -R u+w "$out"
  mkdir -p "$out/vendor"
  cp -r ${smithay} "$out/vendor/smithay"
''
