// vramdump — run our runtime (System1 + Z80) to a given vblank frame and dump the
// board's video-memory state (work RAM, VRAM, palette RAM, sprite RAM) so it can be
// compared against MAME's WBML_PIXDUMP captures (wram/vram/pal/spr_dump.bin).
//
// Used to verify M1<->M2 bridge parity: our runtime's VRAM/palette/sprite RAM must
// match MAME's at the aligned frame before the renderer (verified against MAME's own
// VRAM in test_video) can be trusted to render the live game from runtime state.
//
// Frame clock is identical to test_parity / m1run: vblank IRQ every 66560 T-states,
// m_sys1_quirk on. Our frame k corresponds to MAME frame k-1 (fixed -1 offset).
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
static void dump(const std::string &p, const uint8_t *d, size_t n) {
    if (FILE *f = fopen(p.c_str(), "wb")) { fwrite(d, 1, n, f); fclose(f); }
}

int main(int argc, char **argv) {
    std::string importdir = argc > 1 ? argv[1] : "build/import";
    int target = argc > 2 ? atoi(argv[2]) : 661;     // our frame (MAME frame-1)
    std::string outdir = argc > 3 ? argv[3] : "/tmp/recomp";

    auto opcodes = load_file(importdir + "/main_opcodes.bin");
    auto data    = load_file(importdir + "/main_data.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        printf("vramdump: SKIP - no staged images in %s\n", importdir.c_str());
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
    while (frame < target) {
        if (++step_count > 60000000ull) { printf("vramdump: FAIL - step limit at frame %d\n", frame); return 1; }
        if (cpu.m_tstates >= next_irq) {
            cpu.set_irq(z80::ASSERT_LINE);
            next_irq += frame_period;
            frame++;
            if (frame == target) {
                dump(outdir + "/wram.bin", s1.work_ram().data(), 0x1000);
                dump(outdir + "/vram.bin", s1.videoram().data(), 0x4000);
                dump(outdir + "/pal.bin",  s1.palette_ram().data(), 0x800);
                dump(outdir + "/spr.bin",  s1.sprite_ram().data(), 0x800);
                printf("vramdump: dumped frame %d state to %s (wram/vram/pal/spr)\n", frame, outdir.c_str());
                return 0;
            }
        }
        cpu.step();
    }
    printf("vramdump: FAIL - reached frame %d < target %d\n", frame, target);
    return 1;
}