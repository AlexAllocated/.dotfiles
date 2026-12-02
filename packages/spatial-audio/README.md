# Spatial audio components

This directory contains an independent C renderer, bounded Linux transport,
PipeWire receiver, and patches against pinned Wine master. AMPS owns listening
policy and raw-capture routing in `../amps`. The original `../amps/spatial-proof`
remains the reproducible baseline.

This is an implementation in progress. Native multi-stream rendering and AMPS
capture isolation have integration tests. Wine's Unix export and Client2 are
implemented. The optional aligned receiver replaces individual listening
contributions in AMPS after measuring a match, with ordinary sources on a
separate branch. Complete Wine and custom Proton builds have run synthetic
32/64-bit clients, including HRTF activation and controls. Metadata interpretation, native Windows comparisons,
hardware tracking acceptance and the real-game acceptance run remain required.

## Build and exercise

With a C compiler, Python, libmysofa, PipeWire/OpenVR development headers and pkg-config:

```sh
make check host build/send-scene
python3 test_host.py build /usr/share/pipewire
python3 test_aligned.py build /usr/share/pipewire
python3 test_recording.py build
```

Override `MY_SOFA` and `SOFA` for installations in another prefix. The host test
creates a private PipeWire server, two independently identified object streams,
and records their actual PCM. It does not route sound to physical devices.

```sh
make check BUILD=build-sanitized \
  CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'
```

Nix derivations in `default.nix` and `wine/default.nix` accept the repository's
pinned `pkgs`. They build a native host and complete custom Wine respectively;
they do not activate the workstation or replace an installed Wine/Proton DLL.

## Contract

`spatial.h` exposes scene submission, conventional 7.1 output, headphone output,
pose updates and recentering. Coordinates are right/up/back, in metres. Ordinary
objects receive no additional distance attenuation. The renderer currently
negotiates only 48 kHz float PCM, up to 64 objects and 1024 frames per block.
Unsupported rates fail explicitly. Source buffers belong to the caller and
need remain valid only for the render call. Released-object FIR tails are mixed
into a bounded future-output buffer. Pose never changes conventional output.
HRTF objects additionally carry source orientation, omni/cardioid/cone directivity,
natural/custom distance decay, custom dB gain and an environment preset. The
room presets are independent diffuse approximations, not copies of Microsoft's
renderer. `emitter.h` defines the renderer's explicit units and validation.
The Wine adapter currently follows the published Spatial Audio example's linear
distance limits; native Windows results must resolve the documented ambiguity.

The transport uses one private-directory Unix sequenced-packet connection per
stream, verifies the peer uid, negotiates its exact version/rate/size, and passes
a sealed shared-memory descriptor. PCM and object positions/gains are published
as one record with an absolute frame index and connection generation. Version 3
also carries intrinsic HRTF controls and a stable stream identity distinct from
that generation. Four
fixed slots bound queued scene audio. Overflow does not overwrite unread data.
Publication and consumption allocate nothing and take no locks. Connection
setup, shutdown and peer checks belong outside the audio callback. Wine's export
worker connects asynchronously, retries an absent/restarted service, and discards
queued state after overflow, reset or disconnect. Each negotiation creates new
shared memory and a fresh generation; it cannot revive old renderer state.

The native host renders on background threads. With `--aligned`, each stream is
an eight-channel conventional-reference input and a two-channel listening
output. The worker measures frame alignment and source gain against its rendered
history. Ambiguous or unrelated PCM stays conventional. The callback uses fixed
queues and a 2048-frame listening delay for both choices, never a blocking wait.
The raw capture branch stays upstream of that delay. Initial acquisition blends
over 256 samples; missed deadlines immediately use the corresponding retained
conventional sample. Seamless graph-wide mode/device transitions still need work.

The host exposes `spatial.stream`, `spatial.kind`, `spatial.verified` and actual
`spatial.active` state. A handshake alone cannot enable automatic replacement.
Application tracking and already-binaural controls use the filter's Props;
OpenVR pose acquisition and snapshots stay outside device callbacks. Tracking
is off by default, with a head-relative override and transient recenter command.
ALVR transport latency is reported as unknown, separately from local buffering.

The renderer preserves normal and over-range PCM. Nonfinite input becomes zero;
pathological finite magnitudes above 2^96 are bounded to prevent accumulation
overflow. Listening output has a final safety clip; user listening controls do
not modify the conventional capture signal.

Wine's optional export is selected by `WINE_SPATIAL_SOCKET`. Conventional Wine
rendering remains independent of whether export succeeds. The PulseAudio
backend carries `wine.spatial.stream` so consumers can associate one output with
one exported scene rather than guessing from process name. The host is usable
without AMPS, and ordinary Wine does not require the host to be running.
When export is selected, Wine keeps the conventional source in 7.1 even if the
default destination is stereo; the existing backend handles destination
conversion. This keeps headphone processing out of AMPS's capture source.

See `../../docs/amps-spatial/BEHAVIOR.md` for acceptance gates and
`../../docs/amps-spatial/UPSTREAM.md` for the review dossier. Upstream submission
belongs to Alex after code review. No upstream submission has been made.

## Packaged local testing

`proton/build.py` prepares the exact revisions in `proton/base.json`, verifies
submodule pins, applies the component patch, builds Valve's complete `redist`
target using the pinned SDK image, and includes input hashes and attribution.
It never installs into Steam. `proton/test_runtime.py` runs both test clients
through the complete tool under Steam Linux Runtime 4 in a fresh prefix. Its
`--host` and `--pipewire-configuration` options additionally exercise export,
receiver crash/restart and uninterrupted conventional audio in that runtime.

The Nix packages are `spatial-audio`, `wine-spatial` and `spatial-windows-tests`.
The last package cross-compiles the regression clients, integration signal
generator and native observation client for both 32-bit and 64-bit Windows:

```sh
nix build .#spatial-audio .#wine-spatial .#spatial-windows-tests --no-link
```

The AMPS private integration harness accepts `AMPS_TEST_WINE` (the packaged
Wine executable), `AMPS_TEST_WINE_CLIENT` (`test-listening64.exe` or its 32-bit
counterpart) and `AMPS_TEST_SPATIAL_BUILD` (the native build directory) to test
real Wine activation through Pulse, measured scene replacement and raw capture.
It starts its own WirePlumber policy instance with no hardware monitors and
keeps prefixes and policy state in a temporary directory.

The workstation option
`dotfiles.amps.spatialObjects = true` adds a separate receiver service using a
private runtime directory. It remains opt-in until the acceptance gates pass.
For a selected game, pass `WINE_SPATIAL_SOCKET` pointing to that service's
`$XDG_RUNTIME_DIR/amps-spatial/scene.sock` and make the containing directory
available to the Steam runtime. Stock Proton remains the rollback choice.
Activation must use the complete reconciled workstation configuration.

## Diagnostic scene files

`spatial-scene capture SOCKET FILE SECONDS` records complete scenes from up to
sixteen streams into a new file. It refuses to overwrite an existing file.
`spatial-scene replay SOCKET FILE` replays to a compatible receiver with new
connection generations. These tools perform I/O outside any audio callback.

`spatial-scene inspect FILE` validates the complete recording before writing a
JSON summary. It reports each stream's peak dynamic-object count, static-bed
mask, nonzero PCM, position changes, generation changes and frame gaps. Motion
is counted only for the same dynamic object in consecutive updates of one
generation. `moving_dynamic_pcm_updates` additionally requires nonzero PCM in
that object's update. Static beds, recycled IDs and silence cannot satisfy that
counter. This is submitted-scene evidence, not a claim about audibility or which
game produced it. Inspection and replay support sixteen distinct stream IDs per
file. See `../../docs/amps-spatial/GAMEPLAY.md` for the remaining gameplay gate.

The file starts with `AMPSCN1\0`, little-endian version 1 and sample rate 48000.
Each record starts with a 32-bit byte length and CRC-32 (IEEE), followed by
64-bit arrival time in nanoseconds, stream identity, connection generation and
absolute audio frame, then 32-bit block frame count and object count. Each object
contains its 64-bit ID, 32-bit valid frame count and bed identity, four binary32
values for XYZ and gain, the 22 words specified in `emitter.h`, and its valid
binary32 mono samples. All words are little-endian. No pointers, padding or
native compiler structures are written. Readers bound lengths/counts, validate
controls, verify the CRC and reject incomplete updates. Arrival timestamps pace
replay; absolute audio frames remain the alignment reference. This diagnostic
format preserves understood object controls; ordinary PCM captures do not.
