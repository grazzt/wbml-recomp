// test_z80_diff — differential test: our Z80 core (src/z80/z80_core) vs the
// MAME 0.264 oracle (tests/oracle), instruction-for-instruction.
//
// Both cores share the same test vector (initial registers + program bytes in
// flat memory). After EACH instruction the harness compares the full
// architectural state (AF BC DE HL IX IY SP PC, i.e. registers + flags) and
// stops at the first divergence, reporting the opcode stream position and the
// divergent registers. This is the PROMPT §6 "Unit" tier and the foundation
// for M1 lockstep.
//
// A divergence is information, not failure-of-the-harness: it routes the next
// fix. The test FAILS (exit 1) if any vector diverges, PASSes only when our
// core matches MAME on every vector.

#include "z80/z80_core.h"
#include "mame_z80_oracle.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <cstring>
#include <string>
#include <map>

static int fuzz(uint32_t seed, int count, int max_steps);  // fwd decl (defined below)

// T-state differential accounting: the oracle's m_icount is decremented by
// execute_cycles (so total T-states = -icount()); ours is incremented. With the
// System 1 quirk gated off, both should be the bare-Z80 cycle count per instr.
static long g_tstate_mismatch = 0;
static bool g_tstate_first_set = false;
static std::string g_tstate_first;
static std::map<int,int> g_tstate_delta_hist;      // (oracle - mine) -> count
static std::vector<std::string> g_tstate_samples;  // up to 40 examples

// ---------------------------------------------------------------------------
// State snapshot for comparison
// ---------------------------------------------------------------------------
struct State {
    uint16_t af, bc, de, hl, ix, iy, sp, pc;
    bool operator==(const State &o) const {
        return af==o.af && bc==o.bc && de==o.de && hl==o.hl &&
               ix==o.ix && iy==o.iy && sp==o.sp && pc==o.pc;
    }
    std::string str() const {
        char b[160];
        snprintf(b, sizeof b, "AF=%04X BC=%04X DE=%04X HL=%04X IX=%04X IY=%04X SP=%04X PC=%04X",
                 af, bc, de, hl, ix, iy, sp, pc);
        return b;
    }
};

// ---------------------------------------------------------------------------
// Run one vector on both cores; compare after each instruction.
// Returns true if they matched for the whole run.
// ---------------------------------------------------------------------------
static bool run_vector(const std::vector<uint8_t> &prog,
                       const z80::Pair &init_oracle_regs,
                       int max_steps, int &div_step, std::string &div_detail,
                       const std::vector<std::pair<uint16_t,uint8_t>> *preload = nullptr,
                       uint16_t init_pc = 0x0100)
{
    // --- oracle side ---
    std::vector<uint8_t> omem(0x10000, 0);
    Z80Bus obus;
    obus.data_read   = [&](uint16_t a){ return omem[a]; };
    obus.data_write  = [&](uint16_t a, uint8_t v){ omem[a] = v; };
    obus.opcode_read = [&](uint16_t a){ return omem[a]; };
    obus.io_read     = [](uint16_t){ return 0xFF; };
    obus.io_write    = [](uint16_t, uint8_t){};
    z80_device oracle;
    oracle.set_bus(&obus);
    oracle.init();

    // --- our side ---
    std::vector<uint8_t> mmem(0x10000, 0);
    z80::Bus mbus;
    mbus.data_read   = [&](uint16_t a){ return mmem[a]; };
    mbus.data_write  = [&](uint16_t a, uint8_t v){ mmem[a] = v; };
    mbus.opcode_read = [&](uint16_t a){ return mmem[a]; };
    mbus.io_read     = [](uint16_t){ return 0xFF; };
    mbus.io_write    = [](uint16_t, uint8_t){};
    z80::Cpu mine(&mbus);

    // load program at 0x0100 in both
    for (size_t i = 0; i < prog.size(); i++) { omem[0x100 + i] = prog[i]; mmem[0x100 + i] = prog[i]; }
    if (preload) for (auto &p : *preload) { omem[p.first] = p.second; mmem[p.first] = p.second; }

    // initial state: both cores power-on zeroed; seed PC and SP identically
    oracle.m_pc.w.l = init_pc;  oracle.m_sp.w.l = init_oracle_regs.w;
    mine.PC.w = init_pc;      mine.SP.w = init_oracle_regs.w;

    auto snap_oracle = [&]{ State s{ oracle.m_af.w.l, oracle.m_bc.w.l, oracle.m_de.w.l, oracle.m_hl.w.l,
                                     oracle.m_ix.w.l, oracle.m_iy.w.l, oracle.m_sp.w.l, oracle.m_pc.w.l }; return s; };
    auto snap_mine = [&]{ State s{ mine.AF.w, mine.BC.w, mine.DE.w, mine.HL.w,
                                   mine.IX.w, mine.IY.w, mine.SP.w, mine.PC.w }; return s; };

    for (int i = 0; i < max_steps; i++) {
        u16 pc_before = oracle.m_pc.w.l;
        int oc_before = oracle.icount();
        uint64_t mt_before = mine.m_tstates;
        oracle.step();
        mine.step();
        int oc_after = oracle.icount();
        uint64_t mt_after = mine.m_tstates;
        State so = snap_oracle(), sm = snap_mine();
        if (!(so == sm)) {
            div_step = i;
            char b[500];
            snprintf(b, sizeof b, "step %d @PC=%04X op=%02X %02X %02X: oracle {%s} vs mine {%s}",
                     i, pc_before, omem[pc_before], omem[(u16)(pc_before+1)], omem[(u16)(pc_before+2)],
                     so.str().c_str(), sm.str().c_str());
            div_detail = b;
            return false;
        }
        // per-instruction T-state check
        int o_delta = oc_before - oc_after;
        uint64_t m_delta = mt_after - mt_before;
        if (o_delta != (int)m_delta) {
            g_tstate_mismatch++;
            g_tstate_delta_hist[o_delta - (int)m_delta]++;
            if (g_tstate_samples.size() < 40) {
                char b[200];
                snprintf(b, sizeof b, "PC=%04X op=%02X %02X %02X o=%d m=%llu",
                         pc_before, omem[pc_before], omem[(u16)(pc_before+1)], omem[(u16)(pc_before+2)],
                         o_delta, (unsigned long long)m_delta);
                g_tstate_samples.push_back(b);
            }
            if (!g_tstate_first_set) {
                g_tstate_first_set = true;
                char b[300];
                snprintf(b, sizeof b, "T-state @PC=%04X op=%02X %02X %02X: oracle=%d mine=%llu",
                         pc_before, omem[pc_before], omem[(u16)(pc_before+1)], omem[(u16)(pc_before+2)],
                         o_delta, (unsigned long long)m_delta);
                g_tstate_first = b;
            }
        }
        // stop early if both halted / reached a stable NOP slide (PC past program end)
    }
    return true;
}

// ---------------------------------------------------------------------------
int main(int argc, char **argv)
{
    // fuzz mode: test_z80_diff fuzz <seed> <count> [max_steps]
    if (argc >= 4 && std::string(argv[1]) == "fuzz") {
        uint32_t seed = (uint32_t)strtoul(argv[2], nullptr, 0);
        int count = atoi(argv[3]);
        int max_steps = (argc >= 5) ? atoi(argv[4]) : 200;
        if (seed == 0) seed = 0x1234567u;
        return fuzz(seed, count, max_steps);
    }

    int failures = 0, vectors = 0;
    auto report = [&](const char *name, bool ok, const std::string &detail){
        vectors++;
        if (!ok) { failures++; printf("DIFF [%s]: %s\n", name, detail.c_str()); }
        else printf("ok   [%s]\n", name);
    };

    struct Vec { const char *name; std::vector<uint8_t> prog; uint16_t sp; std::vector<std::pair<uint16_t,uint8_t>> pre; };
    std::vector<Vec> vecs = {
        {"ld_add", {0x3E,0x2A, 0x06,0x01, 0x80, 0x76}, 0xFF00, {}},
        {"half_carry", {0x3E,0x0F, 0x06,0x01, 0x80, 0x76}, 0xFF00, {}},
        {"overflow", {0x3E,0x7F, 0x06,0x01, 0x80, 0x76}, 0xFF00, {}},
        {"carry_zero", {0x3E,0xFF, 0x06,0x01, 0x80, 0x76}, 0xFF00, {}},
        {"sub", {0x3E,0x10, 0x06,0x01, 0x90, 0x76}, 0xFF00, {}},
        {"inc_dec", {0x06,0x7F, 0x04, 0x06,0x80, 0x05, 0x76}, 0xFF00, {}},
        {"rlca", {0x3E,0x81, 0x07, 0x76}, 0xFF00, {}},
        {"cb_rlc_hl", {0x21,0x00,0x20, 0x36,0x81, 0xCB,0x06, 0x76}, 0xFF00, {{0x2000,0x81}}},
        {"cb_sll", {0x21,0x00,0x20, 0x36,0x40, 0xCB,0x36, 0x76}, 0xFF00, {{0x2000,0x40}}},
        {"cb_bit", {0x21,0x00,0x20, 0x36,0x7F, 0xCB,0x7E, 0x76}, 0xFF00, {{0x2000,0x7F}}},
        {"cb_set_res", {0x21,0x00,0x20, 0x36,0x00, 0xCB,0xC6, 0xCB,0x86, 0x76}, 0xFF00, {{0x2000,0x00}}},
        {"add_hl_bc", {0x21,0x00,0x10, 0x01,0x00,0x20, 0x09, 0x76}, 0xFF00, {}},
        {"push_pop", {0x01,0x34,0x12, 0xC5, 0xD1, 0x76}, 0xFF00, {}},
        {"jp_jr", {0xC3,0x00,0x01, 0x18,0x02}, 0xFF00, {}},
        {"call_ret", {0xCD,0x00,0x02, 0xC9}, 0xFF00, {}},
        {"ldi", {0x11,0x00,0x30, 0x21,0x00,0x20, 0x01,0x03,0x00, 0xED,0xA0, 0x76}, 0xFF00, {{0x2000,0xAA},{0x3000,0xBB}}},
        {"daa", {0x3E,0x08, 0x06,0x07, 0x80, 0x27, 0x76}, 0xFF00, {}},
        {"ex_de_hl", {0x11,0x34,0x12, 0x21,0x00,0x20, 0xEB, 0x76}, 0xFF00, {}},
        {"ld_i_a", {0x3E,0x5A, 0xED,0x47, 0xED,0x57, 0x76}, 0xFF00, {}},
        {"ed_adc_sbc", {0x21,0x00,0x10, 0x11,0x00,0x20, 0xED,0x4A, 0xED,0x52, 0x76}, 0xFF00, {}},
        {"cpl_scf_ccf", {0x3E,0x5A, 0x2F, 0x37, 0x3F, 0x76}, 0xFF00, {}},
        {"rrd_rld", {0x21,0x00,0x20, 0x36,0x12, 0x3E,0x34, 0xED,0x67, 0xED,0x6F, 0x76}, 0xFF00, {{0x2000,0x12}}},
        // --- DD/FD prefix ---
        {"dd_ld_ix", {0xDD,0x21,0x00,0x20, 0xDD,0x7E,0x00, 0x76}, 0xFF00, {{0x2000,0x5A}}},
        {"fd_ld_ix", {0xFD,0x21,0x00,0x20, 0xFD,0x7E,0x00, 0x76}, 0xFF00, {{0x2000,0x5A}}},
        {"dd_ixh_lda", {0xDD,0x26,0x5A, 0xDD,0x7C, 0x76}, 0xFF00, {}},          // LD IXH,5A ; LD A,IXH
        {"dd_add_ix_bc", {0x01,0x00,0x20, 0xDD,0x21,0x00,0x10, 0xDD,0x09, 0x76}, 0xFF00, {}}, // LD BC,2000; LD IX,1000; ADD IX,BC
        {"dd_inc_dec", {0xDD,0x21,0x00,0x10, 0xDD,0x23, 0xDD,0x23, 0xDD,0x2C, 0x76}, 0xFF00, {}}, // LD IX,1000; INC IX; INC IX; INC IXL
        {"dd_alu_ixd", {0x3E,0x10, 0xDD,0x21,0x00,0x20, 0xDD,0x86,0x00, 0x76}, 0xFF00, {{0x2000,0x20}}}, // LD A,10; LD IX,2000; ADD A,(IX+0)
        {"dd_alu_ixh", {0x3E,0x10, 0xDD,0x26,0x20, 0xDD,0x84, 0x76}, 0xFF00, {}},          // LD A,10; LD IXH,20; ADD A,IXH
        {"dd_cb_sla", {0xDD,0x21,0x00,0x20, 0xDD,0xCB,0x00,0x06, 0x76}, 0xFF00, {{0x2000,0x81}}}, // SLA (IX+0)
        {"dd_cb_bit", {0xDD,0x21,0x00,0x20, 0xDD,0xCB,0x00,0x46, 0x76}, 0xFF00, {{0x2000,0x80}}}, // BIT 0,(IX+0)
        {"dd_push_pop", {0xDD,0x21,0x34,0x12, 0xDD,0xE5, 0xDD,0xE1, 0x76}, 0xFF00, {}},   // LD IX,1234; PUSH IX; POP IX
        {"dd_noneligible", {0xDD,0x3E,0x5A, 0x76}, 0xFF00, {}},                   // DD LD A,n -> re-decode
        {"dd_h_load_ixd", {0xDD,0x21,0x00,0x20, 0xDD,0x66,0x00, 0x76}, 0xFF00, {{0x2000,0x99}}}, // LD H,(IX+0) -> real H
        {"dd_store_h_ixd", {0xDD,0x21,0x00,0x20, 0x26,0x77, 0xDD,0x74,0x00, 0x76}, 0xFF00, {}}, // LD H,77; (IX+0)=H -> real H
        {"fd_ixl", {0xFD,0x2E,0x99, 0xFD,0x7D, 0x76}, 0xFF00, {}},                // LD IYL,99; LD A,IYL
        {"dd_ex_sp_ix", {0xDD,0x21,0x34,0x12, 0xDD,0xE3, 0x76}, 0xFF00, {}},      // LD IX,1234; EX (SP),IX
        // --- regression vectors for fuzzer-found bugs ---
        {"ld_rr_matrix", {0x06,0x22, 0x78, 0x76}, 0xFF00, {}},                     // LD B,22 ; LD A,B  (LD r,r' matrix)
        {"ld_rr_matrix2", {0x21,0x34,0x12, 0x7D, 0x76}, 0xFF00, {}},               // LD HL,1234 ; LD A,L
        {"jr_nz_not_taken", {0xAF, 0x20,0x02, 0x3E,0x99, 0x76}, 0xFF00, {}},       // XOR A (Z=1); JR NZ +2 (not taken); LD A,99
        {"jr_z_taken", {0xAF, 0x28,0x01, 0x3E,0x99, 0x76}, 0xFF00, {}},            // XOR A (Z=1); JR Z +1 (taken); LD A,99
        {"ret_nz_not_taken", {0xAF, 0xC0, 0x3E,0x99, 0x76}, 0xFF00, {}},           // XOR A (Z=1); RET NZ (not taken); LD A,99
        {"daa_sub_case", {0x3E,0x99, 0x06,0x01, 0x90, 0x27, 0x76}, 0xFF00, {}},    // LD A,99; LD B,01; SUB B; DAA
        {"daa_add_case", {0x3E,0x08, 0x06,0x07, 0x80, 0x27, 0x76}, 0xFF00, {}},    // LD A,08; LD B,07; ADD B; DAA
        {"ed_reti_mirror", {0x31,0x00,0xFE, 0x3E,0x77, 0xED,0x7D, 0x76}, 0xFF00, {}}, // LD SP,FE00; LD A,77; ED 7D (RETI mirror); HALT
        {"ed_retn_mirror", {0x31,0x00,0xFE, 0x3E,0x77, 0xED,0x75, 0x76}, 0xFF00, {}}, // ED 75 (RETN mirror)
        // --- regression vectors for runtime-parity bugs (frame-82 / frame-205 sessions) ---
        {"inc_dec_hl_rmw", {0x21,0x00,0x20, 0x34, 0x35, 0x76}, 0xFF00, {{0x2000,0x05}}},   // LD HL,2000; INC (HL); DEC (HL); HALT — rm_reg +1T each (11T, was 10T)
        {"inc_dec_hl_wrap", {0x21,0x00,0x20, 0x35, 0x35, 0x76}, 0xFF00, {{0x2000,0x00}}},   // [2000]=00; DEC (HL) x2 -> FF,FE (wrap + H flag)
        {"djnz_taken_then_not", {0x06,0x02, 0x10,0xFE, 0x76}, 0xFF00, {}},                  // LD B,02; DJNZ -2 (taken 13T, then not-taken 8T); HALT
        {"djnz_not_taken_once", {0x06,0x01, 0x10,0xFE, 0x76}, 0xFF00, {}},                  // LD B,01; DJNZ -2 (B->0, not taken 8T); HALT
    };

    for (auto &v : vecs) {
        int step = -1; std::string detail;
        bool ok = run_vector(v.prog, z80::Pair(v.sp), 64, step, detail, v.pre.empty()? nullptr : &v.pre);
        report(v.name, ok, detail);
    }

    printf("\ntest_z80_diff: %d/%d vectors matched MAME\n", vectors - failures, vectors);
    printf("T-state differential: %ld per-instruction cycle mismatches\n", g_tstate_mismatch);
    if (!g_tstate_delta_hist.empty()) {
        printf("  delta (oracle-mine) histogram:\n");
        for (auto &kv : g_tstate_delta_hist) printf("    %+d : %d\n", kv.first, kv.second);
    }
    for (auto &s : g_tstate_samples) printf("    %s\n", s.c_str());
    if (failures) { printf("RESULT: DIVERGENCE (our core != MAME oracle)\n"); return 1; }
    if (g_tstate_mismatch) { printf("RESULT: T-STATE DIVERGENCE (%ld per-instruction cycle mismatches)\n", g_tstate_mismatch); return 1; }
    printf("RESULT: PASS — our core matches MAME on all vectors\n");
    return 0;
}

// ---------------------------------------------------------------------------
// Fuzz mode: random-byte programs + random initial state, compare after every
// instruction. Finds divergences beyond the hand-built battery. Deterministic
// via seed. Usage: test_z80_diff fuzz <seed> <count> [max_steps]
// ---------------------------------------------------------------------------
static int fuzz(uint32_t seed, int count, int max_steps)
{
    // xorshift32 PRNG
    auto rnd = [&seed]{ seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    int matched = 0, diverged = 0;
    std::vector<uint32_t> first_div_progs;
    for (int v = 0; v < count; v++) {
        // random program: 40 random bytes at 0x0100; random preload scattered in RAM
        std::vector<uint8_t> prog(40);
        for (auto &b : prog) b = (uint8_t)rnd();
        std::vector<std::pair<uint16_t,uint8_t>> pre;
        for (int k = 0; k < 8; k++) pre.push_back({ (uint16_t)(0x2000 + (rnd() & 0xFF)), (uint8_t)rnd() });
        uint16_t sp = (uint16_t)(0xF000 + (rnd() & 0x0FFF));
        int step = -1; std::string detail;
        bool ok = run_vector(prog, z80::Pair(sp), max_steps, step, detail, &pre);
        if (ok) matched++;
        else {
            diverged++;
            if (first_div_progs.size() < 6) {
                printf("DIV vector %d (step %d): ", v, step);
                for (size_t i = 0; i < prog.size() && i < 24; i++) printf("%02X ", prog[i]);
                printf("| SP=%04X | %s\n", sp, detail.c_str());
            }
        }
    }
    printf("\nfuzz: %d/%d random vectors matched MAME (%d diverged)\n", matched, count, diverged);
    return diverged ? 1 : 0;
}
