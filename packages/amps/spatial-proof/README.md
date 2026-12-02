# Isolated Windows spatial-audio feasibility proof

The actual Windows spatial API now renders dynamic objects in this isolated
prototype. It is **not installed in Steam or AMPS**, and it is not a completed
Linux object-transport bridge. The library audit and first real-game trace are
in [AUDIT.md](AUDIT.md).

## What was proved

- Patched Valve Wine `proton_11.0` at
  [`dc26e61847081a1b5cb0733dc30feba6ee575482`](https://github.com/ValveSoftware/wine/blob/dc26e61847081a1b5cb0733dc30feba6ee575482/dlls/mmdevapi/spatialaudio.c).
  The unmodified implementation reports zero dynamic capacity and does not
  implement object position, volume, or end-of-stream.
- A compiled Windows client uses `IMMDevice::Activate(ISpatialAudioClient)` and
  the normal render-stream interfaces. It does not call a private mock API.
- The client passed on Wine 11.0 and the installed Proton Experimental
  `experimental-11.0-20260910b-x86_64`. Each submitted 288,000 frames over 600
  event-driven updates in approximately six seconds, followed by lifecycle
  checks. The full capture contains 288,960 frames.
- Tests cover 16-object exhaustion/reuse, static duplication, invalid ordering,
  invalid values, movement, gain/mute, a static center bed mixed with a moving
  object, explicit and implicit end-of-stream, immediate release after the final
  submitted buffer, stop and reset. Samples survive immediate release.
- Independent signal checks find approximately 11.79 dB ipsilateral energy
  advantage at the left/right positions, distinct height/rear impulse responses,
  silence during mute, and nonzero bed audio. These are signal tests, not a
  perceptual listening assessment or end-to-end latency measurement.
- Native AddressSanitizer/UndefinedBehaviorSanitizer tests passed. The optimized
  native renderer measured approximately 3.2 ms of CPU time per 10 ms block for
  16 moving voices on this machine. Sanitizer timings are not performance data;
  this benchmark is not a guarantee under full game/system load.
- Cyberpunk startup exercised the real API for 4,968 updates with a 7.1.4 static
  bed and zero requested dynamic objects. No gameplay/benchmark completion was
  verified. [Trace summary](cyberpunk-trace.json) preserves that boundary.

## Renderer and supported scope

The proof supports mono float32 objects at 48 kHz, up to 16 dynamic objects plus
13 defined static positions (7.1.4 plus back center), and a stereo WASAPI output.
Begin/End follow the underlying audio client's event clock, period and current
padding. A fresh output buffer is zeroed before additive mixing; PCM does not
accumulate across updates. Objects retain independent filter history and gain.

`generate_hrtf.py` uses libmysofa and the supplied MIT KEMAR SOFA file, resampled
to 48 kHz. It samples 266 directions on a 15-degree grid, preserves all 559 FIR
taps (including the SOFA delays), and maps Windows right/up/back to SOFA
front/left/up. The nearest grid filter is selected and changes crossfade over a
processing block. LFE feeds both ears without directional filtering. The game
owns source attenuation; this renderer does not add distance attenuation.

This deliberately bounded renderer lacks continuous angular interpolation,
personalized HRTFs, head tracking, the HRTF-specific/metadata/ISpatialAudioClient2
interfaces, device-loss recovery, cross-process resource arbitration, dynamic
resource revocation notifications, and a pool to drain FIR tails beyond an
object's final processing block. It has no limiter or normalization of summed
voices. It is unsuitable for installation as a general replacement DLL yet.
There is no Dolby or DTS encoder, implementation, branding entitlement, or
license claim.

## Reproduce the isolated proof

From this directory, with Nix, Python, a native C compiler, make, patch, and a
running PipeWire-Pulse service:

```sh
python3 build.py
```

The runner fetches a checksum-pinned Valve source archive, resolves build tools
from the Nix `nixpkgs` registry, and records the exact resolution in
`~/.cache/amps-spatial-proof-repro/toolchain.json`. Supply `--nixpkgs` to select an
explicit Nix flake revision and `--workdir` for a new dedicated cache directory.
This does not edit the flake, install global packages, or switch a Nix generation.

Only `mmdevapi.dll` is built. A temporary private Wine prefix receives the DLL;
the runner unlinks any runtime symlink before replacement. Wine normally
redirects PE files marked as Wine builtins to its installed version. For this
test's native override, the runner changes only the 16-byte DOS-stub label,
leaving executable sections/imports unchanged. It never replaces Steam's DLL.

The runner creates a temporary silent sink and removes it in `finally`. Its
diagnostic capture contains only this synthetic client, taken before the output
endpoint. Prefix-specific Wine processes are terminated during cleanup. The
SOFA coefficients and third-party binaries remain in the cache, not this repo.
The SOFA file retains its own dataset license; the Wine patch/renderer use
LGPL-2.1-or-later and the synthetic test client uses MIT.

Successful output points to `client.log`, `baseline.log`, `capture-check.json`,
`renderer-release.log`, and `renderer-sanitized.log`. The clean-directory runner
was actually executed successfully, in addition to the manual Proton run.

To refresh only the local binary inventory:

```sh
python3 scan_library.py library-audit.json "$HOME/.local/share/Steam/steamapps" /tmp/spatial-scan.json
```

The scanner reads files and manifests. It does not launch games, authenticate,
alter settings, or infer ownership from caches.

## Integration boundary and remaining work

Both this worktree and the live checkout were inspected. The current AMPS
`linux_audio.rs` replaces game/media bus nodes with the filter chain from
`pipewire-spatial.nix`; the filtered output becomes the bus source. Its automatic
headphone policy changes filter gains on those bus nodes. That design cannot
serve as the requested independent headphone-listening branch.

The proof renders inside the Windows compatibility layer to establish the API
contract. Its binaural stereo is already processed. Sending it into the current
AMPS game HRTF would double-process it and would not preserve an independent raw
capture path. No AMPS runtime, UI, routing, or Nix configuration was changed.

The subsequent bridge must preserve source PCM and positional metadata until
after it splits capture and listening paths:

```mermaid
flowchart LR
    A[Windows static and dynamic objects] --> B[Bounded PCM and metadata transport]
    B --> C[Conventional channel render]
    C --> D[AMPS raw game bus and capture]
    B --> E[Headphone object renderer]
    C --> F[Listening bypass]
    E --> G[Visible effect or bypass control]
    F --> G
    H[Already binaural game output] --> G
    I[Comms] --> J[Headphone listening mix]
    G --> J
```

“Raw game bus” means no additional headphone processing. A conventional 7.1 PCM
capture cannot itself preserve arbitrary dynamic-object metadata; preserving
that information requires separate stems/metadata or an object-aware format.

Remaining implementation gates:

1. Define and test a bounded timestamped transport, stable object IDs, stream
   disconnect/restart and starvation behavior. Keep diagnostic file writes and
   verbose tracing off the real-time production path.
2. Refactor AMPS raw buses and capture routes independently of headphone effects.
   Preserve comms bypass and conventional speaker playback.
3. Add an actual effect node and bypass to the AMPS graph, backed by routing
   state, plus per-game already-binaural overrides. Do not label ordinary 7.1
   virtualization as object audio or automatically process every stereo game.
4. Trace a representative gameplay scene in a candidate that actually emits
   dynamic objects, and load-test both render paths together. The existing
   Cyberpunk trace proves system static-bed use only.
5. Coordinate with the parallel NVIDIA work before any live integration. Build
   the full intended workstation generation with related pending changes; never
   activate this isolated worktree as a partial system generation.

Installed runtimes and existing game prefixes were not patched; the game trace
used a copied prefix. No live dotfiles configuration, default audio device,
streaming service or account settings were changed. No purchase, reboot, commit
or push was performed. A live bridge and visible AMPS graph control remain
unimplemented; this directory is the tested feasibility milestone and audit for
that work. Machine-readable test results are in [validation.json](validation.json).
