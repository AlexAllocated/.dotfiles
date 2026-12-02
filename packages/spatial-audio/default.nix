{ pkgs }:
pkgs.stdenv.mkDerivation {
  pname = "spatial-audio";
  version = "0.1.0";
  src = pkgs.lib.cleanSourceWith {
    src = pkgs.lib.cleanSource ./.;
    filter =
      path: type:
      !(builtins.elem (baseNameOf path) [
        "build"
        "build-sanitized"
        "__pycache__"
      ]);
  };
  nativeBuildInputs = [
    pkgs.python3
    pkgs.pkg-config
  ];
  buildInputs = [
    pkgs.pipewire
    pkgs.openvr
  ];
  makeFlags = [
    "MY_SOFA=${pkgs.libmysofa}/lib/libmysofa.so"
    "SOFA=${pkgs.libmysofa}/share/libmysofa/MIT_KEMAR_normal_pinna.sofa"
  ];
  buildFlags = [
    "all"
    "host"
    "tracking"
    "build/send-scene"
  ];
  doCheck = true;
  checkTarget = "check";
  installPhase = ''
    runHook preInstall
    install -Dm755 build/spatial-scene "$out/bin/spatial-scene"
    install -Dm755 build/spatial-host "$out/bin/spatial-host"
    install -Dm755 build/pose-monitor "$out/bin/spatial-pose-monitor"
    install -Dm755 build/send-scene "$out/libexec/spatial-send-scene"
    install -Dm644 ATTRIBUTION.md "$out/share/doc/spatial-audio/ATTRIBUTION.md"
    install -Dm644 COPYING.LIB "$out/share/doc/spatial-audio/COPYING.LIB"
    install -Dm644 README.md "$out/share/doc/spatial-audio/README.md"
    runHook postInstall
  '';
  meta = {
    description = "Bounded object audio transport and independent headphone renderer";
    platforms = pkgs.lib.platforms.linux;
    license = pkgs.lib.licenses.lgpl21Plus;
    mainProgram = "spatial-host";
  };
}
