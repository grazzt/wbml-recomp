#!/usr/bin/env bash
# build_recompiled — one-command build of the shipped-build core (wbml_host_recompiled):
# stage the decrypted ROMs, generate the statically recompiled emit, and build the host.
#
# This is the romimport -> recompile -> build pipeline (HANDOFF Next steps item 4). It is
# ROM-gated: it needs wbml.zip in the repo root (or already-staged build/import/*.bin).
# The recompiled host runs the z80recomp emit on the System 1 board + presents the M2
# renderer's video through SDL3 — the interpreter loop is never called (PROMPT rule 2).
#
# Usage: scripts/build_recompiled.sh
set -euo pipefail
cd "$(dirname "$0")/.."

# 1. Base tools (romimport, z80recomp) — configure + build if not present.
if [ ! -x build/romimport ] || [ ! -x build/z80recomp ]; then
    cmake -B build . >/dev/null
    cmake --build build --target romimport z80recomp -j8 >/dev/null
fi

# 2. Stage the decrypted ROM images (skip if already present).
if [ ! -f build/import/main_opcodes.bin ]; then
    [ -f wbml.zip ] || { echo "build_recompiled: need wbml.zip in the repo root (or staged build/import/*.bin)" >&2; exit 1; }
    ./build/romimport wbml.zip
fi

# 3. Generate the statically recompiled emits (~134k + ~6k lines; ~20s to compile later).
./build/z80recomp --emit build/import/main_opcodes.bin build/import/main_data.bin \
    seeds/wbml.txt > build/import/main_emit.cpp
echo "build_recompiled: main emit generated ($(wc -l < build/import/main_emit.cpp) lines)"
# Sound-CPU emit: the plain one (tools/soundparity) + the namespace-wrapped one the
# host links as a separate TU (namespace soundcpu — no symbol collisions with main).
./build/z80recomp --emit --sound-cpu build/import/sound.bin build/import/sound.bin \
    seeds/sound.txt > build/import/sound_emit.cpp
./build/z80recomp --emit --sound-cpu --emit-ns soundcpu build/import/sound.bin \
    build/import/sound.bin seeds/sound.txt > build/import/sound_emit_ns.cpp
echo "build_recompiled: sound emits generated ($(wc -l < build/import/sound_emit_ns.cpp) lines ns)"

# 4. Build the recompiled host (SDL3 video + input + co-scheduled PSG audio). The
#    emits' pre-existing benign warnings (unused fn_<addr>, fn_4503 bounded tail-call)
#    are filtered for readability.
cmake -B build-host -DWBML_BUILD_HOST=ON -DWBML_HOST_RECOMPILED=ON . >/dev/null
cmake --build build-host --target wbml_host_recompiled -j8 2>&1 \
    | grep -vE "warning:|note:|fn_[0-9]+\(|infinite recursion|recursive call|^\s*\^|^\s*~|\|" | tail -3

echo "build_recompiled: OK -> build-host/src/host/wbml_host_recompiled"
echo "  run headless:  SDL_VIDEO_DRIVER=dummy ./build-host/src/host/wbml_host_recompiled 300 --wav /tmp/h.wav"
echo "  (expect: last frame non-black px ~113842, fallback_steps=0, psg_writes > 0)"
echo "  run interactive (video + audio): ./build-host/src/host/wbml_host_recompiled"