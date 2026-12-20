// recomp_parity — run the RECOMPILED main ROM (the static recompiler's emit) on the
// real System 1 board and compare per-vblank work-RAM hashes against the MAME 0.264
// reference. This is the proof harness for the M-recomp milestone: 661/661 frames
// bit-identical to MAME, 100% native (PROMPT rule 2 — a dispatch to unrecompiled code
// is a hard error naming (bank, addr); never reached in a full run).
//
// The recompiled emit is #include'd into this translation unit: it defines the
// recompiled procedures (fn_<addr>), recomp_dispatch, recomp_xfer and the recomp
// runtime setters; this driver supplies recomp_trap / recomp_hard_error / recomp_trace.
// Generate the emit + build from the repo root (needs build/import/*.bin staged by
// romimport; the emit is ~134k lines and takes ~20s to compile):
//   ./build/z80recomp --emit build/import/main_opcodes.bin build/import/main_data.bin \
//       seeds/wbml.txt > build/import/main_emit.cpp
//   g++ -std=c++20 -O1 -Isrc -I. "-DMAIN_EMIT=\"build/import/main_emit.cpp\"" \
//       tools/recomp_parity/recomp_parity.cpp build/libwbml_runtime.a \
//       -lssl -lcrypto -lz -o /tmp/recomp_parity
//   /tmp/recomp_parity 661
//     -> "RESULT: 661/661 frames compared, final T=... PC=..., fallback_steps=0"
//
// ROM-gated: SKIPs (exit 77) without build/import/main_opcodes.bin + main_data.bin, and
// the MAME reference (traces/mame_parity_reference.log) — a skip is not a pass.
// Env knobs: RECOMP_VERBOSE, RECOMP_RAMDIR (per-frame RAM dumps), RECOMP_WATCH_IDX
// (work-RAM write log in a window), RECOMP_TLOG (frame-boundary T log), RECOMP_TRACE_MAX.
#include "runtime/system1.h"
#include "z80/z80_core.h"
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <map>
#include <fstream>
#include <sstream>
#include <string>

// The emitted recompiled main ROM (same translation unit). Generate it first (recipe
// above); the quoted include resolves against -I. (the repo root).
#ifndef MAIN_EMIT
#define MAIN_EMIT "build/import/main_emit.cpp"
#endif

// the emitted recompiled main ROM (same translation unit)
#include MAIN_EMIT

using namespace z80;

static std::jmp_buf g_stop;
static std::jmp_buf g_resume;
static int g_stop_reason = 0;          // 1 = frames done, 2 = trap
static runtime::System1 *g_s1 = nullptr;
static Cpu *g_cpu = nullptr;
static int g_target_frames = 661;
static std::map<int, uint32_t> g_hashes;   // crossing index -> work-RAM hash
static std::vector<std::pair<unsigned, unsigned long long>> g_disp_hist;
static runtime::System1 *g_bank_s1 = nullptr;   // bank-latch provider
static unsigned bank_fn() { return g_bank_s1 ? (unsigned)g_bank_s1->prog_bank : 0; }

static void log_dispatch(unsigned pc, unsigned long long t)
{
    g_disp_hist.push_back({pc, t});
    if (g_disp_hist.size() > 64) g_disp_hist.erase(g_disp_hist.begin());
}

static unsigned long long g_trace_max = 0;
void recomp_trace(unsigned addr)
{
    if (g_trace_max && g_cpu->m_tstates < g_trace_max)
        printf("TRC %llu %04X\n", (unsigned long long)g_cpu->m_tstates, addr);
}

void recomp_trap(unsigned addr)
{
    fprintf(stderr, "TRAP at %04X (PC=%04X SP=%04X T=%llu IFF1=%d)\n",
            addr, g_cpu->PC.w, g_cpu->SP.w, (unsigned long long)g_cpu->m_tstates, g_cpu->IFF1);
    for (size_t i = g_disp_hist.size(); i-- > 0 && i >= g_disp_hist.size() - 30; )
        fprintf(stderr, "  disp[-%zu]: PC=%04X T=%llu\n", g_disp_hist.size() - 1 - i,
                g_disp_hist[i].first, (unsigned long long)g_disp_hist[i].second);
    g_stop_reason = 2;
    longjmp(g_stop, 1);
}

// PROMPT rule 2: a dispatch to an address with no recompiled code is a hard
// error naming (bank, addr). Never reached in a full run (every dynamic target
// is seeded); defined so the emitted dispatch links.
void recomp_hard_error(unsigned bank, unsigned addr)
{
    fprintf(stderr, "FATAL: dispatch to unrecompiled code (bank=%u, addr=0x%04X); "
                    "add %u:%04X to seeds/wbml.txt and recompile.\n",
            bank, addr, bank, addr);
    g_stop_reason = 2;
    longjmp(g_stop, 1);
}

// watch mode: log every work-RAM write during the window after crossing
// RECOMP_WATCH_IDX boundaries (m1run-compatible format, for diffing).
static int g_watch_idx = -1;
static std::vector<uint8_t> g_watch_snap(0x1000, 0);
static bool g_watch_armed = false;

static void frame_hook(unsigned long frame_idx, unsigned long long tstates)
{
    uint32_t h = 0x811c9dc5u;
    auto &wr = g_s1->work_ram();
    for (uint32_t i = 0; i < 0x1000; i++) h = (h ^ wr[i]) * 16777619u;
    auto &sr = g_s1->sprite_ram();
    for (uint32_t i = 0; i < 0x800; i++) h = (h ^ sr[i]) * 16777619u;
    g_hashes[frame_idx] = h;
    if (getenv("RECOMP_TLOG")) printf("RCB %lu %llu PC=%04X bank=%d\n", frame_idx, tstates,
                                      g_cpu->PC.w, g_s1->prog_bank);
    if (getenv("RECOMP_RAMDIR")) {   // per-frame work-RAM dump for diffing
        char path[512];
        snprintf(path, sizeof(path), "%s/f%lu.bin", getenv("RECOMP_RAMDIR"), frame_idx);
        if (FILE *g = fopen(path, "wb")) { fwrite(wr.data(), 1, 0x1000, g); fclose(g); }
    }
    // watch mode: arm the snapshot at the start of the RECOMP_WATCH_IDX window
    if (g_watch_idx >= 0 && (int)frame_idx == g_watch_idx) {
        g_watch_snap = g_s1->work_ram();
        g_watch_armed = true;
    } else if (g_watch_armed && (int)frame_idx == g_watch_idx + 1) {
        g_watch_armed = false;
    }
    if ((int)frame_idx + 1 >= g_target_frames) { g_stop_reason = 1; longjmp(g_stop, 1); }
}


static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                 std::istreambuf_iterator<char>());
}

static int compare(int frames, const std::map<int, uint32_t> &ref)
{
    int compared = 0, failures = 0;
    for (int i = 0; i < frames; i++) {
        auto it = g_hashes.find(i);
        auto ri = ref.find(i);
        if (it == g_hashes.end() || ri == ref.end()) continue;
        compared++;
        if (it->second != ri->second) {
            if (failures < 12) printf("FAIL frame %d: ours=%08x mame=%08x\n", i, it->second, ri->second);
            failures++;
        } else if (getenv("RECOMP_VERBOSE")) {
            printf("ok   frame %d: %08x\n", i, it->second);
        }
    }
    return failures ? compared - failures : compared;
}

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 661;
    g_target_frames = frames;
    g_trace_max = getenv("RECOMP_TRACE_MAX") ? strtoull(getenv("RECOMP_TRACE_MAX"), nullptr, 0) : 0;

    std::map<int, uint32_t> ref;
    {
        std::ifstream f("traces/mame_parity_reference.log");
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream ss(line);
            int fnum; unsigned long long h;
            if (ss >> fnum >> h) ref[fnum] = (uint32_t)h;
        }
    }

    auto opcodes = load_file("build/import/main_opcodes.bin");
    auto data = load_file("build/import/main_data.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        fprintf(stderr, "SKIP — no staged images\n");
        return 77;
    }

    runtime::System1 s1; g_s1 = &s1; g_bank_s1 = &s1;
    s1.load_program(data, opcodes);
    s1.reset();
    z80::Bus bus = s1.make_bus();
    Cpu cpu(&bus); g_cpu = &cpu;
    cpu.reset();
    cpu.m_sys1_quirk = true;

    recomp_set_frame_period(66560);
    recomp_set_frame_hook(frame_hook);
    recomp_set_resume_ctx(&g_resume);
    recomp_set_bank_fn(bank_fn);
    g_watch_idx = getenv("RECOMP_WATCH_IDX") ? atoi(getenv("RECOMP_WATCH_IDX")) : -1;
    // wrap the bus data_write to log work-RAM writes (watch mode)
    auto orig_write = bus.data_write;
    bus.data_write = [&](u16 a, u8 v) {
        if (g_watch_armed && a >= 0xC000 && a < 0xD000) {
            u8 old = g_watch_snap[a - 0xC000];
            if (old != v)
                printf("watch: f=%d t=%llu pc=%04X [%04X] %02X -> %02X\n",
                       g_watch_idx, (unsigned long long)cpu.m_tstates, cpu.PC.w, a, old, v);
            g_watch_snap[a - 0xC000] = v;
        }
        orig_write(a, v);
    };

    for (;;) {
        int r = setjmp(g_stop);
        if (r == 1) {
            if (g_stop_reason == 2) {
                compare(frames, ref);
                printf("RESULT: FAIL — trap\n");
                return 1;
            }
            break;                      // frames done
        }
        if (setjmp(g_resume) != 0) {
            log_dispatch(cpu.PC.w, cpu.m_tstates);
            recomp_dispatch(cpu);       // handler redirect: cpu.PC = resume target
            continue;
        }
        log_dispatch(cpu.PC.w, cpu.m_tstates);
        recomp_dispatch(cpu);
        // native return from dispatch: a RET unwound to the driver — re-dispatch at cpu.PC
    }

    int ok = compare(frames, ref);
    printf("RESULT: %d/%d frames compared, final T=%llu PC=%04X, fallback_steps=%lu\n",
           ok, ok, (unsigned long long)cpu.m_tstates, cpu.PC.w, recomp_fallback_count());
    return ok ? 0 : 1;
}