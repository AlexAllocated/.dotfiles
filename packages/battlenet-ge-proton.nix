{
  lib,
  stdenvNoCC,
  fetchurl,
}:
let
  pin = builtins.fromJSON (builtins.readFile ../pins/battlenet-ge-proton.json);
in
stdenvNoCC.mkDerivation {
  pname = "battlenet-ge-proton";
  inherit (pin) version;
  src = fetchurl {
    url = "https://github.com/GloriousEggroll/proton-ge-custom/releases/download/${pin.version}/${pin.version}-x86_64.tar.gz";
    inherit (pin) sha256;
  };
  dontBuild = true;
  dontStrip = true;
  dontPatchELF = true;
  dontPatchShebangs = true;
  installPhase = ''
    runHook preInstall
    test -f files/lib/wine/x86_64-unix/winewayland.so
    mkdir -p "$out"
    cp -a . "$out/"
    runHook postInstall
  '';
  meta = {
    description = "Pinned GE-Proton runtime for native Wayland Battle.net and HDR games through UMU";
    homepage = "https://github.com/GloriousEggroll/proton-ge-custom";
    license = with lib.licenses; [
      bsd3
      lgpl21Plus
      zlib
    ];
    platforms = [ "x86_64-linux" ];
  };
}
