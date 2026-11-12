{
  lib,
  stdenv,
  pkg-config,
  wayland,
  wayland-scanner,
  kdePackages,
}:
stdenv.mkDerivation {
  pname = "sunshine-plasma-virtual-output";
  version = "1";
  src = ../scripts/nixos/plasma-virtual-output.c;
  dontUnpack = true;
  nativeBuildInputs = [
    pkg-config
    wayland-scanner
  ];
  buildInputs = [ wayland ];
  buildPhase = ''
    runHook preBuild
    protocol=${kdePackages.plasma-wayland-protocols}/share/plasma-wayland-protocols/zkde-screencast-unstable-v1.xml
    wayland-scanner client-header "$protocol" zkde-screencast-unstable-v1-client-protocol.h
    wayland-scanner private-code "$protocol" zkde-screencast-unstable-v1-protocol.c
    $CC -std=c11 -Wall -Wextra -Werror -O2 -I. \
      $(pkg-config --cflags wayland-client) "$src" zkde-screencast-unstable-v1-protocol.c \
      -o sunshine-plasma-virtual-output $(pkg-config --libs wayland-client)
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    install -Dm755 sunshine-plasma-virtual-output "$out/bin/sunshine-plasma-virtual-output"
    mkdir -p "$out/share/applications"
    cat > "$out/share/applications/org.local.sunshine-plasma-virtual-output.desktop" <<EOF
    [Desktop Entry]
    Type=Application
    Name=Moonlight Virtual Output
    Exec=$out/bin/sunshine-plasma-virtual-output
    NoDisplay=true
    X-KDE-Wayland-Interfaces=zkde_screencast_unstable_v1
    EOF
    runHook postInstall
  '';
  meta = {
    description = "Hold the Plasma Moonlight virtual output without a second streaming server";
    platforms = lib.platforms.linux;
    mainProgram = "sunshine-plasma-virtual-output";
  };
}
