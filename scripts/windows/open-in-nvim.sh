#!/usr/bin/env bash

set -euo pipefail

path=${1:?file path is required}
line=${2:-0}
column=${3:-1}

editor="$(dirname -- "${BASH_SOURCE[0]}")/nvim-wsl.sh"
cd -- "$(dirname -- "$path")"

if [[ $line =~ ^[1-9][0-9]*$ ]]; then
	exec "$editor" "+call cursor($line, $column)" -- "$path"
fi

exec "$editor" -- "$path"
