{
  lib,
  stdenv,
  pkg-config,
  wayland,
  wayland-scanner,
  wayland-protocols,
  pipewire,
  kdePackages,
}:
stdenv.mkDerivation {
  pname = "plasma-capture-probe";
  version = "1";
  src = ./plasma-capture-probe.c;
  dontUnpack = true;
  nativeBuildInputs = [
    pkg-config
    wayland-scanner
  ];
  buildInputs = [
    wayland
    pipewire
  ];
  buildPhase = ''
    protocol=${kdePackages.plasma-wayland-protocols}/share/plasma-wayland-protocols/zkde-screencast-unstable-v1.xml
    wayland-scanner client-header "$protocol" zkde-screencast-unstable-v1-client-protocol.h
    wayland-scanner private-code "$protocol" zkde-screencast-unstable-v1-protocol.c
    protocol=${wayland-protocols}/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
    wayland-scanner client-header "$protocol" xdg-shell-client-protocol.h
    wayland-scanner private-code "$protocol" xdg-shell-protocol.c
    protocol=${wayland-protocols}/share/wayland-protocols/staging/color-management/color-management-v1.xml
    wayland-scanner client-header "$protocol" color-management-v1-client-protocol.h
    wayland-scanner private-code "$protocol" color-management-v1-protocol.c
    $CC -std=c11 -Wall -Wextra -Werror -O2 -I. \
      $(pkg-config --cflags wayland-client libpipewire-0.3) "$src" \
      zkde-screencast-unstable-v1-protocol.c xdg-shell-protocol.c color-management-v1-protocol.c \
      -o plasma-capture-probe $(pkg-config --libs wayland-client libpipewire-0.3)
  '';
  installPhase = ''install -Dm755 plasma-capture-probe "$out/bin/plasma-capture-probe"'';
  meta.platforms = lib.platforms.linux;
}
