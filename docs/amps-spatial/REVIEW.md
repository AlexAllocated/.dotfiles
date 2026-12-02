# Review the local spatial implementation

Upstream submission is yours. This branch contains local code, tests and a
complete separate Proton build; it is not the complete release or an activated
workstation configuration. Start with these boundaries:

1. **Capture ownership:** `packages/amps/src/linux_audio.rs` keeps the original
   source-to-bus capture links and creates separate listening branches. Ordinary
   already-binaural applications use a conventional bypass branch; other
   applications can remain virtualized. Persisted changes use the existing
   revisions and undo/redo in `control.rs`.
2. **Replacement evidence:** `alignment.c` requires a measured PCM/frame match.
   `bridge.c` retains delayed conventional samples and chooses them when the
   worker misses a deadline. `filter.c` publishes actual activity, tracking and
   fallback state. The current listening delay is 2048 frames, or 42.67 ms.
   AMPS shows the receiver's buffer duration separately from device/ALVR latency.
3. **Object ownership:** Wine patches 0001/0004 retain submitted samples through
   the current update without retaining an application reference cycle. The
   renderer owns bounded FIR and room tails independently of COM objects.
4. **Recovery:** `export.c` keeps connection setup and retry off the audio path.
   A stable stream ID identifies the listening contribution; a new generation
   and shared memory identify each negotiated scene. Reset, overflow and
   disconnect discard queued state. AMPS must reacquire positive alignment.
5. **HRTF choices:** `emitter.h` and `render.c` implement source orientation,
   directivity, distance and environment behavior. Ordinary objects receive no
   extra distance attenuation. Wine's distance-limit conversion currently follows
   Microsoft's example; native observations still need to settle the API's units
   and accepted ranges. Room presets are our implementation, not Microsoft's.
6. **Honest capabilities:** metadata headers and unsupported-format errors exist,
   but the metadata factory/reader/writer/copier and stream interpreter do not.
   Cross-stream resource policy, notifications and broader device recovery also
   remain unfinished. These are release gates, not claims to infer from passing
   synthetic tests.

`VALIDATION.md` separates exercised checks from Windows, gameplay, Quest and
loaded-workstation evidence still needed. `PATCHES.md` maps the carried patches.
The native observation program records results rather than treating the local
implementation as its own Windows reference.
The packaged `collect-reference.ps1` runs both observer architectures and records
the selected provider/settings. `nix build .#spatial-windows-reference` produces
a portable ZIP with both probes, source, hashes and notices. `GAMEPLAY.md` describes scene evidence that can
close the separate real-game gate.

For review, inspect the capture/listening boundary first, then the ownership and
recovery changes, then the HRTF assumptions. Live installation should wait for
reconciliation with the parallel desktop configuration and the remaining
acceptance work. Stock Proton and the original proof remain intact.
