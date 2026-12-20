// sound_emit_ns — translation-unit wrapper for the recompiled SOUND CPU emit.
//
// The emit is generated with `z80recomp --emit --sound-cpu --emit-ns soundcpu`,
// which wraps its whole runtime (dispatch, T-state stop, resume context, the
// fn_<addr> procedures, the platform-hook declarations) in `namespace soundcpu`
// so it can link alongside the MAIN emit (included into wbml_host_recompiled.cpp)
// in one binary without symbol collisions. This wrapper exists so CMake can list
// it as a plain source; the generated file itself lives in build/import.
//
// Generate (needs build/import/sound.bin staged by romimport):
//   ./build/z80recomp --emit --sound-cpu --emit-ns soundcpu \
//       build/import/sound.bin build/import/sound.bin seeds/sound.txt \
//       > build/import/sound_emit_ns.cpp
#ifndef SOUND_EMIT
#define SOUND_EMIT "build/import/sound_emit_ns.cpp"
#endif
#include SOUND_EMIT