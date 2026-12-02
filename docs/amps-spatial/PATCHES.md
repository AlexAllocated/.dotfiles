# Local patch ledger

Upstream submission belongs to Alex after review. No Wine or Valve submission
has been made. None of these changes is recorded as accepted upstream.

| Local component                                  | Purpose                                                                                       | Dependency                                        | Upstream status                                            | Merged commit / first release |
| ------------------------------------------------ | --------------------------------------------------------------------------------------------- | ------------------------------------------------- | ---------------------------------------------------------- | ----------------------------- |
| `wine/0001-spatial-objects.patch`                | Static/dynamic objects, buffer lifecycle and independent conventional/headphone rendering     | Portable renderer and prepared KEMAR coefficients | Local implementation                                       | —                             |
| `wine/0002-spatial-client2.patch`                | Client2 activation, category queries, stream options and packed SDK layout                    | Basic spatial objects                             | Local implementation                                       | —                             |
| `wine/0003-spatial-transport.patch`              | Optional Unix-side scene export and per-stream Pulse identity                                 | Basic spatial objects; bounded transport          | Local implementation                                       | —                             |
| `wine/0004-spatial-stream-teardown.patch`        | Release pending buffers without retaining a stream reference cycle; silence abandoned updates | Object lifecycle changes                          | Local regression correction                                | —                             |
| `wine/0005-spatial-hrtf.patch`                   | Packed HRTF ABI, shared COM lifecycle, intrinsic source controls and documented defaults      | Renderer emitter model; native validation pending | Local 32/64-bit regression passes                          | —                             |
| `wine/0006-spatial-reconnect.patch`              | Asynchronous optional export, stable identity, fresh epochs on reset/restart/overflow         | Version 3 transport and export worker             | Local Steam runtime recovery passes                        | —                             |
| `wine/0007-spatial-format-negotiation.patch`     | Metadata ABI and explicit unsupported-format/stream negotiation                               | No metadata interpreter advertised                | Local implementation; metadata contracts remain incomplete | —                             |
| `wine/0008-spatial-conventional-reference.patch` | Preserve the eight-channel conventional source when exporting from a stereo endpoint          | Optional scene export                             | Local 32/64-bit Proton regression passes                   | —                             |
| `wine/0009-spatial-clock-services.patch`         | Forward documented clocks and stream volume with independent service references               | Underlying Wine audio client                      | Local implementation; native observations pending          | —                             |
| `proton/wine.patch`                              | Combined adaptation to the pinned Valve Wine tree, including upstream format-query removal    | All local Wine changes and portable assets        | Local Proton build                                         | —                             |
| Native receiver and AMPS changes                 | Measured listening substitution, raw capture branches, controls and tracking                  | Optional Wine export                              | AMPS / reusable component ownership                        | —                             |
| `wine/spatialaudiohrtf.idl` and `wine/observe.c` | Packed public HRTF ABI and native behavior observation                                        | Windows SDK or generated Wine headers             | Native observation client; HRTF implemented in patch 0005  | —                             |

Wine base: `7b3fff76fa5178f6ce0141b2c776afa2a822f101`.
Proton base: `5b89db940e0ebe3a137a6009a3589232fe084c09`.
Valve Wine base: `dc26e61847081a1b5cb0733dc30feba6ee575482`.
Exact SDK and recursive submodule pins live beside the Proton build script.

The patch files are only the compatibility changes. A complete build also
requires the portable C assets copied by the Wine derivation or Proton build
script and the attributed, pinned SOFA coefficients. Do not submit the patch
files alone as a self-contained upstream series.

Before an eventual submission, split tests and implementation into reviewable
commits, fold local regression corrections into the appropriate implementation
revision, and preserve provenance. Native Windows results remain a separate
requirement; local regression expectations must not be presented as observed
Windows behavior. The research dossier records relevant accepted, superseded
and declined approaches.

Remove a carried change only after the packaged upstream revision contains the
merged implementation and passes the same acceptance tests. A closed review or
a successful local build is not evidence of an upstream merge.
