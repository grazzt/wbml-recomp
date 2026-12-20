# Tests. ROM-gated tests skip (and report) when ROMs are absent; a skip is not a pass.
# CTest treats exit code 77 as a skip (SKIP_RETURN_CODE default).

# --- MAME Z80 core oracle (DEV-ONLY; generated from pinned MAME, BSD-3) ---
# Used as the behavioural reference for differential-testing our own Z80 core.
add_library(mame_z80_oracle STATIC oracle/mame_z80_oracle.cpp)
target_include_directories(mame_z80_oracle PUBLIC oracle)

# Oracle smoke test: runs a known instruction sequence and checks the result
# against MAME's documented behaviour (validates the extraction itself).
add_executable(test_oracle_smoke oracle/test_oracle_smoke.cpp)
target_link_libraries(test_oracle_smoke PRIVATE mame_z80_oracle)
add_test(NAME oracle_smoke COMMAND test_oracle_smoke)

# --- Decrypt gate: runtime MC-8123 port vs verbatim MAME oracle ---
add_executable(test_decrypt test_decrypt.cpp)
target_link_libraries(test_decrypt PRIVATE wbml_runtime ZLIB::ZLIB)
target_include_directories(test_decrypt PRIVATE tests src)

# ROM-gated: WBML_ROMS points at the user's wbml.zip (set via -DWBML_ROMS=...).
# If unset/missing, test_decrypt exits 77 -> CTest reports SKIP (not a pass).
add_test(NAME decrypt_gate COMMAND test_decrypt "${WBML_ROMS}")
set_tests_properties(decrypt_gate PROPERTIES SKIP_RETURN_CODE 77)

# --- Z80 flag tables vs independent first-principles facts (no ROM needed) ---
add_executable(test_z80_flags test_z80_flags.cpp)
target_link_libraries(test_z80_flags PRIVATE wbml_runtime)
target_include_directories(test_z80_flags PRIVATE src)
add_test(NAME z80_flags COMMAND test_z80_flags)

# --- Z80 differential test: our core vs MAME oracle (no ROM needed) ---
add_executable(test_z80_diff diff/test_z80_diff.cpp)
target_link_libraries(test_z80_diff PRIVATE mame_z80_oracle wbml_runtime)
target_include_directories(test_z80_diff PRIVATE src tests)
add_test(NAME z80_diff COMMAND test_z80_diff)

# --- M1 runtime core: memory map, banking, RAM, reset-vector execution (ROM-gated) ---
add_executable(test_runtime test_runtime.cpp)
target_link_libraries(test_runtime PRIVATE wbml_runtime)
target_include_directories(test_runtime PRIVATE src)
add_test(NAME runtime_gate COMMAND test_runtime "${CMAKE_SOURCE_DIR}/build/import")
set_tests_properties(runtime_gate PROPERTIES SKIP_RETURN_CODE 77)

# --- M1 parity gate: 661-frame work-RAM hash parity vs MAME 0.264 (ROM-gated) ---
# Runs our runtime with m1run's T-state frame clock and compares the per-frame work-RAM
# FNV-1a hash against the captured MAME oracle reference (traces/mame_parity_reference.log,
# via scripts/capture_parity_reference.sh). FAILS (exit 1) on any divergent frame; SKIPs
# (exit 77) when the staged images or the reference are absent. A skip is not a pass.
add_executable(test_parity test_parity.cpp)
target_link_libraries(test_parity PRIVATE wbml_runtime)
target_include_directories(test_parity PRIVATE src)
add_test(NAME parity_gate COMMAND test_parity "${CMAKE_SOURCE_DIR}/build/import" "${CMAKE_SOURCE_DIR}/traces/mame_parity_reference.log" 661)
set_tests_properties(parity_gate PROPERTIES SKIP_RETURN_CODE 77)

# --- M2 video renderer gate: renderer vs MAME 0.264 WBML_PIXDUMP ground truth ---
# Feeds our C++ renderer MAME's exact video-memory dumps (VRAM/palette/sprite RAM) and
# the frame-660 PIXDUMP, then compares fg/bg/spr/final per pixel. Verifies the renderer
# against MAME independent of the recomp's own VRAM parity. SKIPs (77) when the MAME
# dumps / PIXDUMP are absent (game-derived, not committed). A skip is not a pass.
add_executable(test_video test_video.cpp)
target_link_libraries(test_video PRIVATE wbml_runtime)
target_include_directories(test_video PRIVATE src)
add_test(NAME video_gate COMMAND test_video "${CMAKE_SOURCE_DIR}/build/import")
set_tests_properties(video_gate PROPERTIES SKIP_RETURN_CODE 77)

# --- M2 bridge gate: runtime video memory (work/VRAM/palette/sprite RAM) == MAME at frame 661 ---
# Runs our runtime to vblank frame 661 (== MAME screen frame 660) and compares the board's
# work/VRAM/palette/sprite RAM byte-for-byte against MAME's WBML_PIXDUMP captures. Guards
# the VRAM windowing + video-memory writes that the work-RAM parity gate does not cover.
# SKIPs (77) when staged images or MAME dumps are absent. A skip is not a pass.
add_executable(test_video_parity test_video_parity.cpp)
target_link_libraries(test_video_parity PRIVATE wbml_runtime)
target_include_directories(test_video_parity PRIVATE src)
add_test(NAME video_parity_gate COMMAND test_video_parity "${CMAKE_SOURCE_DIR}/build/import")
set_tests_properties(video_parity_gate PROPERTIES SKIP_RETURN_CODE 77)

# --- M3 SN76489A PSG unit gate: reset state, volume table, tone/noise periods, sample output ---
# Pure unit test (no ROM). Verifies the PSG replication against the chip spec / MAME's
# volume table + sega freq-0->0x400 rule; a transcription bug in sn76489.cpp fails it.
add_executable(test_sn76489 test_sn76489.cpp)
target_link_libraries(test_sn76489 PRIVATE wbml_runtime)
target_include_directories(test_sn76489 PRIVATE src)
add_test(NAME sn76489_gate COMMAND test_sn76489)

# --- M3 sound gate: PSG-output + sound-CPU-state parity vs MAME 0.264 (ROM-gated) ---
# Runs tools/soundrun (main+sound dual-CPU scheduler) for 661 frames (== MAME screen frame
# 660) and diffs the PSG write DATA stream + sound-CPU RAM $8000-$806F against the MAME
# oracles captured by scripts/capture_sound_oracle.sh. FAILS (exit 1) on any divergence;
# SKIPs (exit 77) when the staged images or the oracles are absent. A skip is not a pass.
# $<TARGET_FILE:soundrun> makes soundrun a build dependency of this test.
add_executable(test_sound test_sound.cpp)
target_include_directories(test_sound PRIVATE src)
add_test(NAME sound_gate COMMAND test_sound
    "${CMAKE_SOURCE_DIR}/build/import"
    "${CMAKE_SOURCE_DIR}/traces/sound_psg_oracle.bin"
    "${CMAKE_SOURCE_DIR}/traces/sound_ram_oracle.bin"
    "$<TARGET_FILE:soundrun>")
set_tests_properties(sound_gate PROPERTIES SKIP_RETURN_CODE 77)

# --- Z80 decode gate: instruction length + control-flow + target for hand-assembled ---
# vectors (no ROM). Verifies the static-recompiler decoder's length (CFG alignment)
# and branch/call/ret/rst targets, incl. the IX/IY DD CB <disp> <op> encoding. A
# mis-decode fails it. Pure unit test.
add_executable(test_z80_decode test_z80_decode.cpp)
target_link_libraries(test_z80_decode PRIVATE z80_decode)
add_test(NAME z80_decode_gate COMMAND test_z80_decode)

# --- M-recomp runtime gate: the emitted C++ must EXECUTE identically to the interpreter ---
# Emits a hand-assembled procedure via z80recomp --emit, compiles it against
# src/z80/z80_core.cpp with the host g++, runs it, and diffs the final architectural
# state vs the reference interpreter. FAILS on any mis-emission; SKIPs (77) with no g++.
add_executable(test_z80_emit test_z80_emit.cpp)
target_include_directories(test_z80_emit PRIVATE src)
add_test(NAME z80_emit_gate COMMAND test_z80_emit
    "$<TARGET_FILE:z80recomp>"
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/src/z80/z80_core.cpp")
set_tests_properties(z80_emit_gate PROPERTIES SKIP_RETURN_CODE 77)
