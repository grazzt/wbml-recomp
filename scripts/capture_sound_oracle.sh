#!/usr/bin/env bash
# Capture the MAME 0.264 sound oracles used by tests/test_sound (the M3 sound gate).
#
# Requires the DEV-ONLY MAME build carrying the WBML_SNLOG (PSG write) and WBML_SNDRAM
# (sound-CPU work RAM) hooks (~/mame-src/mame). MAME is the behavioural oracle here —
# test/trace only, never linked into the recomp.
#
# Outputs (game-derived, gitignored — regenerate with this script):
#   traces/sound_psg_oracle.bin — MAME WBML_SNLOG raw: N x (2 x u64 = {seq, chip<<8|data}).
#   traces/sound_ram_oracle.bin — MAME sound-CPU RAM (2048 bytes) at frame WBML_SNDRAM_FRAME.
#
# The recomp's tools/soundrun reproduces both: PSGWRITES_OUT emits the identical SNLOG
# record format, SOUNDRAM_OUT emits the 2048-byte sound RAM. test_sound diffs them.
#
# Usage: scripts/capture_sound_oracle.sh [seconds_to_run] [sndram_frame]
set -euo pipefail
cd "$(dirname "$0")/.."

MAME="${MAME:-$HOME/mame-src/mame}"
ROMPATH="${ROMPATH:-$HOME/mame/roms}"
SECS="${1:-11}"
SNDRAM_FRAME="${2:-660}"
PSG_OUT="traces/sound_psg_oracle.bin"
RAM_OUT="traces/sound_ram_oracle.bin"
PSG_RAW="${PSG_RAW:-/tmp/wbml_snlog_raw.bin}"
# NOTE: MAME's WBML_SNDRAM hook writes to a HARDCODED /tmp/mame_sndram.bin (the env var
# only enables it), so read the RAM oracle from there.
RAM_RAW="${RAM_RAW:-/tmp/mame_sndram.bin}"

if [ ! -x "$MAME" ]; then
    echo "capture_sound_oracle: MAME not found at $MAME (set \$MAME to your patched build)" >&2
    exit 1
fi
mkdir -p traces

rm -f "$PSG_RAW" "$RAM_RAW"
WBML_SNLOG="$PSG_RAW" WBML_SNDRAM="$RAM_RAW" WBML_SNDRAM_FRAME="$SNDRAM_FRAME" \
    "$MAME" wbml -rompath "$ROMPATH" -video soft -sound none -nothrottle \
    -seconds_to_run "$SECS" >/dev/null 2>&1 || true

rc=0
[ -s "$PSG_RAW" ] || { echo "capture_sound_oracle: MAME produced no $PSG_RAW (WBML_SNLOG patched in?)" >&2; rc=1; }
[ -s "$RAM_RAW" ] || { echo "capture_sound_oracle: MAME produced no $RAM_RAW (WBML_SNDRAM patched in?)" >&2; rc=1; }
[ $rc -eq 0 ] || exit 1

cp "$PSG_RAW" "$PSG_OUT"
cp "$RAM_RAW" "$RAM_OUT"
python3 -c "
import os
n_psg = os.path.getsize('traces/sound_psg_oracle.bin')//16
n_ram = os.path.getsize('traces/sound_ram_oracle.bin')
print('capture_sound_oracle: wrote %d PSG writes + %d-byte sound RAM (frame %s) to traces/' % (n_psg, n_ram, '$SNDRAM_FRAME'))
"