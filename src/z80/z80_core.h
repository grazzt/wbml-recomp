// Our Z80 core — the behavioural model the static recompiler targets.
//
// Design (PROMPT-recompd §3): ONE definition of each instruction's semantics,
// shared by (a) this reference interpreter (test harness only, never shipped)
// and (b) the C++ the recompiler emits. Flags are computed EAGERLY (every
// operation materialises the full F byte, including the undocumented X/Y bits
// and the Q register MAME folds into SCF/CCF/BIT) — architecturally identical
// to MAME's lazy-flag scheme at instruction boundaries, which is what the
// differential oracle checks.
//
// Behavioural reference: MAME 0.264 src/devices/cpu/z80/z80.cpp. The
// differential test (tests/diff) drives this core and the MAME oracle on the
// same vectors and stops at the first divergence; that test is the proof.
#pragma once

#include <cstdint>
#include <functional>
#include "z80_flags.h"   // flag bit masks (CF..SF) + flag tables

namespace z80 {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s8 = int8_t;

// MAME input-line levels (set_irq / set_nmi take these)
constexpr int CLEAR_LINE = 0;
constexpr int ASSERT_LINE = 1;

// 16-bit register pair (little-endian byte view: .l = low byte, .h = high)
struct Pair {
    union {
        struct { u8 l, h; };
        u16 w;
    };
    Pair() : w(0) {}
    Pair(u16 v) : w(v) {}
    u8 hi() const { return h; }
    u8 lo() const { return l; }
};

// Bus: flat memory for data/opcode/io. Plain Z80: opcode_read == data_read.
// MC-8123: they differ (opcode view decrypted separately).
struct Bus {
    std::function<u8(u16)>       data_read  = [](u16) { return 0xFF; };
    std::function<void(u16, u8)> data_write = [](u16, u8) {};
    std::function<u8(u16)>       opcode_read = [](u16) { return 0xFF; };
    std::function<u8(u16)>       io_read    = [](u16) { return 0xFF; };
    std::function<void(u16, u8)> io_write   = [](u16, u8) {};
    std::function<u8()>          irq_vector = []() { return 0xFF; };
    // Board-specific memory-access wait states, returned as extra T-states for the
    // given address at the CPU's current cumulative T-state count (0 = none).
    // System 1 uses this for the VRAM FIXST halt (videoram_wait_states). Called from
    // rm()/wm() BEFORE the access's base memrq T-states are added, mirroring MAME
    // (data_write/data_read run before T(m_memrq_cycles)).
    std::function<u64(u16, u64)> mem_wait = nullptr;
};

enum : int { IM_0 = 0, IM_1 = 1, IM_2 = 2 };

class Cpu {
public:
    explicit Cpu(Bus *bus) : m_bus(bus) { reset(); }

    void reset();
    void step();  // execute exactly one instruction

    // --- architectural state (public for the differential harness) ---
    Pair AF, BC, DE, HL, IX, IY, SP, PC;
    Pair AF2, BC2, DE2, HL2;   // alternate set (EX AF,AF' / EXX)
    u8 R = 0;
    u8 I = 0;
    int IM = IM_0;
    int IFF1 = 0, IFF2 = 0;
    int halted = 0;
    u8 Q = 0;   // undocumented: previous-instruction parity, used by SCF/CCF/BIT
    u16 WZ = 0; // undocumented working register (high byte feeds BIT n,(HL) X/Y)
    u64 m_tstates = 0; // accumulated T-states (M1=4, mem=3, io=4; + quirk when m_sys1_quirk)
    bool m_sys1_quirk = false; // System 1 board sets true to enable the LS161 adjust_cycles quirk

    u8 F() const { return AF.l; }
    void set_f(u8 f);   // stores F and updates Q per MAME

    void set_nmi(int state);
    void set_irq(int state);

    // --- shared with the static recompiler's emitted code (ONE definition) ---
    // Fetch accounting for n_m1 M1 opcode fetches + n_arg operand-byte reads:
    // exactly opcode_read()/arg_read() (same T-states, same System 1 quirk,
    // same PC/R/Q side effects, same bus reads) minus returning the value —
    // the recompiler bakes operand values into the emitted code. The emitted
    // code calls this once per instruction so m_tstates advances identically
    // to the interpreter (the interrupt frame clock keys on it).
    void recomp_fetch(int n_m1, int n_arg);
    // EI with MAME's one-instruction mask (m_after_ei): IFF1 = IFF2 = 1,
    // interrupts masked until the next instruction boundary. The interpreter's
    // step() clears the mask as before; the recompiler's interrupt-check hook
    // honours it via ei_masked()/ei_unmask() at safe points.
    void ei();
    bool ei_masked() const { return m_after_ei != 0; }
    void ei_unmask() { m_after_ei = 0; }
    // One HALT step for the recompiled code: mirrors the interpreter's halted
    // path (a real M1 fetch is accounted — +4T, R++, Q update, quirk — and PC
    // is rewound, the fetched opcode discarded). Interrupt checking at halt is
    // the caller's job (the safe-point hook).
    void halt_step();
    // Interrupt boundary check shared with the recompiled code (ONE definition —
    // the same check_interrupts() step() runs at every boundary): NMI pending ->
    // take_nmi; else IRQ line + IFF1 + !EI-mask -> take_interrupt. The sound-CPU
    // emit calls this per instruction; the driver drives it with set_nmi/set_irq
    // exactly as it does the interpreter, so delivery is identical by construction.
    void check_interrupts();
    // DD/FD (IX/IY) prefix delegation for the recompiled code. A prefixed
    // instruction is emitted as recomp_fetch(1,0) for the prefix byte plus a
    // call to recomp_prefix_ix()/iy() here, which fetches the extension byte
    // (one M1 — matching exec_main's opcode_read for the prefixed opcode) and
    // runs the SHARED exec_prefix — the very definition the interpreter
    // executes. Emitted (ix+d)/(iy+d) code is therefore behaviour-identical by
    // construction: the LD/ALU matrices, push/pop ix, DD CB <d> <op> and the
    // HX/LX-vs-H/L quirks all included, with no second implementation to drift.
    void recomp_prefix_ix() { exec_prefix(opcode_read(), IX); }
    void recomp_prefix_iy() { exec_prefix(opcode_read(), IY); }

    Bus *m_bus;

private:
    int m_nmi_state = 0, m_irq_state = 0, m_nmi_pending = 0;
    int m_after_ei = 0;
    u8 m_qtemp = 0;   // MAME's qtemp: 0 after set_f, YF|XF after each fetch
    int m_adjust_cycles = 0; // System 1 LS161 divider quirk (refresh_cb): (n+2)%5, +1 cycle when <=1

    // --- memory access ---
    u8 opcode_read();
    u8 arg_read();
    u16 arg16();   // reads low byte then high byte (defined order)
    u16 ea(Pair &idx);            // m_ea = idx + (s8)arg; WZ = m_ea; returns m_ea
    u16 m_ea = 0;                 // effective address for (IX+d)/(IY+d)

public:
    // exposed for the reg_read/reg_write dispatch helpers in the .cpp
    u8 rm(u16 a);
    void wm(u16 a, u8 v);
    u8 in(u16 port);
    void out(u16 port, u8 v);

private:

    // --- control flow ---
    void jp(u16 a);
    void jp_cond(bool c, u16 a);
    void jr(s8 off);
    void jr_cond(bool c, s8 off);
    void call(u16 a);
    void call_cond(bool c, u16 a);
    void ret_cond(bool c);
    void rst(u8 vec);

    // --- interrupts ---
    void take_interrupt();
    void take_nmi();

    // --- ALU / flag helpers (the shared semantic primitives) ---
    // Public so the static recompiler's generated code shares ONE definition of each
    // instruction's semantics (PROMPT-recompd §3 / M1 stage 2) instead of duplicating
    // them. Visibility only — no behaviour change.
public:
    // stack push/pop — public so the static recompiler's emitted call/ret/rst share
    // ONE definition of the stack semantics (visibility only — no behaviour change).
    void push16(Pair &r);
    u16 pop16();
    u8 inc8(u8 v);
    u8 dec8(u8 v);
    void add_a(u8 v);
    void adc_a(u8 v);
    void sub(u8 v);
    void sbc_a(u8 v);
    void and_a(u8 v);
    void or_a(u8 v);
    void xor_a(u8 v);
    void cp(u8 v);
    void daa();
    void neg();
    void cpl();   // exposed for the recompiler (ONE definition, shared with the inline cases)
    void scf();
    void ccf();
    void add_hl(Pair &r);
    void adc_hl(Pair &r);
    void sbc_hl(Pair &r);
    void add_pair(Pair &dst, Pair &src);  // ADD dst,src — public so recompiled `add ix,rr` shares ONE definition
    u8 rlc(u8 v); u8 rrc(u8 v); u8 rl(u8 v); u8 rr(u8 v);
    u8 sla(u8 v); u8 sra(u8 v); u8 sll(u8 v); u8 srl(u8 v);
    void rlca(); void rrca(); void rla(); void rra();
    void bit(u8 bitno, u8 v);
    u8 res(u8 bitno, u8 v);
    u8 set(u8 bitno, u8 v);
    void rrd(); void rld();

    // --- block transfer ---
    void ldi(); void ldd(); void ldir(); void lddr();
    void cpi(); void cpd(); void cpir(); void cpdr();
    u8 ini(); u8 ind(); void inir(); void indr();
    u8 outi(); u8 outd(); void otir(); void otdr();

    // --- decode + dispatch ---
private:
    void exec_main(u8 op);
    void exec_cb(u8 op);
    void exec_ed(u8 op);
    void exec_prefix(u8 op, Pair &idx);  // DD/FD shared: op + which index reg
    void exec_xycb(u8 op);               // DD CB / FD CB: rot/bit/set/res on (IX+d)/(IY+d)
};

} // namespace z80
