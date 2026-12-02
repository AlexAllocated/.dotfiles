# Native Windows observations

Build `spatial-windows-reference` with the pinned Nix configuration. Extract its
`spatial-windows-reference.zip` on Windows; its executables are statically linked.
The bundle includes observer source, interface declarations, runtime notices and
file hashes. `spatial-windows-tests` also provides the local regression clients.
Use a Windows machine with a real spatial-enabled render endpoint. Select and
record the provider in Windows sound settings before running the observer.

From PowerShell in that directory:

```powershell
.\collect-reference.ps1 -SpatialProvider "Windows Sonic for Headphones" `
    -EndpointSettings "Describe the selected endpoint, format and spatial settings"
```

Substitute the provider actually selected. The collector creates a new results
directory, records binary hashes and supplied settings, and runs both observer
architectures with a timeout. Each JSON line is an observation, not an assertion
that the local Wine behavior is correct. Exit 77 means spatial features were
unavailable and does not satisfy the native reference requirement. The observer
identifies Wine explicitly; the collector marks those runs `not_native_windows`.

The probe records formats, capacity, timing, several lifecycle and invalid-value
cases, Client2, HRTF controls, unsupported metadata queries, and competing stream
reservations with availability notifications. It submits silence.
It does not change endpoint settings or install a
driver. Close other audio experiments before the reservation probe: it attempts
to reserve the endpoint's advertised dynamic-object capacity, then releases it.

Keep the provider settings with the results. Endpoint IDs can identify local
devices; retain the original privately and redact machine identifiers before
committing a report. These probes do not cover hot unplug, every error-ordering
case, proprietary metadata formats, gameplay or subjective listening.

`test-client` and `test-hrtf` assert our current implementation choices. Use
`observe` for native reference collection; do not call a local regression pass
a Windows conformance result.
