#!/usr/bin/env bash
# Capture MAME's per-frame WBML RAM hashes (the M1 parity oracle) via the
# tools/mame_ramhash/boot.lua frame notifier.
#
# Usage: scripts/mame_ramhash.sh [seconds_to_run] [outfile]
#   seconds_to_run  emulated seconds to capture (default 13 ~ 780 frames)
#   outfile         default traces/mame_ramhash.log
#
# Notes (hard-won — see tools/mame_ramhash/boot.lua header):
#  - MAME auto-loads boot.lua from -pluginspath; no -plugin flag needed.
#  - The notifier callback is retained in a global or Lua GCs it after frame 1.
#  - Bound the run with -seconds_to_run so MAME exits cleanly; do NOT emu.exit()
#    inside the notifier (it throws into the pcall and the machine keeps running).
#  - Do not force SDL_VIDEODRIVER=dummy (breaks OpenGL init); -video soft works.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SECS="${1:-13}"
OUT="${2:-$HERE/traces/mame_ramhash.log}"
MAME="${WBML_MAME:-$HOME/mame-src/mame}"

mkdir -p "$HERE/traces"
export WBML_RAMHASH_LOG="$OUT"
cd "$HERE"
"$MAME" wbml -rompath "$HERE" -video soft -sound none -nothrottle \
    -seconds_to_run "$SECS" -pluginspath "$HERE/tools/mame_ramhash"
echo "wrote $OUT"
