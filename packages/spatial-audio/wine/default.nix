{ pkgs }:
let
  base = builtins.fromJSON (builtins.readFile ./base.json);
  hrtf = pkgs.runCommand "spatial-kemar-coefficients" { nativeBuildInputs = [ pkgs.python3 ]; } ''
    mkdir -p "$out"
    python3 ${../generate_hrtf.py} ${pkgs.libmysofa}/lib/libmysofa.so \
      ${pkgs.libmysofa}/share/libmysofa/MIT_KEMAR_normal_pinna.sofa "$out/hrtf_data.h"
  '';
in
pkgs.wineWow64Packages.stable.overrideAttrs (old: {
  pname = "wine-spatial";
  version = "git-${builtins.substring 0 12 base.revision}";
  src = pkgs.fetchurl {
    name = "wine-${base.revision}.tar.gz";
    url = "https://codeload.github.com/wine-mirror/wine/tar.gz/${base.revision}";
    sha256 = base.archive_sha256;
  };
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
    pkgs.autoconf
    pkgs.perl
  ];
  # This stable-package backport is already present in the pinned master.
  patches =
    builtins.filter (patch: (patch.name or "") != "add-dll-accept-device-paths") (old.patches or [ ])
    ++ [
      ./0001-spatial-objects.patch
      ./0002-spatial-client2.patch
      ./0003-spatial-transport.patch
      ./0004-spatial-stream-teardown.patch
      ./0005-spatial-hrtf.patch
      ./0006-spatial-reconnect.patch
      ./0007-spatial-format-negotiation.patch
      ./0008-spatial-conventional-reference.patch
      ./0009-spatial-clock-services.patch
    ];
  postPatch = (old.postPatch or "") + ''
    cp ${../export.h} dlls/mmdevapi/export.h
    { echo '#if 0'; echo '#pragma makedep unix'; echo '#endif'; echo '#include "config.h"'; echo '#ifdef __linux__'; cat ${../export.c}; echo '#endif'; } > dlls/mmdevapi/spatial_export.c
    cp ${../emitter.h} dlls/mmdevapi/emitter.h
    cp ${../render.c} dlls/mmdevapi/spatial_render.c
    cp ${../spatial.h} dlls/mmdevapi/spatial.h
    cp ${../scene.h} dlls/mmdevapi/scene.h
    cp ${../transport.h} dlls/mmdevapi/transport.h
    { echo '#if 0'; echo '#pragma makedep unix'; echo '#endif'; echo '#include "config.h"'; echo '#ifdef __linux__'; cat ${../transport.c}; echo '#endif'; } > dlls/mmdevapi/spatial_transport.c
    cp ${./spatial_unix.c} dlls/mmdevapi/spatial_unix.c
    cp ${./spatial_unix.h} dlls/mmdevapi/spatial_unix.h
    cp ${hrtf}/hrtf_data.h dlls/mmdevapi/hrtf_data.h
    perl tools/make_requests
    perl tools/make_specfiles
    autoreconf -f
  '';
  postInstall = (old.postInstall or "") + ''
    install -Dm644 ${../ATTRIBUTION.md} "$out/share/doc/wine-spatial/ATTRIBUTION.md"
    install -Dm644 ${../COPYING.LIB} "$out/share/doc/wine-spatial/COPYING.LIB"
  '';
})
