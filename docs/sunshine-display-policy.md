# Sunshine display policy

Tracer streams a virtual display at the resolution and frame rate requested by
the client. With the LG active, it extends the desktop without changing the LG's
resolution, refresh rate, or HDR. With the LG off, it is the sole display. Selection runs before
encoder initialization on both launch and reconnect. Reconnect after changing
the LG's power state; seamless switching during an existing stream is not promised.

## NixOS

`dotfiles.desktop.sunshine.mode = "adaptive"` follows the active desktop. Plasma
uses KWin's direct screencast protocol and PipeWire; Niri uses its Wayland capture
backend. Both encode on NVIDIA and retain the existing Sunshine identity,
certificates, and paired clients. The regular KMS/session modes remain available.

### Plasma

Plasma is Tracer's default. `sunshine-plasma-display-policy.py` starts a small
Wayland client that holds `Virtual-Moonlight` independently of each capture
stream. It creates no VNC server. Before encoder probing, the policy adds the
client's requested mode, applies 175% scaling, and places the output at the LG's
logical right edge or the origin when headless. It never changes the LG's mode,
HDR setting, or scale.

While streaming, Moonlight becomes the primary output and KWin focuses it so
the panel and new applications are available remotely. The policy restores the
surviving physical output order on disconnect. Existing game windows are not
forcibly relocated; use Plasma's window menu to move one to the streamed screen
when the LG is also on. Turning the LG off lets KWin move its windows to the
remaining display normally.

On disconnect, the policy removes the virtual display if the LG is available.
Otherwise it retains the last resolution so the desktop remains usable with the
LG off. Deferred cleanup removes it when the LG returns, unless another stream
has started. Restarting Sunshine does not shrink an existing headless desktop.

Stock KWin's virtual output and screencast path are SDR. Tracer enables the local
`dotfiles.compositors.plasmaHeadlessHdr` extension for `Virtual-Moonlight`: HDR/WCG
output configuration, a real BT.2020/PQ 10-bit render target, and matching
PipeWire format/color negotiation. The virtual profile uses a 203-nit reference
white and 1000-nit peak. Sunshine must receive that HDR signal before it reports
HDR to Moonlight. Ordinary SDR capture and physical output configuration remain
available; setting an HDR label alone is not a successful test.

The holder's installed desktop entry grants only its executable access to KWin's
restricted screencast protocol. The active desktop keeps KWin permission checks
enabled. Plasma uses its native shell, shortcuts, tray, authentication agent,
and screenshot tool; Niri shell and Steam-recovery helpers are session-scoped.

Capture negotiates its rendering path per receiver: HDR uses BT.2020/PQ 10-bit
frames, while SDR receives an SDR rendering. HDR composition uses a floating-point
intermediate and a final PQ conversion so translucent windows retain correct
brightness. The memory-buffer fallback also preserves 10-bit pixels.

Use matching HDR settings for simultaneous Moonlight clients. Sunshine shares
one capture between them; mixing HDR and SDR clients in one concurrent session
is still an upstream limitation. Separate connections and independent desktop
screen-sharing captures can select their own format.

### Niri

The optional Niri session retains the pinned upstream source and local virtual
output, input, and HDR extensions declared in `modules/nixos/compositors.nix` and
`lib/niri-hdr-source.nix`. `sunshine-display-policy.py` creates/resizes `Moonlight`
at 175% scaling with the same physical-display preservation and headless
retention policy.

After a resolution, scale, or position change, the Niri hook briefly moves the
virtual output one pixel and back to refresh Xwayland's geometry. Otherwise X11
applications can retain the old size and clamp clicks to its edges. An unchanged
reconnect does not repeat this refresh.

### GPU and session lifecycle

The adaptive launcher pins capture buffers to the NVIDIA render device,
discovered by kernel driver rather than a volatile device number. With no
physical monitor, automatic selection can choose the integrated GPU and produce
incompatible buffers or a black stream. This profile requires exactly one
NVIDIA render device and refuses an ambiguous configuration.

Tracer pins Niri's primary renderer to `/dev/dri/nvidia-render` and Plasma's DRM
backend to `/dev/dri/nvidia-card`; both udev aliases match the NVIDIA driver.
These choices take effect at the next graphical login.

Sunshine remains a system service. Adaptive capture waits for the current
Wayland session, selects its backend, and restarts when the compositor socket is
replaced. It does not capture the SDDM greeter. Applying a package does not replace
a running compositor: restart the graphical session to activate compositor
changes. See [desktop-switcher.md](desktop-switcher.md) for switching and recovery.

### Capture regression checks

`tests/runtime/plasma-headless-smoke.py` starts a private KWin, D-Bus, PipeWire,
and policy-only WirePlumber instance. Its native probe checks actual SDR/HDR
pixels, transparent overlays and orientation, as well as virtual-output lifetime,
resolution changes and disconnect retention. Its optional Sunshine probe uses
private state and a loopback port to check NVIDIA DMA-BUF capture and NVENC.
The test does not connect to the active desktop; provide package paths using its
`--help` arguments and retain evidence under registered scratch storage.

These isolated checks do not replace a live graphical handoff or Moonlight
visual check. Physical LG power-cycle behavior also needs the monitor available.

The local `niri-virtual-presentation-feedback.patch` reports presentation for
visible surfaces after a virtual-output capture finishes rendering. It covers
wlr screencopy, ext image-copy capture, and full-output PipeWire screencasts,
without adding another render pass or acknowledging hidden windows. This prevents
Chrome's 1.5-second fullscreen timeout on the streamed display. An uncaptured
virtual output has no presentation consumer and does not report presentation.

After building the Niri package, test its binary with
`python3 tests/test_niri_fullscreen.py --niri /path/to/built/niri`. The test needs
GPU-backed Chrome or Chromium, Node 22+, and grim on `PATH` (or explicit `--chrome`,
`--node`, and `--grim` paths). It starts a separate compositor and temporary browser
profile, captures the virtual output, and checks fullscreen persistence and hidden
window feedback. It never attaches to the running desktop. Use `--expect-exit` to
verify the unpatched failure; logs and results are retained in a temporary directory.

Client sizes are bounded to 320–7680 pixels wide, 240–4320 pixels high, and 10–240 Hz.
These are policy limits, not guarantees that the encoder/client supports every
combination.

### Moving running games

Keep WoW in **Windowed (Fullscreen)** at automatic/native resolution. The launcher
preserves that mode, and Niri's WoW rule opens the game fullscreen. Do not force
`GxMaximize=0`: that asks Wine for a normal window while Niri asks for fullscreen.
The shared Battle.net prefix remains at 96 DPI on both displays; changing its
global DPI during a running session causes inconsistent UI and input scaling.

With both outputs active, `Meta+Ctrl+Shift+Right` moves the focused column from
the LG to the iPad; `Meta+Ctrl+Shift+Left` moves it back. Battle.net and each game
are separate windows and can be moved independently. When the LG disappears,
Niri evacuates its workspaces, and the output-follow service restores the saved
workspaces when the LG returns.

The `xwayland-satellite-fractional-size.patch` rounds configured logical sizes
back to physical pixels. Before this fix, fullscreen on the 2732×2048 iPad at
175% became 2731×2047. A live WoW move then requested an exit from fullscreen
and recreated its window on the LG. The regression test covers LG → iPad → LG;
an isolated live X11 test verifies 3440×1440 → 2732×2048 → 3440×1440. Full game
handoff and LG power-cycle behavior still require verification with the patched
Xwayland session. Installing the package does not replace an already running
Xwayland-satellite process; activate it at the next graphical session start.

The Wine alias-repair helper described in [wine-display-sync.md](wine-display-sync.md)
remains necessary independently of this pixel-rounding correction.

## Windows

`output_name` selects the machine-local VDD identity and `preferred_output_name`
is cleared so an active LG does not override it. `ensure_active` enables the VDD
without making it primary or disabling the LG. The VDD uses Sunshine's automatic
resolution, refresh, and HDR handling and its existing disconnect restoration.

`configure-sunshine-virtual-display.ps1` rejects binaries without this option
before writing the Sunshine configuration. Deploy and verify the adaptive fork
before reconciling Windows; an older binary cannot implement the new policy.
The legacy `set-sunshine-display-session.ps1` entrypoint does not force a topology;
Sunshine owns activation and restoration.

Windows must be tested after booting Windows. Linux build/test results do not
verify Windows monitor detection or VDD behavior.
