// sound parity harness: run the RECOMPILED sound CPU (sound.bin) against the
// SoundSubsystem interpreter over the identical sound memory map, with no
// external stimulus, to a common T-state limit, and compare work state.
//
// The recompiled sound code runs natively and only returns to the driver at a
// yield; the --sound-cpu emit's g_sound_stop_t T-state stop provides that yield
// at a controlled boundary. The interpreter is stepped to the same limit. Both
// execute the same instruction stream, so their pre-instruction T-state
// sequences coincide and the comparison is at a matching point.
#include "runtime/sound.h"
#include "z80/z80_core.h"
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>
#include <fstream>
#include <string>

// The emitted recompiled sound ROM. Generate it first, e.g.:
//   ./build/z80recomp --emit --sound-cpu build/import/sound.bin \
//       build/import/sound.bin seeds/sound.txt > build/import/sound_emit.cpp
// then build + run from the repo root (the quoted include resolves against -I.):
//   g++ -std=c++20 -O1 -Isrc -I. "-DSOUND_EMIT=\"build/import/sound_emit.cpp\"" \
//       tools/soundparity/soundparity.cpp build/libwbml_runtime.a \
//       -lssl -lcrypto -lz -o /tmp/soundparity
//   /tmp/soundparity 1000000    -> RESULT: PASS (recompiled sound CPU == interpreter)
#ifndef SOUND_EMIT
#define SOUND_EMIT "build/import/sound_emit.cpp"
#endif
#include SOUND_EMIT

using namespace z80;

static std::jmp_buf g_stop;
static std::jmp_buf g_resume;
static int g_stop_reason = 0;          // 2 = trap / hard error
static Cpu *g_ecpu = nullptr;

void recomp_trap(unsigned addr)
{
    fprintf(stderr, "TRAP at %04X (PC=%04X SP=%04X T=%llu)\n", addr, g_ecpu->PC.w,
            g_ecpu->SP.w, (unsigned long long)g_ecpu->m_tstates);
    g_stop_reason = 2;
    longjmp(g_stop, 1);
}
void recomp_hard_error(unsigned bank, unsigned addr)
{
    fprintf(stderr, "FATAL: dispatch to unrecompiled code (bank=%u, addr=0x%04X)\n", bank, addr);
    g_stop_reason = 2;
    longjmp(g_stop, 1);
}

static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv)
{
    unsigned long long limit = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1000000;
    unsigned long long mid_t = argc > 2 ? strtoull(argv[2], nullptr, 0) : 0;   // optional: inject stimulus at this T-state
    // Stimulus type (argv[3]): "nmi" (default, NMI vector 0x0066) or "irq" (IRQ via IM1 ->
    // 0x0038). The IRQ path exercises take_interrupt/IM1 -- the path the ED decode-drift
    // bug affected -- while NMI exercises take_nmi.
    bool use_irq = (argc > 3) && (std::strcmp(argv[3], "irq") == 0);

    auto sound = load_file("build/import/sound.bin");
    if (sound.size() != 0x8000) { fprintf(stderr, "SKIP - no staged sound.bin\n"); return 77; }

    // ---- interpreter side (SoundSubsystem) ----
    runtime::SoundSubsystem interp;
    interp.init(sound.data());
    interp.reset();
    std::vector<std::pair<int,uint8_t>> interp_psg;
    interp.on_psg_write = [&](int chip, uint8_t d){ interp_psg.push_back({chip,d}); };

    // ---- emit side: replicate the sound memory map on an independent bus ----
    std::vector<uint8_t> e_rom = sound;
    std::vector<uint8_t> e_ram(0x800, 0);
    runtime::Sn76489a e_sn[2];
    uint8_t e_latch = 0;
    std::vector<std::pair<int,uint8_t>> emit_psg;
    z80::Bus ebus;
    ebus.data_read = [&](uint16_t a)->uint8_t {
        if (a < 0x8000) return e_rom[a];
        if (a >= 0xe000) return e_latch;                    // latch read
        if ((a & 0x6000) == 0) return e_ram[a & 0x7ff];     // RAM
        return 0xff;                                        // SN (write-only)
    };
    ebus.data_write = [&](uint16_t a, uint8_t v){
        if ((a & 0x8000) && (a & 0x6000) == 0) { e_ram[a & 0x7ff] = v; return; }
        if ((a & 0xe000) == 0xa000) { emit_psg.push_back({0,v}); e_sn[0].write(v); return; }
        if ((a & 0xe000) == 0xc000) { emit_psg.push_back({1,v}); e_sn[1].write(v); return; }
    };
    ebus.opcode_read = ebus.data_read;
    ebus.io_read     = [](uint16_t){ return 0xff; };
    ebus.io_write    = [](uint16_t, uint8_t){};
    ebus.irq_vector  = [](){ return 0xff; };

    Cpu ecpu(&ebus);
    g_ecpu = &ecpu;
    ecpu.reset();
    ecpu.m_sys1_quirk = false;
    ecpu.set_nmi(z80::CLEAR_LINE);
    ecpu.set_irq(z80::CLEAR_LINE);

    recomp_set_resume_ctx(&g_resume);
    // Two-phase if mid_t is set: run to mid_t, assert the stimulus line, then run to
    // the final limit. The emitted code runs natively and yields to the driver only at
    // interrupts, so the T-state stop is the controlled point to inject the stimulus;
    // both CPUs see it at the same instruction boundary (same instruction stream).
    bool stim_done = (mid_t == 0);
    recomp_set_sound_stop_t(stim_done ? limit : mid_t);

    for (;;) {
        if (setjmp(g_stop) == 1) break;
        if (setjmp(g_resume) != 0) {
            if (recomp_sound_stop_hit()) {
                if (!stim_done) {
                    stim_done = true;
                    if (use_irq) ecpu.set_irq(z80::ASSERT_LINE);   // inject IRQ (IM1 -> 0x0038)
                    else         ecpu.set_nmi(z80::ASSERT_LINE);   // inject NMI (-> 0x0066)
                    recomp_set_sound_stop_t(limit);                // extend to the final limit
                } else {
                    break;                            // reached the final T-state limit
                }
            }
            recomp_dispatch(ecpu);                // interrupt/stop yield: re-dispatch
            continue;
        }
        recomp_dispatch(ecpu);
        // native return from dispatch (a RET unwound to the driver): re-dispatch
    }

    if (g_stop_reason == 2) { fprintf(stderr, "RESULT: FAIL - trap/hard error\n"); return 1; }

    // step the interpreter to the same limit (pre-step T-state check aligns with
    // the emit's pre-instruction stop check). If mid_t, assert the stimulus at that
    // boundary so both CPUs take it at the same instruction.
    if (mid_t) {
        while (interp.cpu().m_tstates < mid_t) interp.step();
        if (use_irq) interp.cpu().set_irq(z80::ASSERT_LINE);
        else         interp.cpu().set_nmi(z80::ASSERT_LINE);
    }
    while (interp.cpu().m_tstates < limit) interp.step();

    auto &ec = ecpu; auto &ic = interp.cpu();
    int fail = 0;
    #define CMPW(f) if (ec.f != ic.f) { printf("MISMATCH %s: emit=%04X interp=%04X\n", #f, ec.f, ic.f); fail++; }
    CMPW(PC.w); CMPW(AF.w); CMPW(BC.w); CMPW(DE.w); CMPW(HL.w); CMPW(IX.w); CMPW(IY.w); CMPW(SP.w);
    #undef CMPW
    if (ec.I != ic.I) { printf("MISMATCH I: emit=%02X interp=%02X\n", ec.I, ic.I); fail++; }
    if (ec.R != ic.R) { printf("MISMATCH R: emit=%02X interp=%02X\n", ec.R, ic.R); fail++; }
    if (ec.IM != ic.IM) { printf("MISMATCH IM: emit=%d interp=%d\n", ec.IM, ic.IM); fail++; }
    if (ec.halted != ic.halted) { printf("MISMATCH halted\n"); fail++; }
    if (ec.m_tstates != ic.m_tstates) { printf("MISMATCH T: emit=%llu interp=%llu\n",
            (unsigned long long)ec.m_tstates, (unsigned long long)ic.m_tstates); fail++; }
    if (e_ram != interp.sound_ram()) {
        int n=0; for (size_t i=0;i<e_ram.size();i++) if (e_ram[i]!=interp.sound_ram()[i]) n++;
        printf("MISMATCH sound RAM: %d/%zu bytes differ\n", n, e_ram.size()); fail++;
    }
    if (emit_psg != interp_psg) {
        printf("MISMATCH PSG writes: emit=%zu interp=%zu\n", emit_psg.size(), interp_psg.size());
        size_t m = std::min(emit_psg.size(), interp_psg.size());
        for (size_t i=0;i<m;i++) if (emit_psg[i]!=interp_psg[i]) { printf("  first diff at %zu: emit=sn%d:%02X interp=sn%d:%02X\n", i, emit_psg[i].first+1, emit_psg[i].second, interp_psg[i].first+1, interp_psg[i].second); break; }
        fail++;
    }

    printf("emit:   T=%llu PC=%04X PSG=%zu ram_nz=", (unsigned long long)ec.m_tstates, ec.PC.w, emit_psg.size());
    int nz=0; for (auto b : e_ram) if (b) nz++; printf("%d\n", nz);
    printf("interp: T=%llu PC=%04X PSG=%zu\n", (unsigned long long)ic.m_tstates, ic.PC.w, interp_psg.size());

    if (fail) { printf("RESULT: FAIL - %d mismatches\n", fail); return 1; }
    printf("RESULT: PASS - emit matches interpreter at T=%llu (PSG writes=%zu, sound RAM %zu bytes, %d non-zero)\n",
           (unsigned long long)ec.m_tstates, emit_psg.size(), e_ram.size(), nz);
    return 0;
}
