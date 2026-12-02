# Spatial behavior and acceptance matrix

This is an evidence matrix, not a claim of complete Windows conformance.

| Area                   | Contract to establish                                                              | Current evidence                                                                                                               | Remaining gate                                                          |
| ---------------------- | ---------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------------------------- |
| Activation and formats | COM interfaces, category, flags, mono float formats, supported conversion          | Existing proof uses real IMMDevice activation; current Wine uses AUTOCONVERTPCM                                                | Native Windows endpoint/provider results and advanced activation cases  |
| Timing                 | Fixed application update size; separate device clock and queue                     | Complete Wine and Proton builds: 32/64-bit clients each submit 288,000 frames in approximately six seconds                     | Native reference; loaded workstation deadlines                          |
| Capacity               | Min/max reservation, exhaustion, release and notification behavior                 | Proof exercises sixteen objects                                                                                                | Native reference, cross-stream contention/revocation                    |
| Object lifecycle       | First buffer, implicit/explicit EOS, early release, reset                          | Local 32/64-bit regression clients exercise release, reset, untouched objects and EOS                                          | Native reference, stop/reset races and invalidation                     |
| Position and gain      | Coordinate convention, persistent state, errors, no duplicate distance attenuation | Proof directional checks; standalone renderer tests                                                                            | Native invalid-argument/order comparisons                               |
| Static bed             | All seventeen Windows positions, mapped independently from output layout           | Standalone renderer covers lower front and back center mapping                                                                 | Full channel-by-channel integration                                     |
| Tail ownership         | Submitted sound survives release without application object lifetime dependency    | Wine preserves pending submitted buffers; renderer drains released FIR tails into bounded storage; 64-object churn test        | Native reference and sustained churn deadline measurement               |
| HRTF interfaces        | Orientation, directivity, distance model, environment                              | HRTF COM and renderer implemented; 32/64-bit regression clients pass                                                           | Windows comparison and parameter-limit/default validation               |
| Client2                | ABI, options, categories and offload negotiation                                   | Implemented; queries exercised on both architectures; packed activation layout checked against SDK                             | Native behavior comparison; packed activation passed both architectures |
| Metadata               | ABI, negotiation, command framing, lifetime, unsupported formats                   | Metadata ABI and explicit unsupported-format negotiation; no interpreter advertised                                            | Implementation and Windows comparison                                   |
| Capture isolation      | Listening processing and head pose never change conventional capture               | Private PipeWire and AMPS tests preserve exact PCM with mixed applications, listening modes and renderer crash/restart         | Real game path, tracking-motion capture comparison and device switches  |
| Tracking               | Quest/ALVR poses, recenter, stale-pose recovery, no double application             | Background OpenVR adapter, quaternion tests, per-application opt-in and head-relative override; actual controls reach renderer | Real Quest/ALVR headset test; runtime currently reports unavailable     |
| Performance            | p99 below half a processing period; no underruns in two-hour mixed-load run        | Isolated sixteen-object microbenchmark only                                                                                    | Real game plus capture/comms and two-hour soak                          |
| Real games             | Verified gameplay, static bed and actual moving dynamic objects                    | Cyberpunk startup static-bed trace only                                                                                        | Gameplay plus Hogwarts/Halo/Jedi runtime tracing                        |
| Packaging              | Complete separate compatibility tool, reproducible source and rollback             | Complete AMPS-Spatial-11 redist, pinned SDK/source, both clients run under Steam Linux Runtime 4                               | Final rebuild validation, installation and gameplay acceptance          |

Native Windows remains unmeasured. Testbot skips cannot fill the native-reference column. The existing proof directory remains unchanged as baseline evidence; its results do not certify the new renderer or future Wine patches.

`packages/spatial-audio/wine/observe.c` records native results instead of asserting
our local behavior. Run both architectures on a spatial-enabled Windows endpoint,
record the selected provider, and retain the JSON lines. Exit 77 is unavailable,
not a pass. The observer covers basic activation, formats, capacity, update size,
Client2, argument failures, EOS/reset, HRTF parameter calls and competing stream
reservations with availability notifications. The packaged PowerShell collector
records both architectures and the supplied provider/endpoint settings. The
observer does not yet cover every matrix case or supported metadata commands.

The HRTF gain contract requires particular care: Microsoft's [Spatial Audio
example](https://learn.microsoft.com/en-us/windows/win32/coreaudio/render-spatial-sound-using-spatial-audio-objects)
uses apparent linear distance limits, whereas the related
[HrtfApoApi structure](https://learn.microsoft.com/en-us/windows/win32/api/hrtfapoapi/ns-hrtfapoapi-hrtfdistancedecay)
documents dB. The observation client records both inputs. Treating the related
APO contract as proven Spatial Audio behavior would be an assumption.

The current HRTF adapter follows the Spatial Audio sample's **linear** distance
limits and converts them to the renderer's explicit dB limits. Custom `SetGain`
is in dB and applies only to custom decay. This implementation choice is not an
observed Windows result. Its numerical directivity and room presets are local
rendering choices; no Microsoft/Dolby/DTS renderer equivalence is claimed.

The metadata declarations cover the documented interfaces, but declarations and
correct rejection are not metadata rendering. No format GUID is advertised until
its command interpreter and frame-accurate behavior are implemented and tested.
