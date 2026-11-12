# Keyboard and mouse sharing

Lan Mouse was removed from Tracer at the user's request. Its NixOS package,
graphical-session services, tray helper, and UDP 4242 firewall opening are no
longer configured. Existing machine-local configuration and TLS identity in
`~/.config/lan-mouse/` are preserved for a possible future reinstall.

## macOS peer

The host-native `macos-managed` profile still installs the architecture-matched
**Lan Mouse v0.11.0** app from the project's official release, verifies its
published checksum and bundle metadata, removes only the app's downloaded
quarantine attribute, and registers a per-user login item. Apply it with:

```sh
dotctl apply macos-managed
```

On first setup, allow the requesting terminal to control System Events so it
can add the login item. macOS must also grant Lan Mouse Accessibility
permission and, when requested, Input Monitoring and Local Network access.
These permissions are never bypassed by the profile. When the desktop first
connects, compare and authorize its displayed TLS fingerprint in the Mac's Lan
Mouse menu. The Mac does not need an outgoing client entry unless it should
also control the desktop.

Tracer no longer runs a Lan Mouse peer. The Mac installation and its
machine-local configuration remain independent of the NixOS removal.
