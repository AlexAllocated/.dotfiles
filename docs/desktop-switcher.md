# Desktop switcher

`desktop-switch` moves between the configured Wayland desktops through the same
SDDM login dispatcher. Tracer defaults to stock Plasma for everyday use and gaming;
Niri + Noctalia remains available as the optional power workspace.

Save work before an immediate switch: it ends the entire graphical login,
including games and desktop applications. The switcher never reboots the machine.

## Common commands

```console
desktop-switch --list
desktop-switch --status
desktop-switch plasma
desktop-switch niri
desktop-switch --restart
```

The `niri` short name selects Niri + Noctalia. All explicit targets remain available:

- `plasma`: stock Plasma on Wayland
- `niri-noctalia`: Niri + Noctalia (`niri`)
- `niri-dms`: Niri + DMS (`dms`)
- `mango-noctalia`: Mango + Noctalia (`mango`)

Plasma starts its own shell, global shortcuts, authentication agent, and KDE
portals. Niri's extra Alt aliases remain part of Niri's configuration and do not
become Plasma shortcuts.

Both desktops use the existing GNOME keyring for application credentials. Plasma
also routes the Secret portal to that keyring; its remaining portals stay with KDE.

Tracer logs into the selected desktop automatically after boot. Plasma shares the
workstation's idle policy: no automatic locking, display dimming, display shutdown,
or suspend. Manual locking and the other Plasma power and brightness controls remain
available.

Use `desktop-switch --restart` to restart the current desktop, or use
`desktop-switch --next TARGET` to remember a choice without ending the current
session. The latter takes effect at the next login or boot.

The declarative `dotfiles.compositors.defaultTarget` selects the desktop when no
valid saved choice exists. An explicit choice is persistent: after using Niri,
run `desktop-switch plasma` to return to Plasma and keep it selected for later
logins. Changing the declarative default does not overwrite an existing explicit
choice; use `desktop-switch --next plasma` once when migrating an existing setup.

## Remote behavior and recovery

An immediate switch records the target and asks the graphical dispatcher to
exit cleanly. SDDM automatically logs Alex back in through a fresh dispatcher.
Moonlight may freeze or disconnect during the handoff; reconnect to the same
Sunshine host once the next desktop is ready. Desktop availability does not by
itself prove headless capture or HDR support; those depend on the selected
session's Sunshine capture path and must be verified separately.

Before returning to SDDM, the dispatcher exits Alex's lingering per-user
systemd manager. The next login therefore starts a fresh user manager and DBus
activation environment rather than carrying compositor sockets or failed
desktop services across the boundary. Sunshine and the recovery web terminal
are system services; the new launcher waits for Sunshine's previous seat session
to release display resources before starting its compositor.

Adaptive Sunshine follows both the Wayland socket and the current user-manager
invocation. A stale socket left behind by the previous desktop cannot keep its
capture process alive across a login change. The launcher gives its own Sunshine
child five seconds to exit, then kills that child if shutdown is stuck waiting for
the previous session's audio or display services.

The dispatcher falls back to Niri + Noctalia after three short launches of the
same other target within two minutes. A desktop that stays alive for 90 seconds
is considered stable and its failure history is cleared.

If a graphical handoff fails, use the recovery web terminal or a local console:

```console
desktop-switch --next niri
desktop-switch --status
```

Then restart the graphical login from the local console. If the current login
predates the dispatcher, immediate switching is refused and `--next` still saves
the selection for a fresh dispatcher session. No reboot is performed automatically.
