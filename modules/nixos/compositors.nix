{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.dotfiles.compositors;
  mangoPackage = import ../../lib/mango-package.nix { inherit inputs pkgs; };
  niriUpstreamSource = pkgs.fetchFromGitHub {
    owner = "niri-wm";
    repo = "niri";
    rev = "90d5c1bf7381a81c953cb8b3f26c5ddcaa3f48cb";
    hash = "sha256-yyY6yKRasttZ8GKTqfyDGdlWtqHPVE19ZMrJ5dmHGnY=";
  };
  niriHdrSource = import ../../lib/niri-hdr-source.nix {
    inherit pkgs;
    upstream = niriUpstreamSource;
  };
  niriPackage = pkgs.niri.overrideAttrs (oldAttrs: {
    src =
      if config.dotfiles.desktop.sunshine.mode == "adaptive" then
        if cfg.experimentalHdr then niriHdrSource else niriUpstreamSource
      else
        oldAttrs.src;
    cargoDeps =
      if config.dotfiles.desktop.sunshine.mode == "adaptive" then
        pkgs.rustPlatform.fetchCargoVendor {
          src = niriPackage.src;
          hash =
            if cfg.experimentalHdr then
              "sha256-nQcH1mLDxxiFbQoMAEs24GXBOl+Opp117NJEmqML0yI="
            else
              "sha256-rLVTigIUf8rxn25bVdjVyOqPPjBq8KpKINoXQ/gFYxI=";
        }
      else
        oldAttrs.cargoDeps;
    patches =
      (oldAttrs.patches or [ ])
      ++ lib.optionals (config.dotfiles.desktop.sunshine.mode == "adaptive" && !cfg.experimentalHdr) [
        # Port the virtual-output fork and all five local behavior fixes onto
        # current upstream. Keep the original patches below for legacy targets.
        ../../patches/niri-adaptive-upstream.patch
      ]
      ++ lib.optionals (config.dotfiles.desktop.sunshine.mode != "adaptive") [
        (pkgs.fetchurl {
          url = "https://github.com/niri-wm/niri/compare/dd1c3bcb9f1ef416df33ffa22d1d9bcee1398e7d...2ab59b90d55afbbe362a63e2a061afe4b524d8c4.diff";
          hash = "sha256-gkQnj931BC5/ttf81UVYOi0VRQvXzJN3CA8osUA7iXU=";
        })
      ]
      ++ lib.optionals (config.dotfiles.desktop.sunshine.mode != "adaptive") [
        ../../patches/niri-window-rule-open-animation.patch
        ../../patches/niri-floating-above-fullscreen.patch
        ../../patches/niri-window-rule-ignore-pointer.patch
      ]
      ++ lib.optionals (config.dotfiles.desktop.sunshine.mode == "adaptive") [
        # Confine to the game's input region without making overlays barriers.
        ../../patches/niri-pointer-confinement-overlays.patch
        # Let the user disable visible-cursor confinement independently of
        # intentional pointer locks used for camera movement.
        ../../patches/niri-disable-pointer-confinement.patch
      ];
    postCheck =
      (oldAttrs.postCheck or "")
      + lib.optionalString (config.dotfiles.desktop.sunshine.mode == "adaptive") ''
        export __EGL_VENDOR_LIBRARY_FILENAMES=${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json
        export LIBGL_ALWAYS_SOFTWARE=1
        cargo test --offline --release --no-default-features --features dbus,xdp-gnome-screencast,systemd --lib tests::renderer_cleanup:: -- --test-threads=1
        cargo test --offline --release --no-default-features --features dbus,xdp-gnome-screencast,systemd --lib floating_above_fullscreen_visibility_and_input
        cargo test --offline --release --no-default-features --features dbus,xdp-gnome-screencast,systemd --lib ignore_pointer_floating_window_passes_input_to_window_below
        cargo test --offline --release --no-default-features --features dbus,xdp-gnome-screencast,systemd --lib tests::pointer_constraints:: -- --test-threads=1
        cargo test --offline --release -p niri-config
      ''
      + lib.optionalString cfg.experimentalHdr ''
        cargo test --offline --release --no-default-features --features dbus,xdp-gnome-screencast,systemd --lib tests::hdr_capture:: -- --test-threads=1
        cargo test --offline --release --no-default-features --features dbus,xdp-gnome-screencast,systemd --lib tests::color_management:: -- --test-threads=2
      '';
  });
  systemctl = lib.getExe' pkgs.systemd "systemctl";
  loginctl = lib.getExe' pkgs.systemd "loginctl";
  niriPortalReady = pkgs.writeShellScript "dotfiles-niri-portal-ready" ''
    # The portal broker chooses its exported interfaces only at startup. Make
    # sure Niri's GNOME backend is already available, then refresh the broker
    # after every new Niri graphical session.
    exec ${systemctl} --user restart xdg-desktop-portal.service
  '';

  mkDesktopLauncher =
    {
      id,
      shell,
      desktopNames,
      command,
      ...
    }:
    pkgs.writeShellScript "start-${id}" ''
      export DOTFILES_DESKTOP_SHELL=${lib.escapeShellArg shell}
      export PATH="/run/wrappers/bin:/run/current-system/sw/bin:$PATH"

      # A compositor can exit before cleaning its socket variables. Clear
      # the previous session before starting any desktop, including Plasma.
      clear_session_state() {
        ${systemctl} --user stop \
          dotfiles-desktop-shell.service \
          dotfiles-compositor-polkit.service \
          mango-session.target \
          graphical-session.target \
          graphical-session-pre.target >/dev/null 2>&1 || true
        ${systemctl} --user unset-environment \
          DOTFILES_DESKTOP_SHELL \
          NIRI_SOCKET \
          MANGO_INSTANCE_SIGNATURE \
          KWIN_DRM_DEVICES \
          KWIN_DOTFILES_HDR_OUTPUT \
          WAYLAND_DISPLAY \
          DISPLAY \
          XDG_CURRENT_DESKTOP \
          XDG_SESSION_TYPE \
          XDG_SESSION_DESKTOP >/dev/null 2>&1 || true
      }

      clear_session_state
      unset NIRI_SOCKET MANGO_INSTANCE_SIGNATURE KWIN_DRM_DEVICES KWIN_DOTFILES_HDR_OUTPUT WAYLAND_DISPLAY DISPLAY
      export XDG_CURRENT_DESKTOP=${lib.escapeShellArg (lib.replaceStrings [ ";" ] [ ":" ] desktopNames)}
      export XDG_SESSION_TYPE=wayland
      export XDG_SESSION_DESKTOP=${lib.escapeShellArg id}
      ${lib.optionalString (shell == "plasma" && cfg.plasmaDrmDevice != null) ''
        export KWIN_DRM_DEVICES=${lib.escapeShellArg cfg.plasmaDrmDevice}
        ${systemctl} --user set-environment KWIN_DRM_DEVICES="$KWIN_DRM_DEVICES"
      ''}
      ${lib.optionalString (shell == "plasma" && cfg.plasmaHeadlessHdr) ''
        export KWIN_DOTFILES_HDR_OUTPUT=Virtual-Moonlight
        ${systemctl} --user set-environment KWIN_DOTFILES_HDR_OUTPUT="$KWIN_DOTFILES_HDR_OUTPUT"
      ''}

      ${lib.optionalString (lib.attrByPath [ "dotfiles" "keyringUnlock" "enable" ] false config) ''
        # Unlock before Niri/shell startup can create an authentication prompt.
        # This is synchronous and reruns against the fresh bus at every login.
        ${lib.optionalString (lib.attrByPath [ "dotfiles" "chatgptService" "enable" ] false config) ''
          # The system supervisor survives user-manager replacement. Quiesce
          # its old client so it cannot request a keyring prompt during handoff.
          /run/wrappers/bin/sudo -n ${systemctl} stop chatgpt-desktop.service
        ''}
        if ! /run/wrappers/bin/sudo -n ${systemctl} restart tracer-keyring-unlock.service; then
          printf 'Automatic keyring unlock failed; starting the desktop for manual recovery.\n' >&2
        fi
        ${lib.optionalString (lib.attrByPath [ "dotfiles" "chatgptService" "enable" ] false config) ''
          /run/wrappers/bin/sudo -n ${systemctl} start chatgpt-desktop.service
        ''}
      ''}

      ${systemctl} --user set-environment \
        DOTFILES_DESKTOP_SHELL=${lib.escapeShellArg shell} \
        XDG_CURRENT_DESKTOP="$XDG_CURRENT_DESKTOP" \
        XDG_SESSION_TYPE="$XDG_SESSION_TYPE" \
        XDG_SESSION_DESKTOP="$XDG_SESSION_DESKTOP"

      # Persistent Sunshine belongs to the preceding seat session until its
      # KMS wrapper notices the logind handoff and exits. Starting the next
      # compositor during that short overlap can leave it permanently
      # headless with EBUSY. Nudge the old, same-user wrapper and wait for
      # systemd to replace it before the compositor opens DRM.
      sunshine_session_file=/run/sunshine/seat-session
      current_seat_session="$(${loginctl} show-seat seat0 --property ActiveSession --value 2>/dev/null || true)"
      recorded_sunshine_session=""
      if [[ -r "$sunshine_session_file" ]]; then
        recorded_sunshine_session="$(<"$sunshine_session_file")"
      fi
      if [[ -n "$current_seat_session" \
        && -n "$recorded_sunshine_session" \
        && "$current_seat_session" != "$recorded_sunshine_session" ]]; then
        old_sunshine_pid="$(${systemctl} show sunshine.service --property MainPID --value 2>/dev/null || true)"
        if [[ "$old_sunshine_pid" =~ ^[1-9][0-9]*$ ]] \
          && kill -0 "$old_sunshine_pid" 2>/dev/null; then
          printf 'Waiting for Sunshine from seat session %s before starting %s.\n' \
            "$recorded_sunshine_session" ${lib.escapeShellArg id}
          kill -TERM "$old_sunshine_pid" 2>/dev/null || true
          for _attempt in {1..300}; do
            running_sunshine_pid="$(${systemctl} show sunshine.service --property MainPID --value 2>/dev/null || true)"
            if [[ "$running_sunshine_pid" != "$old_sunshine_pid" ]]; then
              break
            fi
            sleep 0.05
          done
          running_sunshine_pid="$(${systemctl} show sunshine.service --property MainPID --value 2>/dev/null || true)"
          if [[ "$running_sunshine_pid" == "$old_sunshine_pid" ]]; then
            printf 'Sunshine did not release DRM within fifteen seconds; refusing to start a headless compositor.\n' >&2
            exit 75
          fi
        fi
      fi

      compositor_pid=""
      cleanup() {
        if [[ "$compositor_pid" =~ ^[0-9]+$ ]] \
          && kill -0 "$compositor_pid" 2>/dev/null; then
          kill -TERM "$compositor_pid" 2>/dev/null || true
          wait "$compositor_pid" 2>/dev/null || true
        fi
        clear_session_state
      }

      terminate_compositor() {
        # Bash defers a TERM trap while it waits for a foreground process.
        # Supervise the compositor in the background so desktop-switch can
        # forward the handoff request instead of deadlocking in this wrapper.
        trap - HUP INT TERM
        if [[ "$compositor_pid" =~ ^[0-9]+$ ]] \
          && kill -0 "$compositor_pid" 2>/dev/null; then
          kill -TERM "$compositor_pid" 2>/dev/null || true
          for _attempt in {1..100}; do
            kill -0 "$compositor_pid" 2>/dev/null || break
            sleep 0.05
          done
          if kill -0 "$compositor_pid" 2>/dev/null; then
            kill -KILL "$compositor_pid" 2>/dev/null || true
          fi
          wait "$compositor_pid" 2>/dev/null || true
        fi
        exit 143
      }

      trap cleanup EXIT
      trap terminate_compositor HUP INT TERM

      ${command} &
      compositor_pid=$!
      wait "$compositor_pid"
    '';

  mkDesktopSession =
    spec:
    let
      launcher = mkDesktopLauncher spec;
    in
    pkgs.writeTextFile {
      name = "${spec.id}-wayland-session";
      destination = "/share/wayland-sessions/${spec.id}.desktop";
      text = ''
        [Desktop Entry]
        Name=${spec.name}
        Comment=Wayland session managed by Alex's dotfiles
        Exec=${launcher}
        TryExec=${launcher}
        DesktopNames=${spec.desktopNames}
        Type=Application
      '';
      derivationArgs.passthru.providedSessions = [ spec.id ];
    };

  niriCommand = "/run/current-system/sw/bin/niri-session";
  mangoCommand = "/run/current-system/sw/bin/mango";
  plasmaCommand = "${pkgs.kdePackages.plasma-workspace}/libexec/plasma-dbus-run-session-if-needed ${pkgs.kdePackages.plasma-workspace}/bin/startplasma-wayland";

  desktopSessionSpecs = [
    {
      id = "plasma";
      name = "Plasma (Wayland)";
      desktopNames = "KDE";
      shell = "plasma";
      command = plasmaCommand;
    }
    {
      id = "niri-dms";
      name = "Niri + DMS";
      desktopNames = "niri";
      shell = "dms";
      command = niriCommand;
    }
    {
      id = "niri-noctalia";
      name = "Niri + Noctalia";
      desktopNames = "niri";
      shell = "noctalia";
      command = niriCommand;
    }
    {
      id = "mango-noctalia";
      name = "Mango + Noctalia";
      desktopNames = "mango;wlroots";
      shell = "noctalia";
      command = mangoCommand;
    }
  ];
  desktopSessions = map mkDesktopSession desktopSessionSpecs;
  desktopLaunchers = builtins.listToAttrs (
    map (spec: lib.nameValuePair spec.id (mkDesktopLauncher spec)) desktopSessionSpecs
  );

  desktopTargets = {
    plasma = {
      label = "Plasma (Wayland)";
      command = desktopLaunchers.plasma;
    };
    niri-noctalia = {
      label = "Niri + Noctalia";
      command = desktopLaunchers.niri-noctalia;
    };
    niri-dms = {
      label = "Niri + DMS";
      command = desktopLaunchers.niri-dms;
    };
    mango-noctalia = {
      label = "Mango + Noctalia";
      command = desktopLaunchers.mango-noctalia;
    };
  };
  desktopTargetOrder = [
    "plasma"
    "niri-noctalia"
    "mango-noctalia"
    "niri-dms"
  ];
  desktopTargetHelp = lib.concatMapStringsSep "\n" (
    target: "  ${target}\t${desktopTargets.${target}.label}"
  ) desktopTargetOrder;
  desktopTargetCase = lib.concatMapStringsSep "\n" (target: ''
    ${target})
      exec ${desktopTargets.${target}.command}
      ;;
  '') desktopTargetOrder;

  desktopSessionDispatcher = pkgs.writeShellApplication {
    name = "dotfiles-desktop-session";
    runtimeInputs = [
      pkgs.coreutils
      pkgs.gawk
      pkgs.gnused
      pkgs.systemd
    ];
    text = ''
      state_root="''${XDG_STATE_HOME:-$HOME/.local/state}/dotfiles/desktop-switcher"
      selection_file="$state_root/selected"
      history_file="$state_root/launch-history"
      token_file="$state_root/current-launch"
      dispatcher_pid_file="$state_root/dispatcher-pid"
      switch_request_file="$state_root/switch-request"
      fallback_reason="$state_root/fallback-reason"
      mkdir -p "$state_root"
      rm -f "$switch_request_file"

      target=${lib.escapeShellArg cfg.defaultTarget}
      if [[ -r "$selection_file" ]]; then
        target="$(<"$selection_file")"
      fi
      case "$target" in
        ${lib.concatStringsSep " | " desktopTargetOrder}) ;;
        *)
          printf 'Ignoring invalid desktop target %q; using the configured default %s.\n' \
            "$target" ${lib.escapeShellArg cfg.defaultTarget} >&2
          target=${lib.escapeShellArg cfg.defaultTarget}
          ;;
      esac

      now="$(date +%s)"
      recent_history="$(mktemp "$state_root/.launch-history.XXXXXX")"
      if [[ -r "$history_file" ]]; then
        awk -v cutoff="$((now - 120))" '$1 >= cutoff' "$history_file" >"$recent_history"
      fi
      mv -f "$recent_history" "$history_file"
      failures="$(awk -v target="$target" '$2 == target { count++ } END { print count + 0 }' "$history_file")"

      if ((failures >= 3)) && [[ "$target" != niri-noctalia ]]; then
        failed_target="$target"
        target=niri-noctalia
        printf '%s\n' "$target" >"$selection_file.tmp"
        mv -f "$selection_file.tmp" "$selection_file"
        printf '%s: %s failed three times within 120 seconds; selected Niri + Noctalia.\n' \
          "$(date --iso-8601=seconds)" "$failed_target" >"$fallback_reason"
        : >"$history_file"
      fi

      token="$now-$$-$target"
      printf '%s\n' "$token" >"$token_file"
      printf '%s %s\n' "$now" "$target" >>"$history_file"
      export DOTFILES_DESKTOP_TARGET="$target"
      systemctl --user set-environment DOTFILES_DESKTOP_TARGET="$target"

      clear_stable_history() {
        sleep 90
        if [[ -r "$token_file" && "$(<"$token_file")" == "$token" ]]; then
          : >"$history_file"
          rm -f "$fallback_reason"
        fi
      }
      clear_stable_history &
      stability_pid=$!

      start_target() {
        case "$target" in
          ${desktopTargetCase}
        esac
      }
      start_target &
      desktop_pid=$!
      printf '%s\n' "$$" >"$dispatcher_pid_file.tmp"
      mv -f "$dispatcher_pid_file.tmp" "$dispatcher_pid_file"

      switch_requested=0

      # ShellCheck does not recognize invocation through the USR1 trap.
      # shellcheck disable=SC2329
      request_switch() {
        switch_requested=1
        kill -TERM "$desktop_pid" 2>/dev/null || true
      }

      recycle_user_manager() {
        manager_unit="user@$(id -u).service"
        manager_pid="$(systemctl show "$manager_unit" --property MainPID --value 2>/dev/null || true)"
        [[ "$manager_pid" =~ ^[0-9]+$ && "$manager_pid" != 0 ]] || manager_pid=""

        # SDDM relogs immediately, while this account intentionally lingers so
        # user services survive ordinary logouts. Stop the old manager before
        # returning to SDDM so the next desktop cannot inherit stale display,
        # compositor, DBus activation, or failed-unit state from the last one.
        systemctl --user exit >/dev/null 2>&1 || true

        for ((attempt = 0; attempt < 100; attempt++)); do
          manager_state="$(systemctl is-active "$manager_unit" 2>/dev/null || true)"
          [[ "$manager_state" == inactive || "$manager_state" == failed ]] && return
          sleep 0.05
        done

        # Electron applications can consume the full 90-second stop timeout.
        # A new SDDM session must not reuse a manager that is already shutting
        # down, so finish the old manager after a short graceful window.
        if [[ -n "$manager_pid" && -d "/proc/$manager_pid" ]]; then
          kill -KILL "$manager_pid" 2>/dev/null || true
        fi
        for ((attempt = 0; attempt < 200; attempt++)); do
          manager_state="$(systemctl is-active "$manager_unit" 2>/dev/null || true)"
          [[ "$manager_state" == inactive || "$manager_state" == failed ]] && return
          sleep 0.05
        done

        printf 'Timed out waiting for %s to stop; delaying SDDM relogin was unsuccessful.\n' \
          "$manager_unit" >&2
      }

      # ShellCheck does not recognize invocation through the EXIT trap.
      # shellcheck disable=SC2329
      cleanup() {
        kill "$stability_pid" "$desktop_pid" 2>/dev/null || true
        wait "$stability_pid" "$desktop_pid" 2>/dev/null || true
        if [[ -r "$dispatcher_pid_file" && "$(<"$dispatcher_pid_file")" == "$$" ]]; then
          rm -f "$dispatcher_pid_file"
        fi
        rm -f "$switch_request_file"
      }
      trap cleanup EXIT
      trap 'exit 143' HUP INT TERM
      trap request_switch USR1

      set +e
      wait "$desktop_pid"
      status=$?
      set -e
      recycle_user_manager
      if ((status != 0 && !switch_requested)); then
        printf 'Desktop %s exited with status %s; returning success so SDDM can apply recovery policy.\n' \
          "$target" "$status" >&2
      fi
      # SDDM only honors Relogin after a successful session helper exit. The
      # launch history above decides when rapid failures must fall back to
      # Niri + Noctalia, so always return success after the desktop has ended.
      exit 0
    '';
  };

  desktopDispatcherSession = pkgs.writeTextFile {
    name = "dotfiles-desktop-wayland-session";
    destination = "/share/wayland-sessions/dotfiles-desktop.desktop";
    text = ''
      [Desktop Entry]
      Name=Dotfiles Desktop Switcher
      Comment=Launch the persistent desktop choice with automatic Niri + Noctalia recovery
      Exec=${lib.getExe desktopSessionDispatcher}
      TryExec=${lib.getExe desktopSessionDispatcher}
      DesktopNames=dotfiles-desktop
      Type=Application
    '';
    derivationArgs.passthru.providedSessions = [ "dotfiles-desktop" ];
  };

  desktopSwitch = pkgs.writeShellApplication {
    name = "desktop-switch";
    runtimeInputs = [
      pkgs.coreutils
      pkgs.gawk
      pkgs.gnugrep
      pkgs.gnused
      pkgs.systemd
    ];
    text = ''
      state_root="''${XDG_STATE_HOME:-$HOME/.local/state}/dotfiles/desktop-switcher"
      selection_file="$state_root/selected"
      history_file="$state_root/launch-history"
      dispatcher_pid_file="$state_root/dispatcher-pid"
      switch_request_file="$state_root/switch-request"
      fallback_reason="$state_root/fallback-reason"

      usage() {
        cat <<'EOF'
      Usage:
        desktop-switch TARGET       switch immediately
        desktop-switch --next TARGET
                                    select TARGET without ending this session
        desktop-switch --restart    restart the current desktop
        desktop-switch --status     show current and selected desktops
        desktop-switch --list       list targets

      Targets:
      ${desktopTargetHelp}

      Short aliases: niri (Noctalia), dms (Niri), mango (Noctalia)

      Switching ends the current graphical login. Save application work first.
      Sunshine remains running; Moonlight may need one reconnect during handoff.
      EOF
      }

      canonicalize() {
        case "$1" in
          niri) printf '%s\n' niri-noctalia ;;
          dms) printf '%s\n' niri-dms ;;
          mango) printf '%s\n' mango-noctalia ;;
          ${lib.concatStringsSep " | " desktopTargetOrder}) printf '%s\n' "$1" ;;
          *) return 1 ;;
        esac
      }

      selected=${lib.escapeShellArg cfg.defaultTarget}
      [[ ! -r "$selection_file" ]] || selected="$(<"$selection_file")"
      case "$selected" in
        ${lib.concatStringsSep " | " desktopTargetOrder}) ;;
        *) selected=${lib.escapeShellArg cfg.defaultTarget} ;;
      esac
      current="''${DOTFILES_DESKTOP_TARGET:-}"
      if [[ -z "$current" ]]; then
        current="$(systemctl --user show-environment \
          | sed -n 's/^DOTFILES_DESKTOP_TARGET=//p' \
          | head -n 1)"
      fi

      action="''${1:---list}"
      case "$action" in
        -h | --help | --list)
          usage
          exit 0
          ;;
        --status)
          printf 'Current:  %s\n' "''${current:-legacy session (not started by the switcher)}"
          printf 'Selected: %s\n' "$selected"
          if [[ -s "$fallback_reason" ]]; then
            printf 'Recovery: %s\n' "$(<"$fallback_reason")"
          fi
          exit 0
          ;;
        --next)
          [[ $# == 2 ]] || {
            usage >&2
            exit 64
          }
          target="$(canonicalize "$2")" || {
            printf 'Unknown desktop target: %s\n' "$2" >&2
            exit 64
          }
          immediate=0
          ;;
        --restart)
          target="$(canonicalize "''${current:-$selected}")" || target=${lib.escapeShellArg cfg.defaultTarget}
          immediate=1
          ;;
        --*)
          printf 'Unknown option: %s\n' "$action" >&2
          exit 64
          ;;
        *)
          [[ $# == 1 ]] || {
            usage >&2
            exit 64
          }
          target="$(canonicalize "$action")" || {
            printf 'Unknown desktop target: %s\n' "$action" >&2
            exit 64
          }
          immediate=1
          ;;
      esac

      mkdir -p "$state_root"
      temporary="$(mktemp "$state_root/.selected.XXXXXX")"
      printf '%s\n' "$target" >"$temporary"
      mv -f "$temporary" "$selection_file"
      rm -f "$history_file" "$fallback_reason" "$state_root/current-launch"
      printf 'Selected desktop: %s\n' "$target"

      ((immediate)) || exit 0
      if [[ -z "$current" ]]; then
        printf '%s\n' \
          'The target is saved, but this graphical login predates the desktop dispatcher.' \
          'Reboot when convenient to arm fast switching; no session-ending action was taken.' >&2
        exit 2
      fi
      if [[ "$target" == "$current" && "$action" != --restart ]]; then
        printf '%s is already running. Use desktop-switch --restart to restart it.\n' "$target"
        exit 0
      fi

      dispatcher_pid=""
      if [[ -r "$dispatcher_pid_file" ]]; then
        dispatcher_pid="$(<"$dispatcher_pid_file")"
      fi
      if [[ ! "$dispatcher_pid" =~ ^[0-9]+$ ]] \
        || ! kill -0 "$dispatcher_pid" 2>/dev/null \
        || [[ ! -r "/proc/$dispatcher_pid/cmdline" ]] \
        || ! tr '\0' '\n' <"/proc/$dispatcher_pid/cmdline" | grep -q '/dotfiles-desktop-session'; then
        printf '%s\n' 'No live desktop dispatcher was found. The selection is saved for the next login.' >&2
        exit 1
      fi

      if [[ -r "$switch_request_file" ]]; then
        pending_pid=""
        pending_target=""
        read -r pending_pid pending_target <"$switch_request_file" || true
        if [[ "$pending_pid" == "$dispatcher_pid" ]] && kill -0 "$pending_pid" 2>/dev/null; then
          printf 'A handoff from this desktop is already in progress (requested target: %s).\n' \
            "''${pending_target:-unknown}"
          exit 0
        fi
      fi

      printf '%s %s\n' "$dispatcher_pid" "$target" >"$switch_request_file.tmp"
      mv -f "$switch_request_file.tmp" "$switch_request_file"
      printf 'Asking the desktop dispatcher to hand off cleanly to %s.\n' "$target"
      if ! kill -USR1 "$dispatcher_pid"; then
        rm -f "$switch_request_file"
        printf '%s\n' 'The dispatcher disappeared before it accepted the handoff; the selection remains saved.' >&2
        exit 1
      fi
    '';
  };
in
{
  options.dotfiles.compositors = {
    defaultTarget = lib.mkOption {
      type = lib.types.enum desktopTargetOrder;
      default = "niri-noctalia";
      example = "plasma";
      description = "Desktop used when no valid persistent choice exists. Explicit desktop-switch choices remain selected across logins.";
    };

    plasmaDrmDevice = lib.mkOption {
      type = lib.types.nullOr (lib.types.strMatching "^/dev/dri/[A-Za-z0-9/_-]+$");
      default = null;
      example = "/dev/dri/nvidia-card";
      description = "Optional DRM device for Plasma's compositor, including monitor-off startup. Null uses KWin's automatic GPU selection.";
    };

    experimentalHdr = lib.mkEnableOption "experimental Niri color management and negotiated headless Sunshine HDR capture";
    plasmaHeadlessHdr = lib.mkEnableOption "experimental KWin virtual output and PipeWire HDR capture";

    user = lib.mkOption {
      type = lib.types.strMatching "^[a-z_][a-z0-9_-]*$";
      default = "alex";
      description = "Local user whose graphical seat is managed by the desktop switcher.";
    };

    nvidiaVramWorkaround = lib.mkEnableOption ''
      niri's NVIDIA free-buffer-pool workaround
    '';
  };

  config = {
    nixpkgs.overlays = lib.optional cfg.plasmaHeadlessHdr (
      _final: prev: {
        kdePackages = prev.kdePackages.overrideScope (
          _kfinal: kprev: {
            kwin = import ../../lib/kwin-headless-hdr.nix { kwin = kprev.kwin; };
          }
        );
      }
    );
    assertions = [
      {
        assertion = !cfg.experimentalHdr || config.dotfiles.desktop.sunshine.mode == "adaptive";
        message = "Experimental Niri HDR currently requires adaptive Sunshine mode.";
      }
      {
        assertion = !cfg.plasmaHeadlessHdr || config.dotfiles.desktop.sunshine.mode == "adaptive";
        message = "Experimental Plasma headless HDR requires adaptive Sunshine mode.";
      }
    ];
    # Plasma owns its shell, global shortcuts, polkit agent and KDE portals.
    # The managed launcher supplies the same clean session boundary as Niri.
    services.desktopManager.plasma6.enable = true;

    programs = {
      niri = {
        enable = true;
        package = niriPackage;
        # Keep the file manager and the GNOME portal's file chooser on the
        # same GTK-native implementation.
        useNautilus = true;
      };

      mango = {
        enable = true;
        package = mangoPackage;
        # The explicitly named Noctalia session below replaces Mango's generic
        # upstream chooser entry.
        addLoginEntry = false;
      };

      dms-shell = {
        enable = true;
        # The session selector owns startup so DMS and Noctalia can coexist.
        systemd.enable = false;
      };

      noctalia = {
        enable = true;
        systemd.enable = false;
        recommendedServices.enable = true;
      };

      # This is an application-compatibility server inside Wayland sessions,
      # not a selectable X11 desktop session.
      xwayland.enable = true;
    };

    # This service does not inherit Home Manager's interactive PATH. Keep the
    # chooser executable store-absolute so Mango capture always gets a picker.
    xdg.portal.wlr.settings.screencast = {
      chooser_type = "dmenu";
      chooser_cmd = "${lib.getExe pkgs.fuzzel} -d -l 10 -p 'Select a source to share: ' --only-match";
      max_fps = 60;
    };

    # Name Niri's capture backend explicitly instead of relying on the generic
    # fallback list. The readiness service below also prevents the broker from
    # starting first and permanently omitting these interfaces after a desktop
    # handoff.
    xdg.portal.config.niri = {
      "org.freedesktop.impl.portal.ScreenCast" = "gnome";
      "org.freedesktop.impl.portal.Screenshot" = "wlr";
    };

    # Plasma's upstream Secret portal chooses KWallet independently of an
    # application's Libsecret backend. Keep the existing unlocked GNOME
    # keyring for that interface and preserve KDE's other portal choices.
    xdg.portal.config.kde = {
      default = "kde";
      "org.freedesktop.impl.portal.Settings" = "kde;gtk";
      "org.freedesktop.impl.portal.Secret" = "gnome-keyring";
    };

    systemd.user.services.dotfiles-niri-portal-ready = {
      description = "Expose Niri screenshot and screencast portals";
      wantedBy = [ "niri.service" ];
      partOf = [ "niri.service" ];
      wants = [
        "xdg-desktop-portal-gnome.service"
        "xdg-desktop-portal-wlr.service"
      ];
      after = [
        "graphical-session.target"
        "xdg-desktop-portal-gnome.service"
        "xdg-desktop-portal-wlr.service"
      ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = niriPortalReady;
      };
    };

    # The dispatcher remembers the selected target and is the one SDDM
    # session used for every automatic login. Relogin skips the greeter after
    # desktop-switch intentionally ends the current graphical session.
    services.displayManager.sddm.autoLogin.relogin = true;

    # Force the complete advertised list because ordinary module assignments
    # concatenate and would re-add the compositors' generic upstream entries.
    services.displayManager.sessionPackages = lib.mkForce (
      [
        desktopDispatcherSession
      ]
      ++ desktopSessions
    );

    # Niri discovers this on PATH and starts it on demand for Steam, Discord,
    # WezTerm, and other X11 applications.
    environment.systemPackages = [
      desktopSwitch
      pkgs.xwayland-satellite
    ];

    # NVIDIA recommends disabling its Wayland compositor free-buffer pool for
    # niri. Without this profile, an idle session can retain roughly 1 GiB of
    # otherwise-unused VRAM.
    environment.etc."nvidia/nvidia-application-profiles-rc.d/50-limit-free-buffer-pool-in-wayland-compositors.json" =
      lib.mkIf cfg.nvidiaVramWorkaround {
        text = builtins.toJSON {
          rules = [
            {
              pattern = {
                feature = "procname";
                matches = "niri";
              };
              profile = "Limit Free Buffer Pool On Wayland Compositors";
            }
          ];
          profiles = [
            {
              name = "Limit Free Buffer Pool On Wayland Compositors";
              settings = [
                {
                  key = "GLVidHeapReuseRatio";
                  value = 0;
                }
              ];
            }
          ];
        };
      };
  };
}
