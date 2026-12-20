#!/usr/bin/env bash
# setup: verify ROMs, import/decrypt, build, run non-ROM-gated tests.
# ROM-gated tests skip (and report a tally) without ROMs; a skip is not a pass.
set -euo pipefail
cd "$(dirname "$0")/.."

ZIP="${1:-wbml.zip}"
if [[ ! -f "$ZIP" ]]; then
    echo "setup: no ROM zip '$ZIP' in repo root; ROM-gated steps will be SKIPPED (not passed)." >&2
fi

cmake -B build -DCMAKE_BUILD_TYPE="${CFG:-RelWithDebInfo}" >/dev/null
cmake --build build -j"$(nproc)"

if [[ -f "$ZIP" ]]; then
    echo "== ROM import (verify + decrypt) =="
    ./build/romimport "$ZIP"
fi

echo "== tests =="
ctest --test-dir build --output-on-failure || true
