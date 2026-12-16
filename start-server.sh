#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
if [[ $# != 1 || ! -f $1 ]]; then
  printf 'Usage: %s /path/to/versions.bundle\n' "$0" >&2
  exit 2
fi
exec ./build-linux/nicoleboobsPS world.json "$1"
