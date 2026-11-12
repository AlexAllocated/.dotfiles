{ kwin }:
kwin.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ../patches/kwin-headless-hdr.patch ];
})
