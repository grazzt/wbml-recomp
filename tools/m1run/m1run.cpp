// m1run — M1 execution driver: run the real WBML program on our runtime
// (System1 board + Z80 core) with the vblank IRQ delivered by a T-state frame
// clock, and capture per-frame RAM hashes.
//
// This is the empirical test of the M1 stack: board model + interpreter +
// interrupt timing + device behaviour, all together. ROM-gated (needs the
// staged decrypt images from tools/romimport); skips (77) without them.
//
// Usage: m1run [frames] [frame_period_tstates] [outfile]
//   frames          number of frames to run (default 600)
//   frame_period    T-states per frame / vblank IRQ cadence (default 66560)
//   outfile         per-frame hash log (default traces/m1run.log)
//
// Output: one line per frame: "frame workhash spritehash palettehash", plus a
// progress summary on stdout. A companion MAME capture (plugins/boot.lua)
// produces the same hash triple per frame for comparison.

#include "runtime/system1.h"
#include "z80/z80_core.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <map>
#include <algorithm>
#include <fstream>

static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// FNV-1a 32-bit over a RAM region (matches the MAME boot.lua hash so the two
// logs are directly comparable).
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
    int frames = argc > 1 ? atoi(argv[1]) : 600;
    uint64_t frame_period = argc > 2 ? strtoull(argv[2], nullptr, 0) : 66560;
    std::string outfile = argc > 3 ? argv[3] : "traces/m1run.log";

    auto opcodes = load_file("build/import/main_opcodes.bin");
    auto data = load_file("build/import/main_data.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        fprintf(stderr, "m1run: SKIP — no staged images in build/import (run romimport); a skip is not a pass\n");
        return 77;
    }

    runtime::System1 s1;
    s1.load_program(data, opcodes);
    s1.reset();
    z80::Bus bus = s1.make_bus();
    z80::Cpu cpu(&bus);
    cpu.reset();
    cpu.m_sys1_quirk = true;   // System 1 LS161 adjust_cycles quirk (matches MAME's effective Z80 rate)

    std::ofstream out(outfile);
    if (!out) { fprintf(stderr, "m1run: cannot open %s\n", outfile.c_str()); return 1; }

    // MAME's vblank IRQ comes from the screen device's vblank_begin timer.
    // Measured (WBML_IRQLOG, MAME 0.264 + local patch): vblank_begin fires at
    // exactly k*66560 T-states (k=1,2,...), period exactly 66560 — i.e. the
    // frame boundary, matching our default frame clock. The Lua frame notifier
    // samples at the same point (before the IRQ callback runs). arg8 overrides
    // the first-IRQ phase if a different alignment is ever needed.
    uint64_t irq_phase = argc > 8 ? strtoull(argv[8], nullptr, 0) : frame_period;
    uint64_t next_irq = irq_phase;
    std::string ramdir = argc > 9 ? argv[9] : "";   // per-frame work-RAM dump dir (optional)
    int frame = 0;
    uint64_t last_pc_report = 0;
    bool progressed_past_boot = false;
    int dbg = argc > 4 ? atoi(argv[4]) : 0;   // trace first N steps
    int trace_count = 0;
    int post_irq_left = 0;                    // post-IRQ window counter
    bool was_in_handler = false;
    uint64_t max_steps = argc > 5 ? strtoull(argv[5], nullptr, 0) : 0;  // 0 = unlimited
    std::string tracefile = argc > 6 ? argv[6] : "";   // per-instruction (tstate,pc) trace, first max_steps
    std::ofstream trace;
    if (!tracefile.empty()) { trace.open(tracefile); if (!trace) { fprintf(stderr, "m1run: cannot open trace %s\n", tracefile.c_str()); return 1; } }
    // watch mode: arg7 = frame number; during that frame, log every work-RAM write
    int watch_frame = argc > 7 ? atoi(argv[7]) : 0;   // 0 = off
    std::vector<uint8_t> watch_snap(0x1000, 0);
    uint64_t step_count = 0;
    std::map<uint16_t,int> hist;              // PC visit counts (stuck-loop finding)

    while (frame < frames) {
        if (max_steps && step_count >= max_steps) break;
        step_count++;
        // Fire the vblank IRQ at the frame boundary (T-state frame clock).
        // The core's take_interrupt acks it (HOLD_LINE: clears the line).
        if (cpu.m_tstates >= next_irq) {
            cpu.set_irq(z80::ASSERT_LINE);
            next_irq += frame_period;
            frame++;
            uint32_t w = fnv(s1, 0xC000, 0x1000);
            uint32_t sp = fnv(s1, 0xD000, 0x800);
            uint32_t p = fnv(s1, 0xD800, 0x800);
            out << frame << " " << w << " " << sp << " " << p
                << " t=" << cpu.m_tstates
                << " pc=" << std::hex << cpu.PC.w << " sp=" << cpu.SP.w
                << " af=" << cpu.AF.w << " bc=" << cpu.BC.w << " de=" << cpu.DE.w
                << " hl=" << cpu.HL.w << " ix=" << cpu.IX.w << " iy=" << cpu.IY.w
                << " iff1=" << cpu.IFF1 << std::dec << "\n";
            if (frame % 50 == 0) out.flush();
            // optional per-frame work-RAM dump (arg9 = dir): dumps/f<k>.bin
            if (!ramdir.empty()) {
                char path[512];
                snprintf(path, sizeof(path), "%s/f%d.bin", ramdir.c_str(), frame);
                if (FILE *g = fopen(path, "wb")) { fwrite(s1.work_ram().data(), 1, 0x1000, g); fclose(g); }
            }
        }
        if (dbg > 0 && trace_count < dbg) {
            uint16_t pc = cpu.PC.w;
            uint8_t b = opcodes[pc & 0xFFFF];
            printf("dbg %4d: PC=%04X op=%02X BC=%04X HL=%04X DE=%04X IFF1=%d\n", trace_count, pc, b, cpu.BC.w, cpu.HL.w, cpu.DE.w, cpu.IFF1);
            trace_count++;
        }
        uint16_t pre_pc = cpu.PC.w;
        if (trace.is_open()) trace << cpu.m_tstates << " " << std::hex << step_count << " " << cpu.PC.w << std::dec << "\n";
        bool do_watch = (watch_frame > 0 && frame == watch_frame);
        if (do_watch) watch_snap = s1.work_ram();
        cpu.step();
        if (do_watch) {
            auto &wr = s1.work_ram();
            for (int i = 0; i < 0x1000; i++) {
                if (wr[i] != watch_snap[i]) {
                    printf("watch: f=%d t=%llu pc=%04X [%04X] %02X -> %02X\n",
                           frame, (unsigned long long)cpu.m_tstates, pre_pc, 0xC000 + i, watch_snap[i], wr[i]);
                    watch_snap[i] = wr[i];
                }
            }
        }
        hist[cpu.PC.w]++;
        // post-IRQ window: when the CPU enters the handler region, log next N PCs
        bool in_handler = (cpu.PC.w >= 0x0038 && cpu.PC.w < 0x0160);
        if (in_handler && !was_in_handler && post_irq_left <= 0) post_irq_left = 150;
        was_in_handler = in_handler;
        if (post_irq_left > 0) {
            printf("irq %3d: PC=%04X BC=%04X HL=%04X SP=%04X IFF1=%d\n",
                   150 - post_irq_left, cpu.PC.w, cpu.BC.w, cpu.HL.w, cpu.SP.w, cpu.IFF1);
            post_irq_left--;
        }

        // progress signal: once the PC leaves the reset/init region and reaches
        // the main-loop / IRQ-handler area, the boot succeeded.
        if (!progressed_past_boot && cpu.PC.w >= 0x0f00 && cpu.PC.w <= 0x1fff)
            progressed_past_boot = true;

        if (cpu.m_tstates - last_pc_report > frame_period * 5) {
            last_pc_report = cpu.m_tstates;
        }
    }
    out.close();

    // Top-40 most-visited PCs over the whole run: a stuck loop dominates.
    {
        std::vector<std::pair<int,uint16_t>> v;
        for (auto &kv : hist) v.push_back({kv.second, kv.first});
        std::sort(v.begin(), v.end(), [](auto&a, auto&b){ return a.first > b.first; });
        printf("m1run: top PC hot-spots (visits, pc):\n");
        for (int i = 0; i < 40 && i < (int)v.size(); i++)
            printf("  %8d  %04X\n", v[i].first, v[i].second);
        // key-PC probe: game-loop / sync-spin / handler landmarks
        struct { uint16_t pc; const char *what; } keys[] = {
            {0x0038, "vblank handler"}, {0x00C5, "handler RET"},
            {0x0341, "checksum loop"}, {0x0FE3, "wait-B spin"}, {0x1041, "wait-1 spin"},
            {0x1B2D, "main loop"}, {0x1B32, "after first sync"}, {0x0187, "irq subsystem"},
            {0x0161, "sprite ldir"}, {0x03AB, "handler tail-jump A"}, {0x03B1, "handler tail-jump B"},
        };
        printf("m1run: key PCs:\n");
        for (auto &k : keys) printf("  %04X %-22s %10d\n", k.pc, k.what, hist[k.pc]);
    }

    printf("m1run: ran %d frames (frame_period=%llu), final PC=%04X SP=%04X I=%02X IM=%d IFF1=%d halted=%d tstates=%llu\n",
           frame, (unsigned long long)frame_period, cpu.PC.w, cpu.SP.w, cpu.I, cpu.IM, cpu.IFF1, cpu.halted,
           (unsigned long long)cpu.m_tstates);
    printf("m1run: progressed_past_boot=%s\n", progressed_past_boot ? "yes" : "NO");
    return 0;
}
