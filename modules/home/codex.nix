{
  config,
  lib,
  pkgs,
  toolPkgs ? pkgs,
  ...
}:
let
  cfg = config.dotfiles;
  toolsets = import ../../lib/toolsets.nix { inherit lib pkgs toolPkgs; };
  codexPackage = import ../../packages/codex.nix { inherit lib pkgs; };
  wslCodexHome = "${config.home.homeDirectory}/.codex";
  desktopCodex = pkgs.writeShellApplication {
    name = "codex";
    runtimeInputs = [ pkgs.systemd ];
    text = ''
      # Durable tmux panes outlive compositor sessions. Text paste is handled
      # by the terminal, but Codex reads image data from the compositor's
      # clipboard itself, so refresh the display sockets before it starts.
      if [[ -n "''${TMUX:-}" ]]; then
        unset WAYLAND_DISPLAY DISPLAY XAUTHORITY
        while IFS= read -r entry; do
          case "$entry" in
            WAYLAND_DISPLAY=* | DISPLAY=* | XAUTHORITY=* | XDG_RUNTIME_DIR=* | DBUS_SESSION_BUS_ADDRESS=*)
              export "''${entry?}"
              ;;
          esac
        done < <(systemctl --user show-environment 2>/dev/null || true)

        if [[ -n "''${WAYLAND_DISPLAY:-}" && ! -S "''${XDG_RUNTIME_DIR:-/run/user/$UID}/$WAYLAND_DISPLAY" ]]; then
          unset WAYLAND_DISPLAY
        fi
      fi

      exec ${codexPackage}/bin/codex "$@"
    '';
  };
  wslCodex = pkgs.writeShellScriptBin "codex" ''
    export CODEX_HOME="${wslCodexHome}"
    export CODEX_SQLITE_HOME="${config.home.homeDirectory}/.codex/sqlite"
    exec ${codexPackage}/bin/codex "$@"
  '';
in
{
  imports = [ ./core.nix ];

  config = {
    home.packages =
      if cfg.profile == "nixos-desktop" then
        [
          desktopCodex
          (import ../../packages/chatgpt-desktop.nix { inherit lib pkgs; })
          pkgs.bun
          pkgs.nodejs
        ]
      else if cfg.isWsl then
        [
          wslCodex
          pkgs.bun
          pkgs.nodejs
        ]
      else
        toolsets.agent;

    # Keep the desktop app's URI registration in the managed MIME file. The
    # package also avoids rewriting an already-correct registration at startup.
    xdg.mimeApps = lib.mkIf (cfg.profile == "nixos-desktop") {
      associations.added."x-scheme-handler/codex" = [ "chatgpt.desktop" ];
      defaultApplications."x-scheme-handler/codex" = [ "chatgpt.desktop" ];
    };

    home.sessionVariables = lib.mkMerge [
      (lib.optionalAttrs (cfg.isWsl || cfg.profile == "nixos-desktop") {
        # The optional Linux CLI keeps private Linux state. Windows Desktop owns
        # its own configuration, authentication, SQLite, and transcripts.
        CODEX_SQLITE_HOME = "${config.home.homeDirectory}/.codex/sqlite";
      })
      (lib.optionalAttrs cfg.isWsl {
        # SSH logins do not inherit Windows' appended PATH, so discovery via
        # powershell.exe is not reliable there. The first-class WSL profile
        # keeps its own home and never opens the Windows conversation store.
        CODEX_HOME = wslCodexHome;
      })
    ];
  };
}
