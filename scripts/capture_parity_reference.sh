#!/usr/bin/env bash
# Capture the MAME 0.264 work-RAM hash parity reference used by tests/test_parity.
#
# Requires the DEV-ONLY MAME build carrying the WBML_IRQLOG hook (~/mame-src/mame).
# MAME is the behavioural oracle here — test/trace only, never linked into the recomp.
#
# Output: traces/mame_parity_reference.log — one "<frame> <hash_decimal>" line per
# vblank. The hook FNV-1a hashes work RAM (0xC000-0xCFFF) at each vblank, identical to
# tools/m1run. Our frame k (k>=1) work hash must equal MAME frame k-1 (fixed -1 offset:
# MAME frame 0 is the boot frame).
#
# Usage: scripts/capture_parity_reference.sh [seconds_to_run]
set -euo pipefail
cd "$(dirname "$0")/.."

MAME="${MAME:-$HOME/mame-src/mame}"
ROMPATH="${ROMPATH:-.}"
SECS="${1:-14}"
OUT="traces/mame_parity_reference.log"
IRQLOG="${IRQLOG:-/tmp/irqlog.txt}"

if [ ! -x "$MAME" ]; then
    echo "capture_parity_reference: MAME not found at $MAME (set \$MAME to your patched build)" >&2
    exit 1
fi

rm -f "$IRQLOG"
WBML_IRQLOG=1 "$MAME" wbml -rompath "$ROMPATH" -video soft -sound none -nothrottle \
    -seconds_to_run "$SECS" >/dev/null 2>&1 || true

if [ ! -f "$IRQLOG" ]; then
    echo "capture_parity_reference: MAME produced no $IRQLOG (is WBML_IRQLOG patched in?)" >&2
    exit 1
fi

IRQLOG="$IRQLOG" OUT="$OUT" python3 -c "
import os
irqlog=os.environ['IRQLOG']; out=os.environ['OUT']
lines=[]
for l in open(irqlog):
    p=l.split()
    if len(p)>=5 and p[0].isdigit():
        lines.append((int(p[0]), int(p[4],16)))
lines.sort()
with open(out,'w') as o:
    o.write('# MAME 0.264 work-RAM (0xC000-0xCFFF) FNV-1a hash per vblank frame.\n')
    o.write('# Captured via WBML_IRQLOG=1 (dev-only MAME patch). Format: <frame> <hash_decimal>\n')
    o.write('# Our m1run/test_parity frame k (k>=1) work hash must equal MAME frame k-1.\n')
    for f,h in lines: o.write('%d %d\n' % (f,h))
print('capture_parity_reference: wrote %d frames (%d..%d) to %s' % (len(lines), lines[0][0], lines[-1][0], out))
"