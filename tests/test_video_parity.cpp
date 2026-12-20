// test_video_parity — M1<->M2 bridge gate: our runtime's video memory must match MAME.
//
// Runs our runtime (System1 + Z80) to vblank frame 661 (== MAME screen frame 660, the
// fixed -1 offset verified by the work-RAM parity gate) and compares the board's work
// RAM, VRAM, palette RAM and sprite RAM byte-for-byte against MAME's WBML_PIXDUMP
// captures (wram/vram/pal/spr_dump.bin).
//
// Why this matters: test_video proves the renderer is bit-identical to MAME given MAME's
// own VRAM. This gate proves our runtime *produces* that same VRAM — together they mean
// the renderer renders the live game identically to MAME end-to-end. It specifically
// guards the VRAM windowing (videoram_bank) and video-memory writes, which the work-RAM
// parity gate does not cover.
//
// SKIPs (exit 77) when the staged images or MAME dumps are absent (game-derived). A skip
// is not a pass. FAILS (exit 1) on any byte divergence.
#include "runtime/system1.h"
#include "z80/z80_core.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <fstream>
#include <string>

static std::vector<uint8_t> load_file(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv) {
    std::string importdir = argc > 1 ? argv[1] : "build/import";
    int target = argc > 2 ? atoi(argv[2]) : 661;   // our frame == MAME frame 660

    auto opcodes = load_file(importdir + "/main_opcodes.bin");
    auto data    = load_file(importdir + "/main_data.bin");
    auto mame_wram = load_file("/tmp/wram_dump.bin");
    auto mame_vram = load_file("/tmp/vram_dump.bin");
    auto mame_pal  = load_file("/tmp/pal_dump.bin");
    auto mame_spr  = load_file("/tmp/spr_dump.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000 ||
        mame_wram.size() < 0x1000 || mame_vram.size() < 0x4000 ||
        mame_pal.size() < 0x800 || mame_spr.size() < 0x800) {
        printf("test_video_parity: SKIP - staged images or MAME dumps absent "
               "(run romimport + MAME WBML_PIXDUMP=1; a skip is not a pass)\n");
        return 77;
    }

    runtime::System1 s1;
    s1.load_program(data, opcodes);
    s1.reset();
    z80::Bus bus = s1.make_bus();
    z80::Cpu cpu(&bus);
    cpu.reset();
    cpu.m_sys1_quirk = true;

    const uint64_t frame_period = 66560;
    uint64_t next_irq = frame_period, step_count = 0;
    int frame = 0;
    bool dumped = false;
    while (frame < target) {
        if (++step_count > 60000000ull) { printf("test_video_parity: FAIL - step limit at frame %d\n", frame); return 1; }
        if (cpu.m_tstates >= next_irq) {
            cpu.set_irq(z80::ASSERT_LINE);
            next_irq += frame_period;
            frame++;
            if (frame == target) { dumped = true; break; }   // capture at the vblank boundary, before the handler runs
        }
        cpu.step();
    }
    if (!dumped) { printf("test_video_parity: FAIL - did not reach frame %d\n", target); return 1; }

    struct Region { const char *name; const std::vector<uint8_t> &ours; const std::vector<uint8_t> &mame; size_t n; };
    Region regions[] = {
        {"work", s1.work_ram(),    mame_wram, 0x1000},
        {"vram", s1.videoram(),    mame_vram, 0x4000},
        {"pal",  s1.palette_ram(), mame_pal,  0x800},
        {"spr",  s1.sprite_ram(),  mame_spr,  0x800},
    };
    int failures = 0;
    for (auto &r : regions) {
        size_t diff = 0;
        for (size_t i = 0; i < r.n; i++) if (r.ours[i] != r.mame[i]) {
            if (diff < 4) printf("  %s[%zu]: ours=%02x mame=%02x\n", r.name, i, r.ours[i], r.mame[i]);
            diff++;
        }
        if (diff) { printf("FAIL: %s differs in %zu/%zu bytes\n", r.name, diff, r.n); failures++; }
        else      printf("  %s: %zu/%zu bytes match MAME\n", r.name, r.n, r.n);
    }
    if (failures) { printf("test_video_parity: FAIL - runtime video memory diverges from MAME at frame %d\n", target); return 1; }
    printf("test_video_parity: PASS - runtime work/VRAM/palette/sprite RAM byte-identical to MAME 0.264 at frame %d\n", target);
    return 0;
}