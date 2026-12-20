#!/usr/bin/env bash
# mame_oracle.sh — run the PATCHED dev MAME (~/mame-src/mame, mame0264-dirty with
# the WBML_* trace hooks) headless for oracle traces / decrypt dumps.
#
# The hooks (WBML_PCLOG, WBML_FULLTRACE, WBML_TRACE, WBML_WTRACE, WBML_EXEC_CMD,
# WBML_PIXDUMP) fire reliably with this invocation. Do NOT force SDL_VIDEODRIVER=dummy
# (breaks OpenGL init); -video soft avoids any X/OpenGL dependency. See
# docs/falsified.md F5 for the investigation.
#
# Usage:
#   mame_oracle.sh <romdir> <seconds_to_run> [extra mame args...]
# Env (passed through to MAME): WBML_PCLOG, WBML_FULLTRACE, WBML_TRACE, WBML_WTRACE,
#   WBML_EXEC_CMD, WBML_PIXDUMP, and their frame-window vars.
# Output: the patched MAME writes dumps/decrypted_runtime.bin (WBML_PCLOG, frame 10),
#   /tmp/pchist.bin (frame>1500), /tmp/fulltrace.bin, etc. relative to CWD / /tmp.
set -euo pipefail
MAME="${MAME:-$HOME/mame-src/mame}"
ROMDIR="${1:?usage: mame_oracle.sh <romdir> <seconds> [extra args...]}"
SECS="${2:?usage: mame_oracle.sh <romdir> <seconds> [extra args...]}"
shift 2
exec env WBML_PCLOG="${WBML_PCLOG-1}" \
     "$MAME" wbml -rompath "$ROMDIR" -video soft -sound none -nothrottle \
     -seconds_to_run "$SECS" "$@"
