# Gameplay evidence to collect

No real-game dynamic-object gate has passed in this branch. Start with Hogwarts,
then Halo and Jedi Survivor as available. Cyberpunk is a separate static-bed
case. Use the reviewed complete custom Proton tool and copied test prefixes;
keep the stock tool and original prefixes available.

For each run, retain the game build, Proton build manifest, copied-prefix setup,
audio settings, selected spatial mode, gameplay location and recording times.
The title screen or an interface GUID in a binary is not the required evidence.

## Record actual submitted objects

Create a private directory accessible inside the game's Steam runtime. Start
`spatial-scene capture SOCKET FILE SECONDS` before launching the game and set
`WINE_SPATIAL_SOCKET` to the same absolute socket path in its launch environment.
The containing directory must belong to the user and have mode 0700. The
recorder refuses to overwrite a file.

This diagnostic recorder takes the receiver's place for that socket; it records
the scene while Wine continues its conventional output. It does not measure
the AMPS headphone path. A separate listening run is still required.

During actual gameplay, record the Pulse stream's `wine.spatial.stream` property
and its application identity. Match that value to the identities in the scene
summary. Do not attribute every connection to the game by process name alone.

Run `spatial-scene inspect FILE` after recording. Retain the summary with the
scene and run description. A positive `moving_dynamic_pcm_updates` count shows
that a dynamic object changed position and supplied nonzero PCM in the same
update. Inspect the sequence and reproduce it in a known gameplay scene before
calling the game verified. This count does not prove audible output: source
gain, intrinsic rendering controls and routing also matter.

An empty summary, static beds alone, silent movement or startup-only activity
does not satisfy the moving-object gameplay gate. Generation changes and frame
gaps must be investigated, not removed from the evidence. The inspector does
not count apparent motion across a gap or a new generation.

## Listening acceptance remains separate

After the full desktop configuration is reconciled, verify the same scene
through AMPS: one listening contribution per stream, unchanged conventional
capture, direction and elevation, Quest/ALVR recenter and tracking loss,
head-relative overrides, receiver/device recovery and communications bypass.
Record ALVR transport latency separately from local rendering latency.

The required two-hour loaded run includes game, capture and communications.
Report callback deadlines, underruns, actual object counts and subjective
direction/tracking results. The isolated synthetic benchmark and scene summary
do not substitute for that acceptance run.
