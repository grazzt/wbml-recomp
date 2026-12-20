// test_parity — M1 completion gate: per-frame work-RAM hash parity vs MAME 0.264.
//
// ROM-gated: loads the staged decrypt images (build/import/main_opcodes.bin and
// main_data.bin). Skips (exit 77) if absent. Also loads a captured MAME reference
// (traces/mame_parity_reference.log, produced by scripts/capture_parity_reference.sh);
// skips (exit 77) if the reference is absent. A skip is not a pass.
//
// Runs OUR runtime (System1 board + Z80 core) for `frames` vblank-IRQ frames using the
// exact same T-state frame clock as tools/m1run, FNV-1a hashing work RAM (0xC000-0xCFFF)
// at each frame boundary. Our frame k work hash must equal MAME's frame k-1 hash
// (MAME's frame 0 is the boot frame; a fixed -1 offset, verified empirically).
//
// Falsifiable: if ANY compared frame's hash diverges from the MAME reference the gate
// FAILS (exit 1). Re-capture the reference only when the oracle behaviour intentionally
// changes; a regression in our core flips this gate red.

#include "runtime/system1.h"
#include "z80/z80_core.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <fstream>
#include <string>
#include <map>
#include <sstream>

static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// FNV-1a over a bus region — identical to tools/m1run's fnv().
static uint32_t fnv(runtime::System1 &s, uint16_t base, uint32_t len)
{
    uint32_t h = 0x811c9dc5u;
    for (uint32_t i = 0; i < len; i++)
        h = (h ^ s.data_read((uint16_t)(base + i))) * 16777619u;
    // widen: fold sprite RAM (0xD000-0xD7FF) too, matching the MAME irqlog hash.
    for (uint32_t i = 0; i < 0x800; i++)
        h = (h ^ s.data_read((uint16_t)(0xD000 + i))) * 16777619u;
    return h;
}

int main(int argc, char **argv)
{
    std::string importdir = (argc > 1) ? argv[1] : "build/import";
    std::string reffile   = (argc > 2) ? argv[2] : "traces/mame_parity_reference.log";
    int frames            = (argc > 3) ? atoi(argv[3]) : 600;
    const uint64_t frame_period = 66560;          // T-states per vblank (measured, MAME 0.264)
    const uint64_t max_steps    = 20000000ull;    // safety: a stuck loop fails rather than hangs

    auto opcodes = load_file(importdir + "/main_opcodes.bin");
    auto data    = load_file(importdir + "/main_data.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        printf("test_parity: SKIP — no staged images in %s (run tools/romimport first); a skip is not a pass\n",
               importdir.c_str());
        return 77;
    }

    std::map<int, uint32_t> ref;   // MAME frame -> work-RAM hash
    {
        std::ifstream f(reffile);
        if (!f) {
            printf("test_parity: SKIP — no MAME reference %s (run scripts/capture_parity_reference.sh); a skip is not a pass\n",
                   reffile.c_str());
            return 77;
        }
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream ss(line);
            int fnum; unsigned long long h;
            if (ss >> fnum >> h) ref[fnum] = (uint32_t)h;
        }
    }
    if (ref.empty()) { printf("test_parity: SKIP — empty reference %s; a skip is not a pass\n", reffile.c_str()); return 77; }

    runtime::System1 s1;
    s1.load_program(data, opcodes);
    s1.reset();
    z80::Bus bus = s1.make_bus();
    z80::Cpu cpu(&bus);
    cpu.reset();
    cpu.m_sys1_quirk = true;   // System 1 LS161 adjust_cycles quirk (matches MAME's effective Z80 rate)

    uint64_t next_irq = frame_period;
    uint64_t step_count = 0;
    int frame = 0, failures = 0, compared = 0;
    while (frame < frames) {
        if (++step_count > max_steps) {
            printf("test_parity: FAIL — step limit (%llu) reached at frame %d; program stuck?\n",
                   (unsigned long long)step_count, frame);
            return 1;
        }
        if (cpu.m_tstates >= next_irq) {
            cpu.set_irq(z80::ASSERT_LINE);
            next_irq += frame_period;
            frame++;
            uint32_t w = fnv(s1, 0xC000, 0x1000);
            auto it = ref.find(frame - 1);       // our frame k  <->  MAME frame k-1
            if (it != ref.end()) {
                compared++;
                if (it->second != w) {
                    if (failures < 12)
                        printf("FAIL: frame %d work-RAM hash ours=%u (0x%08x) mame=%u (0x%08x)\n",
                               frame, w, w, it->second, it->second);
                    failures++;
                }
            }
        }
        cpu.step();
    }

    if (!compared) { printf("test_parity: FAIL — no frames compared (reference too short?)\n"); return 1; }
    if (failures) {
        printf("test_parity: DIVERGENCE — %d/%d compared frames mismatch MAME 0.264\n", failures, compared);
        return 1;
    }
    printf("test_parity: PASS — %d/%d frames bit-identical work-RAM hash vs MAME 0.264\n",
           compared - failures, compared);
    return 0;
}