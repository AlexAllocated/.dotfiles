{
  description = "Alex's Nix-powered dotfiles";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";
    nixpkgs-unstable.url = "github:NixOS/nixpkgs/nixpkgs-unstable";
    # Recovery capsule resume compatibility is checked against this exact input.
    migration-nixpkgs.url = "github:NixOS/nixpkgs/421eebfd0ec7bccd4abe826ce62d7e6e83129493";
    # Retain the deployed NVIDIA AFX runtime while its upstream artifact host
    # redirects in a loop. Refresh this build pin once downloads work again.
    nvidia-afx-nixpkgs.url = "github:NixOS/nixpkgs/ecc58f32d1069a3e3f8a991e2233d365689f748d";

    home-manager = {
      url = "github:nix-community/home-manager/release-26.05";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    nix-darwin = {
      url = "github:nix-darwin/nix-darwin/nix-darwin-26.05";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    lanzaboote = {
      url = "github:nix-community/lanzaboote";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Keep the experimental compositor stack pinned independently from the
    # stable workstation base. Mango's modern socket protocol is shared by
    # both shell experiments below.
    mango = {
      url = "github:mangowm/mango/0.18.2";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    noctalia = {
      url = "github:noctalia-dev/noctalia-shell/v5.3.0";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    iloader.url = "github:nab138/iloader/v2.3.10";
  };

  outputs =
    inputs@{
      self,
      nixpkgs,
      nixpkgs-unstable,
      migration-nixpkgs,
      home-manager,
      nix-darwin,
      lanzaboote,
      ...
    }:
    let
      linuxUser = "alex";
      wslUser = "alx";
      darwinUser = "alexford";
      fullName = "Alex";
      systems = [
        "x86_64-linux"
        "aarch64-linux"
        "aarch64-darwin"
      ];
      linuxSystems = [
        "x86_64-linux"
        "aarch64-linux"
      ];

      mkPkgs =
        system:
        import nixpkgs {
          inherit system;
          config.allowUnfree = true;
        };

      mkToolPkgs =
        system:
        import nixpkgs-unstable {
          inherit system;
          config.allowUnfree = true;
        };

      mkMigrationPkgs =
        system:
        import migration-nixpkgs {
          inherit system;
          config.allowUnfree = true;
        };

      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f (mkPkgs system));
      forAllSystemsWithTools =
        f: nixpkgs.lib.genAttrs systems (system: f (mkPkgs system) (mkToolPkgs system));
      forLinuxSystems =
        f: nixpkgs.lib.genAttrs linuxSystems (system: f (mkPkgs system) (mkToolPkgs system));

      mkQualityCheck =
        pkgs: toolPkgs:
        pkgs.runCommand "dotfiles-quality"
          {
            nativeBuildInputs =
              (with pkgs; [
                bash
                git
                lua
                neovim
                nixfmt
                nodejs
                python3
                rsync
                shellcheck
                shfmt
                stylua
                unzip
              ])
              ++ [ toolPkgs.prettier ];
          }
          ''
              cp -R ${self} source
              chmod -R u+w source
              cd source
              find . -name '*.nix' -print0 | xargs -0 nixfmt --check
            shellcheck scripts/dotctl scripts/updoot scripts/maintenance-adapter.sh scripts/lib/*.sh scripts/commands/*.sh scripts/nixos/*.sh scripts/profiles/*.sh dot-bootstrap tests/*.bash
            bash -n scripts/dotctl scripts/updoot scripts/maintenance-adapter.sh scripts/lib/*.sh scripts/commands/*.sh scripts/nixos/*.sh scripts/profiles/*.sh dot-bootstrap tests/*.bash
            shfmt -d -i 0 -ci scripts/dotctl scripts/updoot scripts/maintenance-adapter.sh scripts/lib/*.sh scripts/commands/*.sh scripts/nixos/*.sh scripts/profiles/*.sh dot-bootstrap tests/*.bash
            for script in reboot-windows rescue-remote-on rescue-remote-off; do
              bash "scripts/nixos/$script.sh" --help >/dev/null
            done
            bash tests/dotctl.bash
            bash tests/macos-managed.bash
            python3 tests/codex-archive.py
            bash tests/x11-primary.bash
            lua tests/neovim-bootstrap.lua
            stylua --check nvim .wezterm.lua wezterm
            find nvim wezterm -name '*.lua' -print0 | xargs -0 -n1 luac -p
            python3 -m py_compile scripts/codex/*.py scripts/windows/*.py scripts/nixos/*.py scripts/updates/*.py
            python3 -m unittest discover -s tests -p 'test_dotctl*.py'
            python3 scripts/dotfiles/cli.py catalog --validate
            python3 -m unittest discover -s tests -p 'test_release_updates.py'
            python3 -m unittest discover -s tests -p 'test_unreal_engine.py'
            python3 -m unittest discover -s tests -p 'test_sunshine_display_policy.py'
            python3 -m unittest discover -s tests -p 'test_sunshine_plasma_display_policy.py'
            python3 -m unittest discover -s tests -p 'test_wine_display_dpi.py'
            python3 -m unittest discover -s tests -p 'test_wine_session.py'
            python3 -m unittest discover -s tests -p 'test_wine_display_topology.py'
            python3 -m unittest discover -s tests -p 'test_battlenet_force_close.py'
            python3 -m unittest discover -s tests -p 'test_battlenet_settings.py'
            python3 -m unittest discover -s tests -p 'test_wow_display_settings.py'
            python3 -m unittest discover -s tests -p 'test_chatgpt*.py'
            node --test tests/test_steam_display_scale.mjs
            python3 scripts/windows/configure-codex.py --self-test
            python3 scripts/codex/canonicalize-home.py --self-test
            python3 -m json.tool platforms/windows/winget.json >/dev/null
            python3 -m json.tool pins/codex.json >/dev/null
            python3 -c 'import pathlib, tomllib; tomllib.loads(pathlib.Path("platforms/windows/codex-desktop.toml").read_text())'
            find neovide -name '*.toml' -print0 | xargs -0 -n1 python3 -c 'import pathlib, sys, tomllib; tomllib.loads(pathlib.Path(sys.argv[1]).read_text())'
            prettier --check README.md AGENTS.md docs .github
              touch $out
          '';

      mkModuleApiCheck =
        pkgs: system:
        let
          checkModule =
            name: module:
            let
              evaluated = home-manager.lib.homeManagerConfiguration {
                inherit pkgs;
                extraSpecialArgs = {
                  inherit inputs;
                  profile = "generic";
                  toolPkgs = mkToolPkgs system;
                };
                modules = [
                  module
                  {
                    home.username = "dotfiles-test";
                    home.homeDirectory = "/home/dotfiles-test";
                    home.stateVersion = "26.05";
                  }
                ];
              };
            in
            "${name}:${builtins.unsafeDiscardStringContext evaluated.activationPackage.drvPath}";
          evaluatedModules = nixpkgs.lib.mapAttrsToList checkModule homeModules;
        in
        pkgs.writeText "home-module-api" (nixpkgs.lib.concatStringsSep "\n" evaluatedModules);

      mkDarwinProfileCheck =
        pkgs: system:
        let
          homeProfile = mkHome {
            inherit system;
            user = "dotfiles-test";
            profile = "macos";
            homeDirectory = "/Users/dotfiles-test";
          };
          darwinProfile = mkDarwin system "darwin-macos" "dotfiles-test";
          outputs = [
            "home:${builtins.unsafeDiscardStringContext homeProfile.activationPackage.drvPath}"
            "darwin:${builtins.unsafeDiscardStringContext darwinProfile.system.drvPath}"
          ];
        in
        pkgs.writeText "darwin-profile-api" (nixpkgs.lib.concatStringsSep "\n" outputs);

      homeModules = {
        core = ./modules/home/core.nix;
        foundation = ./modules/home/foundation.nix;
        development = ./modules/home/development.nix;
        shell = ./modules/home/shell.nix;
        git = ./modules/home/git.nix;
        nvim = ./modules/home/nvim.nix;
        neovide = ./modules/home/neovide.nix;
        codex = ./modules/home/codex.nix;
        bumblebee = ./modules/home/bumblebee.nix;
        bumblebee-resume = ./modules/home/bumblebee-resume.nix;
        cloud = ./modules/home/cloud.nix;
        terminal = ./modules/home/terminal.nix;
        wallpaper = ./modules/home/wallpaper.nix;
        compositors = ./modules/home/compositors.nix;
        windows = ./modules/home/windows.nix;
        default = ./modules/home/default.nix;
      };

      mkDotctlApp =
        pkgs:
        let
          dotctl = pkgs.writeShellApplication {
            name = "dotctl";
            text = ''
              exec ${self}/scripts/dotctl "$@"
            '';
          };
        in
        {
          type = "app";
          program = "${dotctl}/bin/dotctl";
          meta.description = "Run dotctl from the dotfiles flake.";
        };

      mkSpecialArgs = system: user: {
        inherit
          inputs
          self
          user
          ;
        migrationPkgs = mkMigrationPkgs system;
        toolPkgs = mkToolPkgs system;
      };

      mkHome =
        {
          system,
          user,
          profile,
          homeDirectory,
        }:
        home-manager.lib.homeManagerConfiguration {
          pkgs = mkPkgs system;
          extraSpecialArgs = (mkSpecialArgs system user) // {
            inherit profile;
          };
          modules = [
            ./modules/home/default.nix
            {
              home.username = user;
              home.homeDirectory = homeDirectory;
              home.stateVersion = "26.05";
              dotfiles = {
                inherit profile;
              };
            }
          ];
        };

      mkDarwin =
        system: profile: user:
        nix-darwin.lib.darwinSystem {
          inherit system;
          specialArgs = (mkSpecialArgs system user) // {
            inherit profile;
          };
          modules = [
            home-manager.darwinModules.home-manager
            ./modules/darwin/default.nix
          ];
        };

      linuxHomeConfiguration = mkHome {
        user = linuxUser;
        system = "x86_64-linux";
        profile = "linux";
        homeDirectory = "/home/${linuxUser}";
      };
      ubuntuWslHomeConfiguration = mkHome {
        user = wslUser;
        system = "x86_64-linux";
        profile = "ubuntu-wsl";
        homeDirectory = "/home/${wslUser}";
      };
      macosHomeConfiguration = mkHome {
        user = darwinUser;
        system = "aarch64-darwin";
        profile = "macos";
        homeDirectory = "/Users/${darwinUser}";
      };
    in
    {
      nixosConfigurations.chev-desktop = nixpkgs.lib.nixosSystem {
        system = "x86_64-linux";
        specialArgs = (mkSpecialArgs "x86_64-linux" linuxUser) // {
          profile = "nixos-desktop";
        };
        modules = [ ./hosts/chev-desktop ];
      };

      nixosConfigurations.chev-installer = nixpkgs.lib.nixosSystem {
        system = "x86_64-linux";
        specialArgs = (mkSpecialArgs "x86_64-linux" linuxUser) // {
          profile = "chev-installer";
        };
        modules = [
          "${nixpkgs}/nixos/modules/installer/cd-dvd/installation-cd-graphical-base.nix"
          ./modules/nixos/installer.nix
        ];
      };

      nixosConfigurations.tracer = nixpkgs.lib.nixosSystem {
        system = "x86_64-linux";
        specialArgs = (mkSpecialArgs "x86_64-linux" "alx") // {
          profile = "nixos-desktop";
        };
        modules = [ ./hosts/tracer ];
      };

      nixosConfigurations.tracer-rescue = nixpkgs.lib.nixosSystem {
        system = "x86_64-linux";
        specialArgs = (mkSpecialArgs "x86_64-linux" "alx") // {
          profile = "tracer-rescue";
        };
        modules = [
          "${nixpkgs}/nixos/modules/installer/cd-dvd/installation-cd-graphical-base.nix"
          ./modules/nixos/tracer-rescue.nix
        ];
      };

      nixosConfigurations.tracer-remote-rescue = self.nixosConfigurations.tracer-rescue.extendModules {
        modules = [ ./modules/nixos/tracer-remote-rescue.nix ];
      };

      homeConfigurations = {
        linux = linuxHomeConfiguration;
        ubuntu-wsl = ubuntuWslHomeConfiguration;
        macos-arm64 = macosHomeConfiguration;
        macos = self.homeConfigurations.macos-arm64;
      };

      darwinConfigurations = {
        macos-arm64 = mkDarwin "aarch64-darwin" "darwin-macos" darwinUser;
        darwin-macos = self.darwinConfigurations.macos-arm64;
      };

      inherit homeModules;
      nixosModules = {
        compositors = ./modules/nixos/compositors.nix;
        desktop = ./modules/nixos/desktop.nix;
        github-actions-runner = ./modules/nixos/github-actions-runner.nix;
        migration-tools = ./modules/nixos/migration-tools.nix;
        tracer-tools = ./modules/nixos/tracer-tools.nix;
      };

      packages = forLinuxSystems (
        pkgs: toolPkgs:
        (import ./modules/docker/images.nix {
          inherit pkgs toolPkgs;
          user = "dev";
          source = self.outPath;
        })
        // {
          bigblue-font = pkgs.nerd-fonts.bigblue-terminal;
          chatgpt-desktop = import ./packages/chatgpt-desktop.nix {
            inherit (nixpkgs) lib;
            inherit pkgs;
          };
          codex = import ./packages/codex.nix {
            inherit (nixpkgs) lib;
            inherit pkgs;
          };
        }
        // nixpkgs.lib.optionalAttrs (pkgs.stdenv.hostPlatform.system == "x86_64-linux") {
          bumblebee-desktop = pkgs.callPackage ./packages/bumblebee-desktop.nix { };
          curseforge = pkgs.callPackage ./packages/curseforge.nix { };
          fantasy-grounds = pkgs.callPackage ./packages/fantasy-grounds.nix { };
          chev-installer-iso = self.nixosConfigurations.chev-installer.config.system.build.isoImage;
          tracer-rescue-iso = self.nixosConfigurations.tracer-rescue.config.system.build.isoImage;
          tracer-remote-rescue-iso =
            self.nixosConfigurations.tracer-remote-rescue.config.system.build.isoImage;
          tracer-rescue-media = pkgs.writeShellApplication {
            name = "prepare-tracer-rescue";
            runtimeInputs = with pkgs; [
              btrfs-progs
              coreutils
              dosfstools
              e2fsprogs
              findutils
              gawk
              git
              gnugrep
              gptfdisk
              grub2_efi
              jq
              parted
              python3
              rsync
              systemd
              util-linux
              xorriso
            ];
            text = ''
              export TRACER_RESCUE_ISO=${self.nixosConfigurations.tracer-rescue.config.system.build.isoImage}
              export TRACER_DOTFILES_SOURCE=${self.outPath}
              exec ${pkgs.bash}/bin/bash ${self}/scripts/nixos/prepare-tracer-rescue.sh "$@"
            '';
          };
          tracer-rescue-media-refresh = pkgs.writeShellApplication {
            name = "refresh-tracer-rescue";
            runtimeInputs = with pkgs; [
              coreutils
              dosfstools
              e2fsprogs
              findutils
              gawk
              gnugrep
              grub2_efi
              util-linux
              xorriso
            ];
            text = ''
              export TRACER_RESCUE_ISO=${self.nixosConfigurations.tracer-rescue.config.system.build.isoImage}
              exec ${pkgs.bash}/bin/bash ${self}/scripts/nixos/refresh-tracer-rescue.sh "$@"
            '';
          };
          chev-installer-fat32-check =
            pkgs.runCommand "chev-installer-fat32-check"
              {
                nativeBuildInputs = with pkgs; [
                  coreutils
                  dosfstools
                  findutils
                  gnugrep
                  mtools
                  xorriso
                ];
              }
              ''
                set -o pipefail

                iso_path="$(find ${self.nixosConfigurations.chev-installer.config.system.build.isoImage}/iso -maxdepth 1 -type f -name '*.iso' -print -quit)"
                test -n "$iso_path"
                xorriso -indev "$iso_path" -pvd_info 2>&1 | grep -F "Volume Id    : NIXOS_ISO"
                mkdir extracted
                xorriso -osirrox on -indev "$iso_path" -extract / extracted
                oversized="$(find extracted -type f -size +4294967295c -print -quit)"
                test -z "$oversized" || {
                  echo "ISO contains a file too large for FAT32: $oversized" >&2
                  exit 1
                }
                test -f extracted/EFI/BOOT/BOOTX64.EFI
                test -f extracted/nix-store.squashfs
                test "${
                  if self.nixosConfigurations.chev-installer.config.boot.initrd.systemd.enable then
                    "systemd"
                  else
                    "scripted"
                }" = systemd
                test "${
                  self.nixosConfigurations.chev-installer.config.fileSystems."/iso".device
                }" = /dev/disk/by-label/NIXOS_ISO
                test "${self.nixosConfigurations.chev-installer.config.fileSystems."/iso".fsType}" = auto

                mkdir staged
                cp -a extracted/. staged/
                test ! -e staged/nixos-chev-internal.iso
                if grep -R -F 'findiso=/nixos-chev-internal.iso' staged/EFI/BOOT; then
                  echo "GRUB still references the deprecated nested ISO layout" >&2
                  exit 1
                fi

                payload_bytes="$(du -sb staged | cut -f1)"
                image_bytes=$((payload_bytes + payload_bytes / 4 + 128 * 1024 * 1024))
                ((image_bytes >= 512 * 1024 * 1024)) || image_bytes=$((512 * 1024 * 1024))
                truncate -s "$image_bytes" fat32.img
                mkfs.fat -F 32 -n NIXOS_ISO fat32.img
                mcopy -i fat32.img -s staged/* ::
                mlabel -i fat32.img -s :: | grep -F NIXOS_ISO
                mkdir copied
                mcopy -i fat32.img ::/EFI/BOOT/BOOTX64.EFI copied/BOOTX64.EFI
                mcopy -i fat32.img ::/EFI/BOOT/grub.cfg copied/grub.cfg
                mcopy -i fat32.img ::/nix-store.squashfs copied/nix-store.squashfs
                cmp staged/EFI/BOOT/BOOTX64.EFI copied/BOOTX64.EFI
                cmp staged/EFI/BOOT/grub.cfg copied/grub.cfg
                cmp staged/nix-store.squashfs copied/nix-store.squashfs
                touch "$out"
              '';
        }
      );

      apps = forAllSystems (pkgs: {
        dotctl = mkDotctlApp pkgs;
        default = mkDotctlApp pkgs;
      });

      formatter = forAllSystemsWithTools (
        pkgs: toolPkgs:
        pkgs.writeShellApplication {
          name = "dotfiles-format";
          runtimeInputs =
            (with pkgs; [
              nixfmt
              shfmt
              stylua
              treefmt
            ])
            ++ [ toolPkgs.prettier ];
          text = ''
            exec treefmt "$@"
          '';
        }
      );

      checks = forAllSystemsWithTools (
        pkgs: toolPkgs:
        {
          quality = mkQualityCheck pkgs toolPkgs;
        }
        // nixpkgs.lib.optionalAttrs pkgs.stdenv.hostPlatform.isLinux {
          obs-migration-and-sunshine-policy =
            pkgs.runCommand "obs-migration-and-sunshine-policy-tests" { nativeBuildInputs = [ pkgs.python3 ]; }
              ''
                export PYTHONDONTWRITEBYTECODE=1
                python -m unittest discover -s ${self}/tests -p 'test_obs_migration.py'
                python -m unittest discover -s ${self}/tests -p 'test_sunshine_display_policy.py'
                python -m unittest discover -s ${self}/tests -p 'test_sunshine_plasma_display_policy.py'
                python -m unittest discover -s ${self}/tests -p 'test_sunshine_adaptive_supervise.py'
                touch "$out"
              '';
          home-module-api = mkModuleApiCheck pkgs pkgs.stdenv.hostPlatform.system;
          razer-profiles =
            pkgs.runCommand "razer-profiles-tests"
              {
                nativeBuildInputs = [ (pkgs.python3.withPackages (p: [ p.evdev ])) ];
              }
              ''
                export PYTHONDONTWRITEBYTECODE=1
                python -m unittest discover -s ${self}/tests -p 'test_razer*.py'
                touch "$out"
              '';
          tracer-resume =
            pkgs.runCommand "tracer-resume"
              {
                nativeBuildInputs = [
                  pkgs.bash
                  pkgs.python3
                ];
              }
              ''
                python ${self}/tests/resume-tracer.py
                touch "$out"
              '';
        }
        // nixpkgs.lib.optionalAttrs pkgs.stdenv.hostPlatform.isDarwin {
          profile-api = mkDarwinProfileCheck pkgs pkgs.stdenv.hostPlatform.system;
        }
        // nixpkgs.lib.optionalAttrs (pkgs.stdenv.hostPlatform.system == "x86_64-linux") {
          systemd-boot-windows-fallback =
            let
              workstation = self.nixosConfigurations.tracer.config;
            in
            assert workstation.boot.loader.systemd-boot.graceful;
            pkgs.runCommand "systemd-boot-windows-fallback" { nativeBuildInputs = [ pkgs.python3 ]; } ''
              python ${self}/tests/systemd-boot-fallback.py ${workstation.systemd.package}
              touch "$out"
            '';
          vesktop-autostart =
            let
              home = self.nixosConfigurations.tracer.config.home-manager.users.alx;
              activation = pkgs.writeText "vesktop-autostart-activation" (
                nixpkgs.lib.replaceStrings
                  [ "${home.xdg.configHome}/autostart/vesktop.desktop" ]
                  [ ''"$TEST_CONFIG_HOME/autostart/vesktop.desktop"'' ]
                  home.home.activation.vesktopAutostart.data
              );
            in
            pkgs.runCommand "vesktop-autostart" { nativeBuildInputs = [ pkgs.bash ]; } ''
              export TEST_CONFIG_HOME="$TMPDIR/config"
              file="$TEST_CONFIG_HOME/autostart/vesktop.desktop"
              run() { "$@"; }
              source ${activation}
              test -f "$file" && test ! -L "$file" && test -w "$file"
              grep -Fx 'X-GNOME-Autostart-enabled=true' "$file"
              cp "$file" "$TMPDIR/expected.desktop"
              before=$(stat -c '%i:%y' "$file")
              source ${activation}
              test "$before" = "$(stat -c '%i:%y' "$file")"
              printf '\nX-Vesktop-Setup=true\n' >> "$file"
              source ${activation}
              cmp "$file" "$TMPDIR/expected.desktop"
              rm "$file"
              chmod 0444 "$TMPDIR/expected.desktop"
              ln -s "$TMPDIR/expected.desktop" "$file"
              source ${activation}
              test ! -L "$file" && test -w "$file"
              cmp "$file" "$TMPDIR/expected.desktop"
              printf '\nX-Vesktop-Setup=true\n' >> "$file"
              test "$(stat -c %a "$TMPDIR/expected.desktop")" = 444
              export TEST_CONFIG_HOME="$TMPDIR/dry-run"
              run() { :; }
              source ${activation}
              test ! -e "$TEST_CONFIG_HOME"
              touch "$out"
            '';
          firefox-wayland-wrapper =
            let
              workstation = self.nixosConfigurations.chev-desktop.config;
              firefoxPackage = workstation.programs.firefox.package;
              externalHandler = workstation.home-manager.users.alex.xdg.desktopEntries.firefox-focused.exec;
            in
            pkgs.runCommand "firefox-wayland-wrapper" { nativeBuildInputs = [ pkgs.gnugrep ]; } ''
              grep -Fq gsettings-desktop-schemas ${firefoxPackage}/bin/firefox
              grep -Fq gtk+3 ${firefoxPackage}/bin/firefox
              handler="$(printf '%s' ${nixpkgs.lib.escapeShellArg externalHandler} | cut -d' ' -f1)"
              grep -Fq /run/current-system/sw/bin/firefox "$handler"
              touch "$out"
            '';
          tracer-contract = pkgs.runCommand "tracer-contract" { } ''
            ${self.nixosConfigurations.tracer.config.programs.niri.package}/bin/niri validate --config ${
              pkgs.writeText "tracer-niri-config.kdl"
                self.nixosConfigurations.tracer.config.home-manager.users.alx.xdg.configFile."niri/config.kdl".text
            }
            test ${
              nixpkgs.lib.escapeShellArg
                self.nixosConfigurations.tracer.config.xdg.portal.config.niri."org.freedesktop.impl.portal.Screenshot"
            } = wlr
            test ${
              nixpkgs.lib.escapeShellArg
                self.nixosConfigurations.tracer.config.xdg.portal.config.niri."org.freedesktop.impl.portal.ScreenCast"
            } = gnome
            test ${nixpkgs.lib.escapeShellArg self.nixosConfigurations.tracer.config.networking.hostName} = tracer
            test ${nixpkgs.lib.escapeShellArg self.nixosConfigurations.tracer.config.dotfiles.desktop.user} = alx
            test ${
              let
                workstation = self.nixosConfigurations.tracer.config;
                ap = workstation.systemd.services.hostapd;
                radio = "sys-subsystem-net-devices-wlp8s0.device";
                address = "network-addresses-wlp8s0.service";
              in
              if
                workstation.services.hostapd.enable
                && ap.wantedBy == [ radio ]
                && builtins.elem radio ap.bindsTo
                && builtins.elem address ap.requires
                && builtins.elem address ap.after
              then
                "device-triggered"
              else
                "invalid-ap-dependencies"
            } = device-triggered
            test ${
              if self.nixosConfigurations.tracer.config.services.displayManager.autoLogin.enable then
                "enabled"
              else
                "disabled"
            } = enabled
            test ${
              nixpkgs.lib.escapeShellArg self.nixosConfigurations.tracer.config.fileSystems."/".device
            } = /dev/disk/by-label/TRACER_NIX
            test ${
              nixpkgs.lib.escapeShellArg self.nixosConfigurations.tracer-rescue.config.fileSystems."/home".device
            } = /dev/disk/by-partlabel/TRACER_RESCUE_DATA
            test ${
              if self.nixosConfigurations.tracer-rescue.config.services.displayManager.autoLogin.enable then
                "enabled"
              else
                "disabled"
            } = enabled
            touch "$out"
          '';
        }
      );

      devShells = forAllSystemsWithTools (
        pkgs: toolPkgs: {
          default = pkgs.mkShell {
            packages =
              (with pkgs; [
                nixfmt
                shellcheck
                shfmt
                stylua
                treefmt
              ])
              ++ [ toolPkgs.prettier ];
          };
        }
      );

      lib = {
        inherit homeModules;
        toolsetsFor =
          system:
          import ./lib/toolsets.nix {
            inherit (nixpkgs) lib;
            pkgs = mkPkgs system;
            toolPkgs = mkToolPkgs system;
          };
      };
    };
}
