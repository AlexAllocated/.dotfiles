# Implementation evidence

This work is not the complete release described in the plan. The local core
path is implemented; advanced compatibility, hardware/game acceptance and live
deployment remain separate gates. Nothing has been submitted upstream.

## Checks exercised

- Native rendering: HRTF distance/custom gain, cardioid/cone orientation,
  bounded environment tails, ordinary-object gain invariance, direction, continuous filter interpolation, elevation/bed
  mapping, pose/capture independence, recenter, released tails, bounded rapid
  object churn, nonfinite and extreme finite samples.
- Transport: bounded queue wrap/overflow, malformed records, descriptor and
  credential validation, generation rejection, cross-process ordering and
  disconnect, asynchronous export recovery, reset floors, fresh generations
  and stalled consumers. AddressSanitizer and UndefinedBehaviorSanitizer runs include the
  renderer, transport, alignment and callback/worker bridge.
- Measured bridge: frame offset and application gain matching, ambiguous and
  unrelated PCM rejection, retained tails, variable device quantum, worker
  stall fallback and listening bypass.
- Private PipeWire: two independent object streams, directional headphone PCM,
  disconnect cleanup, and an aligned reference/listening/capture graph with
  124,928 bit-identical capture frames in the recorded run.
- Scene recording: two streams and 1,000 updates round-trip with identical
  PCM and understood object controls. The reader rejects corrupt CRCs,
  truncation and oversized records; its unit tests pass under sanitizers.
  Inspection distinguishes moving dynamic PCM from static beds, silent
  movement, new generations and frame gaps; malformed files produce no partial
  evidence summary.
- AMPS: actual NVIDIA AFX and DeepFilter control changes, routing, duplicate
  engine exclusion, undo/redo, filter crash/restart, raw capture invariance,
  mixed ordinary/object applications, per-application settings and receiver
  crash fallback. Tracking controls reach the receiver; the runtime reports
  unavailable without a connected headset. Ordinary applications can bypass
  channel virtualization independently of applications sharing their bus.
- The real Wine-to-AMPS integration uses a private Pulse server and a
  WirePlumber policy instance without hardware monitors. AMPS acquires a
  positive scene/reference match, switches listening modes, preserves all
  eight capture channels bit for bit, and keeps conventional capture running when
  the scene receiver crashes.
- UI: production build and 23 graph/layout tests. Rust tests cover persistence,
  legacy rollback copy, route ownership, application overrides and transient,
  deduplicated recenter commands.
- Packaging: complete Wine and AMPS-Spatial-11 builds. Synthetic 32/64-bit
  clients run through the complete Proton tool under Steam Linux Runtime 4.
  Both submit 288,000 frames over approximately six seconds. The Client2
  activation layout is checked against the packed Windows SDK ABI. HRTF COM
  tests also pass in both architectures. The full Steam runtime test kills and
  restarts the external renderer, verifies stable identity/fresh generations,
  and records continued conventional PCM.
  Basic 32/64-bit clients also pass with a stereo destination while the Wine
  source retains all eight conventional channels. Fresh-prefix Proton startup
  has intermittently timed out before the client starts or after its report;
  those failed attempts are not counted as audio passes.
  Documented clock/clock2/volume services and their references after spatial
  stream release pass in both Proton architectures. The harness cleans each
  test prefix between architectures, including detached Wine services.
- Native-reference tooling: both observer architectures execute under Wine and
  produce parseable observations, including competing reservations. The
  collection script passes PowerShell parsing. The portable reference ZIP
  passes archive, per-file SHA-256, x86/x64 executable and fixed-timestamp checks.
  Native Windows execution of
  that collector and its observations remains unverified.
- Repository: `scripts/dotctl check`, including all configured flake checks.

The initial mixed-source test exposed underruns in its paced synthetic source,
which lacked a device-buffer prefill. The fixture now prefills conventional
PCM while respecting the bounded scene queue. The invariance comparison was
retained; it was not weakened to tolerate missing samples.

The optimized release renderer measured p99 1.791 ms for sixteen moving objects
plus all seventeen static objects in a 10 ms block in one run. This is an isolated microbenchmark, not
the required loaded-workstation or two-hour acceptance result. The aligned
listening bridge currently adds 2048 frames (42.67 ms at 48 kHz), independently
of ALVR latency. The receiver publishes that buffer size and AMPS displays it
separately from unmeasured device/ALVR latency. That buffering needs latency
acceptance before live rollout.

## Outstanding work and evidence

- Metadata factory/items/read/write/stream contracts; supported metadata formats must have an actual interpreter.
- Native Windows behavior results, including provider/endpoint settings.
- Cross-stream capacity reservation/revocation and notifications; broader
  stop/reset/invalidation conformance. Renderer restart now renegotiates
  asynchronously, but device-wide invalidation remains separate.
- Seamless graph-wide switching and additional channel/rate/device cases.
- Native validation of HRTF limits/defaults and the chosen environment model.
- Quest/ALVR orientation, recenter and tracking-loss hardware acceptance,
  including capture comparisons while the headset actually moves.
- Actual Hogwarts/Halo/Jedi dynamic-object gameplay and Cyberpunk static-bed
  gameplay. Neither binary GUID matches nor synthetic objects close this gate.
- Two-hour game/capture/comms load run, underrun/deadline measurements and
  subjective direction/tracking checks.
- Reconciliation with the parallel desktop/NVIDIA configuration, complete
  workstation build, approved activation and live routing/UI verification.

Stock Proton and the unchanged proof remain available. The custom tool is
built separately and has not been installed over Steam's managed tools.
