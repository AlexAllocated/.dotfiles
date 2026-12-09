#!/usr/bin/env bash

set -euo pipefail

# Windows GUI launches do not load a Linux login profile.
export PATH="$HOME/.nix-profile/bin:/etc/profiles/per-user/$USER/bin:/run/current-system/sw/bin:$HOME/.local/bin:$PATH"
exec nvim "$@"
