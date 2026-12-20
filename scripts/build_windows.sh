#!/usr/bin/env bash
# Cross-compile the recompiled host (wbml_host_recompiled) for Windows x64 with
# MinGW-w64. Produces build-win/wbml_recompiled_win64.exe + bundles SDL3.dll.
#
# Prereqs:
#   - sudo apt install mingw-w64            (x86_64-w64-mingw32-g++)
#   - the generated emits present (run scripts/build_recompiled.sh first), i.e.
#     build/import/main_emit.cpp + build/import/sound_emit_ns.cpp
#   - SDL3 source fetched (a prior `cmake -B build-host ...` FetchContents it into
#     build-host/_deps/sdl3-src); otherwise download the SDL3 release tarball and
#     point SDL3_SRC at it.
#
# Rule-2 note: z80_interp.cpp (Cpu::step) and runtime/sound.cpp (SoundSubsystem,
# which calls step()) are deliberately NOT compiled/linked, so the shipped Windows
# binary contains no interpreter loop (nm-verified: no Cpu::step).
set -eu
cd "$(dirname "$0")/.."
TRIPLE=x86_64-w64-mingw32
SDL3_SRC=${SDL3_SRC:-build-host/_deps/sdl3-src}
mkdir -p build-win

# 1. CMake toolchain file for MinGW-w64.
cat > build-win/mingw-toolchain.cmake <<'EOF'
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
EOF

# 2. Build SDL3 (shared) for Windows from source.
cmake -S "$SDL3_SRC" -B build-win/sdl3 \
  -DCMAKE_TOOLCHAIN_FILE=build-win/mingw-toolchain.cmake \
  -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=ON -DSDL_STATIC=OFF
cmake --build build-win/sdl3 -j8

# 3. Compile host + runtime (no interpreter TU) and link the SDL3 import lib.
$TRIPLE-g++ -O2 -std=c++20 -static-libgcc -static-libstdc++ \
  -Isrc -I. -I"$SDL3_SRC/include" \
  src/host/wbml_host_recompiled.cpp src/host/sound_emit_ns.cpp \
  src/runtime/system1.cpp src/runtime/mc8123.cpp src/runtime/video.cpp \
  src/runtime/sn76489.cpp \
  src/z80/z80_core.cpp src/z80/z80_flags.cpp \
  build-win/sdl3/libSDL3.dll.a \
  -o build-win/wbml_recompiled_win64.exe

# 4. Bundle the SDL3 runtime DLL next to the exe.
cp build-win/sdl3/SDL3.dll build-win/SDL3.dll
echo "built build-win/wbml_recompiled_win64.exe (+ SDL3.dll)"
