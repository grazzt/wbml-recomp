// z80recomp.cpp — Z80 static recompiler front end (first slice).
//
// PROMPT-recompd §3 pipeline, slice 1: recursive-descent disassembly over the
// decrypted opcode-view image from the seed entry points (seeds/wbml.txt + the
// fixed vectors), building a control-flow graph of basic blocks. This slice emits
// a disassembly listing with basic-block labels + goto edges so the recursive
// descent, block splitting and target resolution can be validated against MAME's
// disassembler (string-diff) before any C++ is generated.
//
// Usage: z80recomp <opcode_image.bin> [data_image.bin] [seeds.txt]
//   <opcode_image.bin>  opcode-view image (main_opcodes.bin, or sound.bin for the
//                       sound CPU — pass it twice, or omit data to use it for both)
//   [data_image.bin]    data-view image (defaults to the opcode image)
//   [seeds.txt]         seed list (defaults to seeds/wbml.txt)
#include "z80_decode.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace z80recomp;
using u32 = uint32_t;   // decode keys are (bank<<16)|addr

// --emit-ns <name>: wrap the whole emit (after its #includes) in `namespace <name>`.
// Lets a driver link TWO emits (main CPU + sound CPU) in one binary without symbol
// collisions (both emits define fn_<addr>, recomp_dispatch, the runtime globals, ...).
// The platform hooks (recomp_trap / recomp_hard_error) then live at NAMESPACE scope,
// so each emit's driver defines its own; with no --emit-ns they stay global (default).
static std::string g_emit_ns;
static const char *trap_ref()       { return g_emit_ns.empty() ? "::recomp_trap(" : "recomp_trap("; }
static const char *hard_error_ref() { return g_emit_ns.empty() ? "::recomp_hard_error(" : "recomp_hard_error("; }

static std::vector<u8> load_file(const std::string &p)
{
    std::FILE *f = std::fopen(p.c_str(), "rb");
    if (!f) return {};
    std::vector<u8> v; u8 b; while (std::fread(&b,1,1,f)==1) v.push_back(b);
    std::fclose(f);
    return v;
}

struct Block {
    u16 start = 0;
    std::vector<u16> insns;      // instruction addresses in the block
    std::vector<std::pair<CtrlKind,u16>> succ; // (kind, target) successors
};

// ---------------------------------------------------------------------------
// C++ emitter (slice 2): turn decoded instructions into native C++ that operates
// on a z80::Cpu& context, calling the shared semantic primitives. Direct jumps
// become `goto`; ops not yet supported emit a call to recomp_trap(addr) so the
// generated file still compiles + localises the gap. Call/ret/indirect and the
// full opcode coverage are subsequent slices (see HANDOFF M-recomp).
// ---------------------------------------------------------------------------

// C++ expression for an 8-bit register id (R8). (hl) is handled by the caller.
static std::string r8_cpp(int r)
{
    switch (r & 7) {
    case R_B: return "cpu.BC.h";
    case R_C: return "cpu.BC.l";
    case R_D: return "cpu.DE.h";
    case R_E: return "cpu.DE.l";
    case R_H: return "cpu.HL.h";
    case R_L: return "cpu.HL.l";
    case R_A: return "cpu.AF.h"; // A is the HIGH byte of AF; F (flags) is the low byte
    default:  return "/*?r8*/cpu.AF.l";
    }
}
static std::string r16_cpp(int r)
{
    if (r == R16_AF) return "cpu.AF.w";   // push/pop field 3 = AF (no push/pop sp)
    switch (r & 3) {
    case R16_BC: return "cpu.BC.w";
    case R16_DE: return "cpu.DE.w";
    case R16_HL: return "cpu.HL.w";
    case R16_SP: return "cpu.SP.w";
    default:     return "/*?r16*/cpu.HL.w";
    }
}
// The Pair itself (for primitives taking Pair&, e.g. add_hl) — not the .w u16.
static std::string r16_pair_cpp(int r)
{
    if (r == R16_AF) return "cpu.AF";
    switch (r & 3) {
    case R16_BC: return "cpu.BC";
    case R16_DE: return "cpu.DE";
    case R16_HL: return "cpu.HL";
    case R16_SP: return "cpu.SP";
    default:     return "cpu.HL";
    }
}
// C++ condition expression for a Z80 condition code, reading the F byte. F is the
// LOW byte of AF (cpu.AF.l); A is the high byte. Flag bits (z80_flags.h):
// CF=0x01 PF/VF=0x04 SF=0x80 ZF=0x40.
static std::string cond_cpp(int c)
{
    switch (c) {
    case CC_Z:  return "(cpu.AF.l & 0x40)";
    case CC_NZ: return "!(cpu.AF.l & 0x40)";
    case CC_C:  return "(cpu.AF.l & 0x01)";
    case CC_NC: return "!(cpu.AF.l & 0x01)";
    case CC_PO: return "!(cpu.AF.l & 0x04)";
    case CC_PE: return "(cpu.AF.l & 0x04)";
    case CC_P:  return "(cpu.AF.l & 0x04)";
    case CC_M:  return "(cpu.AF.l & 0x80)";
    default:    return "1";
    }
}
static std::string hex16(u16 v) { char t[16]; snprintf(t,sizeof t,"0x%04X",v); return t; }
static std::string hex8(u8 v)  { char t[8];  snprintf(t,sizeof t,"0x%02X",v); return t; }

// ---------------------------------------------------------------------------
// Bank-aware code identity (PROMPT §2: "(bank, addr) as the code identity").
// WBML main ROM: CPU 0x0000-0x7FFF is fixed bank0; 0x8000-0xBFFF is banked
// (4 x 16KB selected at runtime by the PPI bank latch — the board maps them
// through prog_bank); >= 0xC000 is RAM, never code. A decode key is
// 0xFF0000|addr for the fixed region, (bank<<16)|addr for a window bank.
// ---------------------------------------------------------------------------
static const int BANK_FIXED = 0xFF;
static inline u32 key_fixed(u16 a) { return 0xFF0000u | a; }
static inline u32 key_win(int b, u16 a) { return ((u32)b << 16) | a; }
static inline int key_bank(u32 k) { return (int)(k >> 16); }
static inline u16 key_addr(u32 k) { return (u16)(k & 0xFFFF); }
static inline bool key_is_fixed(u32 k) { return key_bank(k) == BANK_FIXED; }
static inline u32 group_key(int g, u16 a) { return (g == BANK_FIXED) ? key_fixed(a) : key_win(g, a); }
static std::string fn_name(u32 k)
{
    if (key_is_fixed(k)) return "fn_" + std::to_string(key_addr(k));
    return "fn_b" + std::to_string(key_bank(k)) + "_" + std::to_string(key_addr(k));
}
// Window procedure entries that exist: (bank<<16)|addr — drives the call
// dispatch arms below.
static std::set<u32> g_window_entries;
// Block ownership + leader set (populated by main before emission) so call
// targets can dispatch to the OWNING procedure entered at the target's label:
// a call target is often a return point / loop head shared with another
// procedure's block (the "shared code" case) — the owner's entry switch makes
// it callable at any of its labels, so no duplication is needed.
static std::map<u32,u32> g_block_owner;
static std::set<u32> g_leaders;
// Dispatch table: bank group -> CPU address -> owning procedure fn name.
// Covers EVERY decoded instruction address (not just block starts): cross-
// procedure transfers re-dispatch through the driver at an arbitrary PC, and
// a fallthrough target need not be a leader (e.g. 0x67 falls out of the block
// at 0x64 whose leader 0x66's own insn was overlap-cleaned). Also covers
// block starts whose instruction was removed by overlap cleanup.
static std::map<int, std::map<u16,std::string>> g_dispatch;
// The call/dispatch expression for a CALL/RST target: a fixed target enters
// its owning procedure at the target label; a window target dispatches on the
// runtime bank latch (the latched bank selects the procedure — PROMPT §2).
static std::string callee_expr(u16 target)
{
    if (target < 0x8000) {
        auto it = g_dispatch[BANK_FIXED].find(target);
        if (it == g_dispatch[BANK_FIXED].end()) return std::string(trap_ref()) + std::to_string(target) + ");";
        return "cpu.PC.w = " + hex16(target) + "; " + it->second + "(cpu);";
    }
    std::string e = "switch (g_recomp_bank()) {";
    for (int b = 0; b < 4; b++) {
        auto it = g_dispatch[b].find(target);
        if (it == g_dispatch[b].end()) continue;
        e += " case " + std::to_string(b) + ": cpu.PC.w = " + hex16(target) + "; "
           + it->second + "(cpu); break;";
    }
    e += " default: " + std::string(trap_ref()) + std::to_string(target) + "); }";
    return e;
}

// Emit the C++ statement(s) for one instruction into `out`.
// Sound-CPU emit mode (--sound-cpu): the sound CPU is interrupt-driven by
// set_nmi/set_irq (NMI from sound_control bit7; IRQ = soundirq), NOT the main
// CPU's vblank frame clock. Its per-instruction boundary check is the core's own
// check_interrupts() (NMI pending -> take_nmi; else IRQ line + IFF1 + !EI-mask ->
// take_interrupt) followed by ei_unmask() — exactly the interpreter's step()
// boundary, so delivery is identical by construction. g_sound_cpu selects it.
static bool g_sound_cpu = false;
static void emit_icheck(std::string &out, const char *indent, unsigned addr)
{
    if (g_sound_cpu) {
        // check_interrupts() delivers at this boundary exactly like the interpreter's
        // step(): NMI/IRQ acknowledge pushes the return addr and sets PC to the
        // handler. The emitted native flow must follow PC — detect the change and
        // recomp_xfer to the handler (the driver re-dispatches there). If PC is
        // unchanged, no interrupt: fall through to this instruction's fetch/execute.
        // Wrapped in a block so the per-instruction `pc_before` local is scoped:
        // a bare declaration would be crossed by the entry-switch `goto L_<addr>`
        // (C++ forbids a goto jumping over a variable's initialization) and would
        // redeclare across instructions.
        out += std::string(indent) + "{ if (g_psg_hook) g_psg_hook(cpu); unsigned pc_before = cpu.PC.w; cpu.check_interrupts(); cpu.ei_unmask(); if (cpu.PC.w != pc_before) recomp_xfer(cpu, cpu.PC.w); if (g_sound_stop_t && cpu.m_tstates >= g_sound_stop_t) { g_sound_stop_hit = 1; recomp_xfer(cpu, cpu.PC.w); } }\n";
    } else {
        out += std::string(indent) + "if (cpu.PC.w == g_ei_block_pc) { g_ei_block_pc = 0xFFFFFFFF; if (cpu.m_tstates >= g_next_irq) recomp_boundary(cpu); }\n";
        out += std::string(indent) + "else if (cpu.m_tstates >= g_next_irq || g_irq_line) recomp_irq(cpu, " + std::to_string(addr) + ");\n";
        // Co-scheduling yield (shared g_sound_stop_t mechanism, default off): lets a driver run
        // the recompiled main CPU in bounded T-state segments so it can interleave the sound CPU
        // + PSG (audio out). The driver raises g_sound_stop_t after each yield (as soundparity does).
        out += std::string(indent) + "if (g_sound_stop_t && cpu.m_tstates >= g_sound_stop_t) { g_sound_stop_hit = 1; recomp_xfer(cpu, cpu.PC.w); }\n";
    }
}
static void emit_one(const Insn &in, std::string &out, const std::function<bool(u16)> &internal)
{
    auto trap = [&]() { out += "    " + std::string(trap_ref()) + std::to_string(in.addr) + "); // " + in.disasm + "\n"; };
    // Repeatable block ops (LDIR/LDDR/CPIR/CPDR/INIR/INDR/OTIR/OTDR): the core
    // primitive rewinds PC (-= 2) while the repeat condition holds, and
    // MAME/the interpreter RE-EXECUTE the instruction on every iteration,
    // checking interrupts at each iteration boundary (the rewind makes the next
    // step re-fetch the same address). A single call would run one iteration and
    // fall through, so emit a loop that re-runs check+fetch+call until the
    // primitive no longer rewinds PC (condition cleared, PC = addr+len).
    {
        const char *rep_fn = nullptr;
        switch (in.mnem) {
        case M_LDIR: rep_fn = "ldir"; break;
        case M_LDDR: rep_fn = "lddr"; break;
        case M_CPIR: rep_fn = "cpir"; break;
        case M_CPDR: rep_fn = "cpdr"; break;
        case M_INIR: rep_fn = "inir"; break;
        case M_INDR: rep_fn = "indr"; break;
        case M_OTIR: rep_fn = "otir"; break;
        case M_OTDR: rep_fn = "otdr"; break;
        default: break;
        }
        if (rep_fn) {
            int n_m1 = 1;
            if (in.len >= 2) {
                u8 b0 = in.bytes[0];
                if (b0 == 0xCB || b0 == 0xED || b0 == 0xDD || b0 == 0xFD) n_m1 = 2;
            }
            int n_arg = in.len - n_m1;
            out += "    // " + std::to_string(in.addr) + ": " + in.disasm + "  (repeatable block op — re-executes per iteration)\n";
            out += "    for (;;) {\n";
            emit_icheck(out, "        ", in.addr);
            out += "        cpu.recomp_fetch(" + std::to_string(n_m1) + ", " + std::to_string(n_arg) + ");\n";
            out += "        cpu."; out += rep_fn; out += "();\n";
            out += "        if (cpu.PC.w != " + std::to_string(in.addr) + ") break;\n";
            out += "    }\n";
            return;
        }
    }
    // DD/FD (IX/IY)-prefixed instructions: delegate execution to the runtime
    // exec_prefix (recomp_prefix_ix/iy — the interpreter's OWN code), so the
    // (ix+d)/(iy+d) LD/ALU matrices, push/pop ix, DD CB <d> <op> and the
    // HX/LX-vs-H/L quirks are behaviour-identical by construction (no second
    // implementation to drift). Only the prefix byte is fetched here
    // (recomp_fetch(1,0)); the wrapper fetches the extension byte (M1) and the
    // operands and executes — exactly the interpreter's
    // step() -> exec_main(DD) -> exec_prefix(opcode_read(), IX/IY) accounting.
    // Prefixed control-flow forms (jp (ix), re-decoded ret/jp/...) are not
    // exercised by wbml; they delegate and then trap (the native call already
    // transferred control, so falling through would be wrong anyway).
    if (in.uses_ix) {
        out += "    // " + std::to_string(in.addr) + ": " + in.disasm + "  (DD/FD — delegated to exec_prefix)\n";
        emit_icheck(out, "    ", in.addr);
        out += "    cpu.recomp_fetch(1, 0);\n";
        out += std::string("    cpu.") + (in.is_iy ? "recomp_prefix_iy" : "recomp_prefix_ix") + "();\n";
        if (in.ctrl != CTRL_NONE)
            out += "    " + std::string(trap_ref()) + std::to_string(in.addr) + "); // prefixed control-flow form (not exercised by wbml)\n";
        return;
    }
    // Per-instruction interrupt check (PROMPT §3 "Interrupts" / §5 counted
    // delivery): the interpreter delivers a vblank IRQ at the first instruction
    // boundary after k*66560 T-states; safe-point-only delivery lands mid-code
    // and diverges (the vblank handler reads work RAM the in-between
    // instructions wrote). So EVERY instruction checks the frame clock; the
    // rare crossing calls recomp_irq, which acknowledges at this exact
    // instruction (PC = this instruction's address) and runs the handler.
    //
    // EI's one-instruction mask (interpreter: m_after_ei): the instruction right
    // after an EI has its delivery check blocked, but the mask must be cleared
    // UNCONDITIONALLY there (the interpreter clears m_after_ei every step) and
    // the frame clock still advances. The `|| g_irq_line` term delivers a HELD
    // irq — a line asserted while IFF1 was 0 (e.g. during the tail-jumped main
    // loop) — at the FIRST instruction with IFF1=1, exactly like the
    // interpreter's per-step `m_irq_state && IFF1 && !m_after_ei` test; without
    // it a held irq would wait for the next boundary instead.
    emit_icheck(out, "    ", in.addr);
    // Fetch accounting: n_m1 M1 fetches + n_arg operand reads, exactly as the
    // interpreter charges them (recomp_fetch shares opcode_read/arg_read: T-states,
    // System 1 quirk, PC/R/Q side effects). Prefixed instructions (CB/ED/DD/FD)
    // fetch TWO M1 cycles — the prefix and the extension byte — then operands.
    {
        int n_m1 = 1;
        if (in.len >= 2) {
            u8 b0 = in.bytes[0];
            if (b0 == 0xCB || b0 == 0xED || b0 == 0xDD || b0 == 0xFD) n_m1 = 2;
        }
        int n_arg = in.len - n_m1;
        out += "    cpu.recomp_fetch(" + std::to_string(n_m1) + ", " + std::to_string(n_arg) + ");\n";
    }
    // Emit a jump: set PC to the target, add the taken-path T-cost (jr: nomreq_addr 5),
    // and `goto L_<target>` when the target is in this function, else a trap stub
    // (a cross-procedure goto cannot compile — C++ labels are function-scoped).
    // `cond` empty = unconditional, else a C condition expression.
    auto emit_jump = [&](const std::string &cond, bool is_jr) {
        std::string open = cond.empty() ? "    { " : "    if (" + cond + ") { ";
        out += open;
        if (is_jr) out += "cpu.m_tstates += 5; ";   // jr taken: nomreq_addr(PCD-1,5)
        out += "cpu.PC.w = " + hex16(in.target) + "; ";
        out += internal(in.target) ? ("goto L_" + std::to_string(in.target) + ";")
                                   : ("recomp_xfer(cpu, " + std::to_string(in.target) + ");");
        out += " }\n";
    };
    switch (in.mnem) {
    case M_NOP: out += "    // nop\n"; break;
    case M_DI:  out += "    cpu.IFF1 = cpu.IFF2 = 0;\n"; break;
    case M_EI:
        if (g_sound_cpu) out += "    cpu.ei();\n";   // IFF1=IFF2=1 + m_after_ei (one-insn mask)
        else out += "    cpu.IFF1 = cpu.IFF2 = 1; g_ei_block_pc = " + std::to_string(in.addr + 1) + ";\n";
        break;
               // MAME's EI takes effect after the NEXT instruction: the inline
               // check at addr+1 clears the mask (blocking delivery for that one
               // instruction) — exactly the interpreter's m_after_ei step.
    case M_HALT:
        out += "    // halt: idle-step; a wake runs the handler, which RETs to this\n";
        out += "    // HALT — so HALT re-executes (MAME behaviour).\n";
        out += "    cpu.halted = 1;\n";
        out += "    for (;;) {\n";
        emit_icheck(out, "        ", in.addr);
        out += "        if (!cpu.halted) { cpu.halted = 1; continue; }\n";
        out += "        cpu.halt_step();\n";   // M1 accounted (+4T, R++, Q, quirk), PC--
        out += "    }\n";
        break;
    // ld r,r'
    case M_LD_r_r: {
        int d = in.ops[0].reg & 7, s = in.ops[1].reg & 7;
        if (d==6)      out += "    cpu.wm(cpu.HL.w, " + r8_cpp(s) + ");\n";
        else if (s==6) out += "    " + r8_cpp(d) + " = cpu.rm(cpu.HL.w);\n";
        else           out += "    " + r8_cpp(d) + " = " + r8_cpp(s) + ";\n";
        break;
    }
    case M_LD_r_n: {
        int d = in.ops[0].reg & 7; u8 n = in.ops[1].imm8;
        if (d==6) out += "    cpu.wm(cpu.HL.w, " + hex8(n) + ");\n";
        else out += "    " + r8_cpp(d) + " = " + hex8(n) + ";\n";
        break;
    }
    case M_LD_rr_nn: out += "    " + r16_cpp(in.ops[0].reg) + " = " + hex16(in.ops[1].imm16) + ";\n"; break;
    case M_LD_SS_rr: out += "    cpu.SP.w = cpu.HL.w;\n"; break;
    // ld (nn),hl / ld (nn),a / ld hl,(nn) / ld a,(nn)
    case M_LD_HL_A:
        // ld (nn),hl stores TWO bytes — the interpreter does wm(a,HL.l); wm(a+1,HL.h)
        // (two memrq writes). Emitting a single wm(nn,HL.w) truncated HL.w to u8
        // (losing HL.h at nn+1) AND charged one memrq short. ld (nn),a is one byte.
        if (in.nops>1 && in.ops[1].kind==OP_R16) {
            u16 nn = in.ops[0].imm16;   // precompute nn+1 as its own literal: a hex
            out += "    cpu.wm(" + hex16(nn) + ", cpu.HL.l); cpu.wm(" + hex16((u16)(nn+1)) + ", cpu.HL.h);\n";   // literal ending in E mis-parses when glued to "+1"
        }
        else
            out += "    cpu.wm(" + hex16(in.ops[0].imm16) + ", cpu.AF.h);\n";
        break;
    case M_LD_A_HL:
        // ld hl,(nn) loads TWO bytes (interpreter: HL.l=rm(a); HL.h=rm(a+1));
        // ld a,(nn) loads one (AF.h=rm(a)). A single rm(nn) assigned to HL.w
        // truncated the load to one byte AND charged one memrq short.
        if (in.nops>1 && in.ops[1].kind==OP_R16) {
            u16 nn = in.ops[0].imm16;   // precompute nn+1 (see M_LD_HL_A note)
            out += "    cpu.HL.l = cpu.rm(" + hex16(nn) + "); cpu.HL.h = cpu.rm(" + hex16((u16)(nn+1)) + ");\n";
        }
        else
            out += "    cpu.AF.h = cpu.rm(" + hex16(in.ops[0].imm16) + ");\n";
        break;
    case M_LD_BC_A: out += "    cpu.wm(cpu.BC.w, cpu.AF.h);\n"; break;
    case M_LD_DE_A: out += "    cpu.wm(cpu.DE.w, cpu.AF.h);\n"; break;
    case M_LD_A_BC: out += "    cpu.AF.h = cpu.rm(cpu.BC.w);\n"; break;
    case M_LD_A_DE: out += "    cpu.AF.h = cpu.rm(cpu.DE.w);\n"; break;
    // ALU op r
    case M_ADD_A_r: out += "    cpu.add_a(" + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_ADC_A_r: out += "    cpu.adc_a(" + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_SUB_r:   out += "    cpu.sub("   + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_SBC_A_r: out += "    cpu.sbc_a(" + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_AND_r:   out += "    cpu.and_a(" + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_XOR_r:   out += "    cpu.xor_a(" + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_OR_r:    out += "    cpu.or_a("  + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    case M_CP_r:    out += "    cpu.cp("    + (in.ops[0].reg==6?std::string("cpu.rm(cpu.HL.w)"):r8_cpp(in.ops[0].reg)) + ");\n"; break;
    // ALU op n
    case M_ADD_A_n: out += "    cpu.add_a(" + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_ADC_A_n: out += "    cpu.adc_a(" + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_SUB_n:   out += "    cpu.sub("   + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_SBC_A_n: out += "    cpu.sbc_a(" + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_AND_n:   out += "    cpu.and_a(" + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_XOR_n:   out += "    cpu.xor_a(" + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_OR_n:    out += "    cpu.or_a("  + hex8(in.ops[0].imm8) + ");\n"; break;
    case M_CP_n:    out += "    cpu.cp("    + hex8(in.ops[0].imm8) + ");\n"; break;
    // inc/dec r ((HL) carries the core's rm_reg nomreq_addr(1) quirk)
    case M_INC_r: { int d=in.ops[0].reg&7; if(d==6) out+="    { cpu.m_tstates += 1; uint8_t v=cpu.rm(cpu.HL.w); v=cpu.inc8(v); cpu.wm(cpu.HL.w,v); }\n"; else out+="    "+r8_cpp(d)+" = cpu.inc8("+r8_cpp(d)+");\n"; break; }
    case M_DEC_r: { int d=in.ops[0].reg&7; if(d==6) out+="    { cpu.m_tstates += 1; uint8_t v=cpu.rm(cpu.HL.w); v=cpu.dec8(v); cpu.wm(cpu.HL.w,v); }\n"; else out+="    "+r8_cpp(d)+" = cpu.dec8("+r8_cpp(d)+");\n"; break; }
    // inc/dec rr (no flag effect, +2 T), add hl,rr
    case M_INC_rr: out += "    cpu.m_tstates += 2; " + r16_cpp(in.ops[0].reg) + "++;\n"; break;
    case M_DEC_rr: out += "    cpu.m_tstates += 2; " + r16_cpp(in.ops[0].reg) + "--;\n"; break;
    case M_ADD_HL_rr: out += "    cpu.add_hl(" + r16_pair_cpp(in.ops[1].reg) + ");\n"; break;
    case M_ADC_HL_rr: out += "    cpu.adc_hl(" + r16_pair_cpp(in.ops[1].reg) + ");\n"; break;
    case M_SBC_HL_rr: out += "    cpu.sbc_hl(" + r16_pair_cpp(in.ops[1].reg) + ");\n"; break;
    // IX/IY 16-bit ops (is_iy picks IY vs IX). inc/dec carry the core's 2 T-states;
    // add ix,rr routes through the shared add_pair.
    case M_LD_IDX_NN: out += "    cpu." + std::string(in.is_iy ? "IY" : "IX") + ".w = " + hex16(in.ops[0].imm16) + ";\n"; break;
    case M_INC_IX: out += "    cpu.m_tstates += 2; cpu." + std::string(in.is_iy ? "IY" : "IX") + ".w++;\n"; break;
    case M_DEC_IX: out += "    cpu.m_tstates += 2; cpu." + std::string(in.is_iy ? "IY" : "IX") + ".w--;\n"; break;
    case M_ADD_IX_rr: out += "    cpu.add_pair(cpu." + std::string(in.is_iy ? "IY" : "IX") + ", " + r16_pair_cpp(in.ops[1].reg) + ");\n"; break;
    case M_LD_NN_IDX: out += "    { u16 a_=" + hex16(in.ops[0].imm16) + "; cpu.wm(a_, cpu." + std::string(in.is_iy ? "IY" : "IX") + ".l); cpu.wm((u16)(a_+1), cpu." + std::string(in.is_iy ? "IY" : "IX") + ".h); cpu.WZ=(u16)(a_+1); }\n"; break;
    case M_LD_IDX_NNMEM: out += "    { u16 a_=" + hex16(in.ops[0].imm16) + "; cpu." + std::string(in.is_iy ? "IY" : "IX") + ".l=cpu.rm(a_); cpu." + std::string(in.is_iy ? "IY" : "IX") + ".h=cpu.rm((u16)(a_+1)); cpu.WZ=(u16)(a_+1); }\n"; break;
    case M_ED_LD_NN_RR: out += "    { u16 a_=" + hex16(in.ops[0].imm16) + "; cpu.wm(a_, " + r16_pair_cpp(in.ops[1].reg) + ".l); cpu.wm((u16)(a_+1), " + r16_pair_cpp(in.ops[1].reg) + ".h); }\n"; break;
    case M_ED_LD_RR_NN: out += "    { u16 a_=" + hex16(in.ops[0].imm16) + "; " + r16_pair_cpp(in.ops[1].reg) + ".l=cpu.rm(a_); " + r16_pair_cpp(in.ops[1].reg) + ".h=cpu.rm((u16)(a_+1)); }\n"; break;
    // accumulator rotates / cpu control
    case M_RLCA: out += "    cpu.rlca();\n"; break;
    case M_RRCA: out += "    cpu.rrca();\n"; break;
    case M_RLA:  out += "    cpu.rla();\n"; break;
    case M_RRA:  out += "    cpu.rra();\n"; break;
    case M_DAA:  out += "    cpu.daa();\n"; break;
    case M_CPL:  out += "    cpu.cpl();\n"; break;
    case M_SCF:  out += "    cpu.scf();\n"; break;
    case M_CCF:  out += "    cpu.ccf();\n"; break;
    case M_NEG:  out += "    cpu.neg();\n"; break;
    // push / pop via the shared primitives (push16: nomreq_ir(1) + 2 stores = 7T;
    // pop16: 2 loads = 6T) — ONE definition with the interpreter.
    case M_PUSH_rr: out += "    cpu.push16(" + r16_pair_cpp(in.ops[0].reg) + ");\n"; break;
    case M_POP_rr:  out += "    " + r16_cpp(in.ops[0].reg) + " = cpu.pop16();\n"; break;
    // CB group on register / (HL) — (HL) carries the core's rm_reg nomreq_addr(1)
    case M_RLC_r: case M_RRC_r: case M_RL_r: case M_RR_r:
    case M_SLA_r: case M_SRA_r: case M_SLL_r: case M_SRL_r:
    case M_RLC_HL: case M_RRC_HL: case M_RL_HL: case M_RR_HL:
    case M_SLA_HL: case M_SRA_HL: case M_SLL_HL: case M_SRL_HL: {
        static const char* fn[8] = {"rlc","rrc","rl","rr","sla","sra","sll","srl"};
        int rot = -1;
        if      (in.mnem==M_RLC_r||in.mnem==M_RLC_HL) rot=0; else if (in.mnem==M_RRC_r||in.mnem==M_RRC_HL) rot=1;
        else if (in.mnem==M_RL_r ||in.mnem==M_RL_HL)  rot=2; else if (in.mnem==M_RR_r ||in.mnem==M_RR_HL)  rot=3;
        else if (in.mnem==M_SLA_r||in.mnem==M_SLA_HL) rot=4; else if (in.mnem==M_SRA_r||in.mnem==M_SRA_HL) rot=5;
        else if (in.mnem==M_SLL_r||in.mnem==M_SLL_HL) rot=6; else rot=7;
        int d = (in.mnem >= M_RLC_HL && in.mnem <= M_SRL_HL) ? 6 : (in.ops[0].reg & 7);
        std::string val = (d==6) ? std::string("cpu.rm(cpu.HL.w)") : r8_cpp(d);
        std::string res = "cpu." + std::string(fn[rot]) + "(" + val + ")";
        if (d==6) out += "    { cpu.m_tstates += 1; uint8_t v=" + res + "; cpu.wm(cpu.HL.w, v); }\n";
        else out += "    " + r8_cpp(d) + " = " + res + ";\n";
        break;
    }
    case M_BIT_b_r: {
        int b = in.ops[0].bit;
        out += "    cpu.bit(" + std::to_string(b) + ", " + r8_cpp(in.ops[in.nops-1].reg & 7) + ");\n"; break;
    }
    case M_BIT_b_HL: {
        // BIT n,(HL): MAME bit_hl — X/Y come from the WZ high byte (possibly stale),
        // NOT from bit()'s value-derived X/Y. Mirror exec_cb's set_f exactly.
        int b = in.ops[0].bit;
        out += "    { cpu.m_tstates += 1; uint8_t v_=cpu.rm(cpu.HL.w);"
               " cpu.set_f((cpu.F() & CF) | HF | (flags().SZ_BIT[v_ & (1 << " + std::to_string(b) + ")] & ~(YF | XF))"
               " | ((cpu.WZ >> 8) & (YF | XF))); }\n"; break;
    }
    case M_RES_b_r: case M_SET_b_r: {
        const char* fn = (in.mnem==M_RES_b_r) ? "res" : "set";
        int b = in.ops[0].bit;
        out += "    " + r8_cpp(in.ops[1].reg & 7) + " = cpu." + std::string(fn) + "(" + std::to_string(b) + ", " + r8_cpp(in.ops[1].reg & 7) + ");\n";
        break;
    }
    case M_RES_b_HL: case M_SET_b_HL: {
        const char* fn = (in.mnem==M_RES_b_HL) ? "res" : "set";
        int b = in.ops[0].bit;
        out += "    { cpu.m_tstates += 1; uint8_t v=cpu.rm(cpu.HL.w); uint8_t r=cpu." + std::string(fn) + "(" + std::to_string(b) + ", v); cpu.wm(cpu.HL.w, r); }\n";
        break;
    }
    // jumps: unconditional jr / jp nn become goto; conditional become flag-conditioned
    // gotos (fall-through is the next emitted line); indirect jp (hl) still traps.
    // Taken paths set cpu.PC to the target (jr adds the nomreq_addr 5 T).
    case M_JR_e:
        emit_jump("", true); break;
    case M_JR_Z_e: case M_JR_NZ_e: case M_JR_C_e: case M_JR_NC_e:
        emit_jump(cond_cpp(in.cond), true); break;
    case M_DJNZ_e: // nomreq_ir(1); B--; jr_cond(B,0x10) => taken adds nomreq_addr 5
        out += "    cpu.m_tstates += 1;\n";
        if (!internal(in.target)) out += "    if (--cpu.BC.h) { cpu.PC.w = " + hex16(in.target) + "; recomp_xfer(cpu, " + std::to_string(in.target) + "); }\n";
        else out += "    if (--cpu.BC.h) { cpu.m_tstates += 5; cpu.PC.w = " + hex16(in.target) + "; goto L_" + std::to_string(in.target) + "; }\n";
        break;
    case M_JP_nn:
        if (in.conditional) emit_jump(cond_cpp(in.cond), false);
        else emit_jump("", false);
        break;
    case M_JP_HL:
        // Resolved jump table: dispatch on the runtime HL value against the statically
        // recovered targets. A target whose block lives in this function gets a goto;
        // the others (and an HL outside the table) trap.
        if (in.jp_targets.empty()) {
            // Standalone dynamic indirect jump (no resolved table): transfer to the
            // runtime HL target; the driver re-dispatches there. The target must itself
            // be recompiled — a dispatch miss is a hard error (PROMPT rule 2).
            out += "    // jp (hl): dynamic indirect jump (target = HL)\n";
            out += "    recomp_xfer(cpu, cpu.HL.w);\n";
            break;
        }
        out += "    // jp (hl): resolved jump table (" + std::to_string(in.jp_targets.size()) + " targets)\n";
        out += "    cpu.PC.w = cpu.HL.w;\n";
        for (u16 t : in.jp_targets) {
            if (internal(t)) out += "    if (cpu.HL.w == " + hex16(t) + ") goto L_" + std::to_string(t) + ";\n";
            else out += "    if (cpu.HL.w == " + hex16(t) + ") { recomp_xfer(cpu, " + std::to_string(t) + "); }\n";
        }
        out += "    " + std::string(trap_ref()) + std::to_string(in.addr) + "); // jp (hl) target outside the table\n";
        break;
    // call/ret: native control flow. `call nn` pushes the (statically known) return
    // address onto the emulated stack, native-calls the callee's function, then routes
    // to the return point; `ret` pops the emulated stack and native-returns. The callee
    // fn_<target> is emitted as its own function (see the per-procedure emit below).
    case M_CALL_nn: {
        u16 retaddr = (u16)(in.addr + in.len);
        if (in.conditional) out += "    if (" + cond_cpp(in.cond) + ") {\n";
        out += "        { z80::Pair t_; t_.w = " + std::to_string(retaddr) + "; cpu.push16(t_); }\n";
        out += "        " + callee_expr(in.target) + "\n";
        out += "        if (cpu.PC.w != " + std::to_string(retaddr) + ") recomp_xfer(cpu, cpu.PC.w); // stack trick: ret popped a redirect, not our retaddr\n";
        if (in.conditional) out += "    }\n";
        if (!internal(retaddr)) out += "    recomp_xfer(cpu, " + std::to_string(retaddr) + "); // cross-procedure return point\n";
        else out += "    goto L_" + std::to_string(retaddr) + ";\n";
        break;
    }
    case M_RST: {  // restart: push the return addr, native-call the fixed-vector routine
        u16 retaddr = (u16)(in.addr + in.len);
        out += "    { z80::Pair t_; t_.w = " + std::to_string(retaddr) + "; cpu.push16(t_); }\n";
        out += "    " + callee_expr(in.target) + "\n";
        out += "    if (cpu.PC.w != " + std::to_string(retaddr) + ") recomp_xfer(cpu, cpu.PC.w); // stack trick: ret popped a redirect, not our retaddr\n";
        if (!internal(retaddr)) out += "    recomp_xfer(cpu, " + std::to_string(retaddr) + "); // cross-procedure return point\n";
        else out += "    goto L_" + std::to_string(retaddr) + ";\n";
        break;
    }
    case M_RET:
        if (in.conditional) {
            // ret cc: nomreq_ir(1) always; taken -> pop + native return; not-taken falls
            // through to addr+len.
            out += "    cpu.m_tstates += 1;\n";
            out += "    if (" + cond_cpp(in.cond) + ") { cpu.PC.w = cpu.pop16(); return; }\n";
            if (!internal((u16)(in.addr + in.len))) out += "    recomp_xfer(cpu, " + std::to_string(in.addr + in.len) + "); // cross-procedure fallthrough\n";
            else out += "    goto L_" + std::to_string(in.addr + in.len) + ";\n";
        } else {
            out += "    cpu.PC.w = cpu.pop16(); return;\n";
        }
        break;
    case M_RETN: case M_RETI:
        // pop PC + IFF1 = IFF2 (MAME retn/reti; no extra nomreq in the core)
        out += "    cpu.PC.w = cpu.pop16(); cpu.IFF1 = cpu.IFF2; return;\n";
        break;
    // I/O: in a,(n) / out (n),a — the core forms the 16-bit port as n | (A << 8)
    // (MAME); cpu.in/out add the 4 T-states + route through the bus io_read/io_write.
    case M_IN_A_n:
        out += "    cpu.AF.h = cpu.in((u16)(" + hex8(in.ops[0].imm8) + " | (cpu.AF.h << 8)));\n"; break;
    case M_OUT_n_A:
        out += "    cpu.out((u16)(" + hex8(in.ops[0].imm8) + " | (cpu.AF.h << 8)), cpu.AF.h);\n"; break;
    // ex (sp),hl: exchange HL with the stack top (matches the core's 0xE3 exactly).
    case M_EX_SP_HL:
        out += "    { cpu.m_tstates += 2; u16 t_=cpu.pop16(); cpu.push16(cpu.HL); cpu.HL.w=t_; }\n";
        break;
    // register exchanges / interrupt mode / I-R transfers. A is AF.h (high byte), F is AF.l.
    case M_EX_DE_HL: out += "    { u16 t_=cpu.DE.w; cpu.DE.w=cpu.HL.w; cpu.HL.w=t_; }\n"; break;
    case M_EX_AF_AF: out += "    { u16 t_=cpu.AF.w; cpu.AF.w=cpu.AF2.w; cpu.AF2.w=t_; }\n"; break;
    case M_EXX: out += "    { u16 t_; t_=cpu.BC.w; cpu.BC.w=cpu.BC2.w; cpu.BC2.w=t_;"
                         " t_=cpu.DE.w; cpu.DE.w=cpu.DE2.w; cpu.DE2.w=t_;"
                         " t_=cpu.HL.w; cpu.HL.w=cpu.HL2.w; cpu.HL2.w=t_; }\n"; break;
    case M_IM0: out += "    cpu.IM = 0;\n"; break;
    case M_IM1: out += "    cpu.IM = 1;\n"; break;
    case M_IM2: out += "    cpu.IM = 2;\n"; break;
    // I/R transfers — mirror exec_ed exactly (LD I,A: nomreq_ir(1); LD A,I/R: +1 for
    // LD A,I and the IFF2-folded flag effect on both A-transfers).
    case M_LD_I_A: out += "    cpu.m_tstates += 1; cpu.I = cpu.AF.h;\n"; break;
    case M_LD_A_I: out += "    cpu.m_tstates += 1; cpu.AF.h = cpu.I; cpu.set_f((cpu.F() & CF) | flags().SZ[cpu.AF.h] | (cpu.IFF2 << 2));\n"; break;
    case M_LD_A_R: out += "    cpu.AF.h = cpu.R; cpu.set_f((cpu.F() & CF) | flags().SZ[cpu.AF.h] | (cpu.IFF2 << 2));\n"; break;
    case M_LD_R_A: out += "    cpu.R = cpu.AF.h;\n"; break;
    case M_RRD: out += "    cpu.rrd();\n"; break;
    case M_RLD: out += "    cpu.rld();\n"; break;
    // ED block operations — the core's primitives carry the full interruptible
    // semantics + T-state accounting (MAME-verified), so emission is a thin call.
    case M_LDI:  out += "    cpu.ldi();\n";  break;
    case M_LDD:  out += "    cpu.ldd();\n";  break;
    case M_CPI:  out += "    cpu.cpi();\n";  break;
    case M_CPD:  out += "    cpu.cpd();\n";  break;
    case M_INI:  out += "    cpu.ini();\n";  break;
    case M_IND:  out += "    cpu.ind();\n";  break;
    case M_OUTI: out += "    cpu.outi();\n"; break;
    case M_OUTD: out += "    cpu.outd();\n"; break;
    // (LDIR/LDDR/CPIR/CPDR/INIR/INDR/OTIR/OTDR are handled by the repeat-op
    //  loop at the top of emit_one — they re-execute until the PC rewind stops.)
    default:
        trap();
        break;
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <opcode_image.bin> [data_image.bin] [seeds.txt]\n", argv[0]);
        return 2;
    }
    bool emit_mode = false;
    int ai = 1;
    while (ai < argc) {
        std::string a(argv[ai]);
        if (a == "--emit") { emit_mode = true; ai++; }
        else if (a == "--sound-cpu") { g_sound_cpu = true; ai++; }
        else if (a == "--emit-ns" && ai + 1 < argc) { g_emit_ns = argv[ai + 1]; ai += 2; }
        else break;
    }
    std::string op_path = (ai < argc) ? argv[ai] : "";
    std::string da_path = (ai+1 < argc) ? argv[ai+1] : op_path;
    std::string seed_path = (ai+2 < argc) ? argv[ai+2] : "seeds/wbml.txt";
    if (op_path.empty()) { fprintf(stderr, "usage: %s [--emit] [--sound-cpu] <opcode_image.bin> [data_image.bin] [seeds.txt]\n", argv[0]); return 2; }

    auto op = load_file(op_path);
    auto da = load_file(da_path);
    if (op.empty()) { fprintf(stderr, "z80recomp: cannot read %s\n", op_path.c_str()); return 1; }
    if (da.empty()) da = op;

    // --- bank-remapped CPU-address views (PROMPT §2) ------------------------
    // WBML main ROM: 0x0000-0x7FFF fixed (image offset = address); the
    // 0x8000-0xBFFF window is BANKED — image offset 0x10000 + bank*0x4000 +
    // (a-0x8000), selected at runtime by the PPI bank latch (the board maps
    // it through prog_bank); >= 0xC000 is RAM, never code. Non-banked images
    // (sound CPU) map flat. Decoding the window through the raw image offset
    // would read the unmapped zero region (decrypted to keystream garbage).
    const bool banked = op.size() >= 0x20000;
    const int nviews = banked ? 4 : 1;
    std::vector<std::vector<u8>> opv(nviews, std::vector<u8>(0xC000, 0));
    std::vector<std::vector<u8>> dav(nviews, std::vector<u8>(0xC000, 0));
    for (int b = 0; b < nviews; b++) {
        for (u32 a = 0; a < 0xC000; a++) {
            u32 off = (a < 0x8000 || !banked) ? a : (0x10000u + (u32)b * 0x4000u + (a - 0x8000));
            if (off < op.size()) opv[b][a] = op[off];
            if (off < da.size()) dav[b][a] = da[off];
        }
    }

    // Seed entry points (all fixed region): fixed vectors + seeds/wbml.txt.
    std::set<u16> seeds = { 0x0000, 0x0008, 0x0010, 0x0018, 0x0020, 0x0028, 0x0030,
                            0x0038, 0x0066 };
    // Statically-resolved control-transfer targets (jr/jp/call/rst/jp-hl-table
    // entries, stack-trick redirects). These are GROUND-TRUTH instruction
    // boundaries: when overlap cleanup erases one (a bogus decode spanning it),
    // it is RESCUED below as a synthetic single-instruction procedure so its
    // dispatch entry survives without perturbing the block model (the 0x161C
    // `call $161C` case).
    std::set<u32> static_targets;
    std::set<u32> rescued;   // ground-truth keys erased by overlap cleanup
    {
        auto seeds_v = load_file(seed_path);
        if (!seeds_v.empty()) {
            std::string s(reinterpret_cast<const char*>(seeds_v.data()), seeds_v.size());
            size_t pos = 0;
            while (pos < s.size()) {
                size_t nl = s.find('\n', pos);
                std::string line = (nl == std::string::npos) ? s.substr(pos) : s.substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? s.size() : nl + 1;
                size_t hash = line.find('#');
                if (hash != std::string::npos) line = line.substr(0, hash);
                // trim
                size_t a = line.find_first_not_of(" \t");
                size_t b = line.find_last_not_of(" \t\r");
                if (a == std::string::npos) continue;
                line = line.substr(a, b - a + 1);
                if (line.empty()) continue;
                // format: [bank:]addr [name]
                std::string addrpart = line;
                size_t sp = line.find(' ');
                if (sp != std::string::npos) addrpart = line.substr(0, sp);
                size_t colon = addrpart.find(':');
                if (colon != std::string::npos) addrpart = addrpart.substr(colon + 1);
                seeds.insert((u16)std::strtoul(addrpart.c_str(), nullptr, 16));
            }
        }
    }

    // Recursive descent over (bank, addr) keys. A basic block starts at a
    // seed, a branch target, or the instruction after any control transfer.
    std::map<u32, Insn> decoded;                 // key -> instruction
    std::map<u32, std::vector<u32>> successors;  // key -> successor keys
    std::set<u32> leaders;                       // basic-block start keys
    std::vector<u32> worklist;
    for (u16 s : seeds) { worklist.push_back(key_fixed(s)); leaders.insert(key_fixed(s)); }
    if (getenv("Z80R_DB")) { u32 dbg = strtoul(getenv("Z80R_DB"), nullptr, 16);
        fprintf(stderr, "[dbg] seed %04X in set: %d\n", dbg, (int)seeds.count(dbg)); }

    // Per-bank-group sorted leader addresses (block_of works within a group:
    // the fixed region and each window bank are separate block spaces).
    std::map<int, std::vector<u16>> group_leaders;
    auto rebuild_group_leaders = [&]() {
        group_leaders.clear();
        for (u32 l : leaders) group_leaders[key_bank(l)].push_back(key_addr(l));
        for (auto &kv : group_leaders) std::sort(kv.second.begin(), kv.second.end());
    };
    rebuild_group_leaders();
    auto block_of = [&](u32 k) -> u32 {
        int g = key_bank(k);
        auto &v = group_leaders[g];
        u16 la = key_addr(k);
        if (!v.empty()) {
            auto it = std::upper_bound(v.begin(), v.end(), la);
            if (it != v.begin()) la = *(it - 1);
        }
        return group_key(g, la);
    };

    size_t guard = 0;
    const size_t MAX_INSNS = op.size() * 4 + 200000; // safety bound
    // Two-pass descent: the vblank handler redirects into the main loop with
    // `ld hl,nn; ex (sp),hl` + RET (stack tricks, PROMPT §3). Those targets
    // are entered by RET, not by a static edge, so pass 1 may miss them as
    // leaders; the scan after the loop adds them and re-runs the descent.
    for (int pass = 0; ; pass++) {
    while (!worklist.empty() && guard++ < MAX_INSNS) {
        u32 k = worklist.back(); worklist.pop_back();
        u16 addr = key_addr(k);
        int bank = key_bank(k);
        if (addr >= 0xC000) continue;              // RAM: never code
        if (decoded.count(k)) continue;
        int v = key_is_fixed(k) ? 0 : bank;
        Insn in;
        int len = decode(opv[v].data(), dav[v].data(), addr, in);
        if (len <= 0) len = 1;
        decoded[k] = in;

        u16 next = (u16)(addr + len);
        int g = key_bank(k);
        auto push_key = [&](u32 nk, bool leader = true) {
            if (key_addr(nk) >= 0xC000) return;
            if (leader) leaders.insert(nk);
            if (!decoded.count(nk)) worklist.push_back(nk);
        };
        // Fallthrough key within the same group (0xFFFFFFFF = leaves it).
        auto grp_next = [&]() -> u32 {
            if (next >= 0xC000) return 0xFFFFFFFFu;
            if (g == BANK_FIXED && next >= 0x8000) return 0xFFFFFFFFu;
            return group_key(g, next);
        };

        // jp (hl): static jump-table resolution (fixed region only — the
        // window's tables need per-bank heuristics; window jp (hl) traps).
        if (in.mnem == M_JP_HL) {
            std::vector<u16> targets;
            bool found = false; u16 base = 0;
            if (g == BANK_FIXED) {
                std::vector<u16> addrs;
                for (auto &kv : decoded)
                    if (key_bank(kv.first) == BANK_FIXED && key_addr(kv.first) <= addr)
                        addrs.push_back(key_addr(kv.first));
                std::sort(addrs.begin(), addrs.end());
                for (auto it = addrs.rbegin(); it != addrs.rend(); ++it) {
                    const Insn &pi = decoded[key_fixed(*it)];
                    if (pi.mnem == M_LD_rr_nn && pi.nops >= 2 && pi.ops[0].reg == R16_HL) {
                        base = pi.ops[1].imm16; found = true; break;
                    }
                    if (pi.ctrl == CTRL_RET || pi.ctrl == CTRL_CALL || pi.ctrl == CTRL_RST) break;
                }
            }
            if (found) {
                u16 prev = 0;
                for (int i = 0; i < 24 && (size_t)base + 2*i + 1 < 0xC000; i++) {
                    u16 w = (u16)(dav[0][base + 2*i] | (dav[0][base + 2*i + 1] << 8));
                    if (w >= 0x8000) break;
                    if (i > 0 && (w > prev ? w - prev : prev - w) > 0x100) break; // past the table
                    targets.push_back(w); prev = w;
                }
            }
            decoded[k].jp_targets = targets;
            for (u16 w : targets) {
                u32 tk = (w < 0x8000) ? key_fixed(w) : key_win(g, w);
                successors[k].push_back(tk);
                static_targets.insert(tk);
                push_key(tk);
            }
            continue;
        }

        // record successors + enqueue leaders
        switch (in.ctrl) {
        case CTRL_NONE: {
            u32 nk = grp_next();
            if (nk != 0xFFFFFFFFu) { successors[k].push_back(nk); push_key(nk, false); }  // block continues
            break;
        }
        case CTRL_JR:
        case CTRL_JP: {
            u16 t = in.target;
            if (t < 0x8000) {
                u32 tk = key_fixed(t);
                successors[k].push_back(tk);
                static_targets.insert(tk);
                push_key(tk);
            } else if (t < 0xC000) {
                // Window target: from fixed code the bank at transfer time is
                // the runtime latch — seed all 4 banks; from window code the
                // caller's bank (measured: WBML window code runs under its
                // entry bank).
                if (g == BANK_FIXED) {
                    for (int b = 0; b < 4; b++) { u32 tk = key_win(b, t); successors[k].push_back(tk); static_targets.insert(tk); push_key(tk); }
                } else {
                    u32 tk = key_win(g, t);
                    successors[k].push_back(tk);
                    static_targets.insert(tk);
                    push_key(tk);
                }
            }
            // t >= 0xC000: RAM — never code; the emitter traps transfers there.
            if (in.conditional) { u32 nk = grp_next(); if (nk != 0xFFFFFFFFu) { successors[k].push_back(nk); push_key(nk); } }
            break;
        }
        case CTRL_CALL: {
            u32 rk = grp_next();                      // return point
            if (rk != 0xFFFFFFFFu) { successors[k].push_back(rk); push_key(rk); }
            u16 t = in.target;
            if (t < 0x8000) {
                u32 ck = key_fixed(t);
                successors[k].push_back(ck);
                static_targets.insert(ck);
                push_key(ck);
            } else if (t < 0xC000) {
                if (g == BANK_FIXED) {
                    for (int b = 0; b < 4; b++) { u32 ck = key_win(b, t); successors[k].push_back(ck); static_targets.insert(ck); push_key(ck); }
                } else {
                    u32 ck = key_win(g, t);
                    successors[k].push_back(ck);
                    static_targets.insert(ck);
                    push_key(ck);
                }
            }
            break;
        }
        case CTRL_RET:
            // Unconditional RET: no fallthrough. ret cc: the NOT-taken case
            // falls through within the group.
            if (in.conditional) { u32 nk = grp_next(); if (nk != 0xFFFFFFFFu) { successors[k].push_back(nk); push_key(nk); } }
            break;
        case CTRL_EXIT:
            break;
        case CTRL_RST: {
            u32 rk = grp_next();
            if (rk != 0xFFFFFFFFu) { successors[k].push_back(rk); push_key(rk); }
            u32 vk = key_fixed(in.target);
            successors[k].push_back(vk);
            static_targets.insert(vk);
            push_key(vk);
            break;
        }
        }
    }

    // ex (sp),hl stack-trick scan: `ld hl,nn` immediately followed by
    // `ex (sp),hl` is a tail-jump setup — a later RET transfers control to nn
    // (the vblank handler does this into the main loop at 0x3AB/0x3B1). Add nn
    // as a leader/seed and re-run the descent (pass 2).
    if (pass == 0) {
        std::vector<u32> new_seeds;
        for (auto &kv : decoded) {
            u32 k = kv.first;
            const Insn &li = kv.second;
            if (li.mnem != M_LD_rr_nn || li.nops < 2 || li.ops[0].reg != R16_HL) continue;
            u16 nxt = (u16)(li.addr + li.len);
            u32 nk = (key_bank(k) == BANK_FIXED) ? key_fixed(nxt) : key_win(key_bank(k), nxt);
            auto it = decoded.find(nk);
            if (it == decoded.end() || it->second.mnem != M_EX_SP_HL) continue;
            u16 t = li.ops[1].imm16;
            u32 tk;
            if (t < 0x8000) tk = key_fixed(t);
            else if (t < 0xC000) tk = key_win(key_bank(k), t);
            else continue;
            if (!leaders.count(tk)) new_seeds.push_back(tk);
            static_targets.insert(tk);
        }
        if (!new_seeds.empty()) {
            for (u32 s : new_seeds) { leaders.insert(s); worklist.push_back(s); }
            rebuild_group_leaders();
            continue;   // re-run the descent
        }
    }
    break;
    }

    // Overlap cleanup (per bank group): the descent over-approximates (data
    // decoded as code), so a bogus jump target can land strictly INSIDE an
    // already-decoded instruction. Overlapping instructions break the
    // non-overlapping block model. Drop any instruction that starts inside
    // another's range, and any leader (non-fixed-vector) inside an
    // instruction range — transfers to them become trap stubs below.
    const std::set<u16> fixed_vectors = { 0x0000, 0x0008, 0x0010, 0x0018, 0x0020,
                                          0x0028, 0x0030, 0x0038, 0x0066 };
    for (bool changed = true; changed; ) {
        changed = false;
        std::set<int> groups;
        for (auto &kv : decoded) groups.insert(key_bank(kv.first));
        for (int g : groups) {
            std::vector<u16> starts;
            for (auto &kv : decoded) if (key_bank(kv.first) == g) starts.push_back(key_addr(kv.first));
            std::sort(starts.begin(), starts.end());
            for (size_t i = 1; i < starts.size(); ) {
                u16 a = starts[i-1], b = starts[i];
                u16 end = (u16)(a + decoded[group_key(g, a)].len);
                if (b < end) {
                    // A ground-truth entry (seed / fixed vector / statically-
                    // resolved transfer target) erased here is RESCUED below as
                    // a synthetic single-instruction procedure: an instruction
                    // spanning it is the bogus decode (data-as-code landing
                    // mid-instruction), but erasing it also removed its
                    // dispatch entry (the 0x35E7 seed and 0x161C `call $161C`
                    // cases). Rescue keeps the block model untouched — only
                    // the dispatch table gains an entry.
                    u32 bk = group_key(g, b);
                    if (g == BANK_FIXED && (seeds.count(b) || fixed_vectors.count(b))) rescued.insert(bk);
                    else if (static_targets.count(bk)) rescued.insert(bk);
                    decoded.erase(group_key(g, b)); starts.erase(starts.begin() + i); changed = true;
                }
                else ++i;
            }
            for (auto it = leaders.begin(); it != leaders.end(); ) {
                u32 l = *it;
                if (key_bank(l) != g) { ++it; continue; }
                u16 la = key_addr(l);
                if (g == BANK_FIXED && fixed_vectors.count(la)) { ++it; continue; }
                bool inside = false;
                auto bit = std::upper_bound(starts.begin(), starts.end(), la);
                if (bit != starts.begin()) {
                    --bit;
                    u16 end = (u16)(*bit + decoded[group_key(g, *bit)].len);
                    inside = (la > *bit && la < end);
                }
                if (inside) {
                    if (seeds.count(la) || static_targets.count(l)) rescued.insert(l);
                    it = leaders.erase(it); changed = true;
                }
                else ++it;
            }
        }
        if (changed) rebuild_group_leaders();
    }
    rebuild_group_leaders();

    // Assign each decoded instruction to its block (nearest leader in group).
    std::map<u32, std::vector<u32>> blocks; // block-start key -> insn keys
    for (auto &kv : decoded) blocks[block_of(kv.first)].push_back(kv.first);
    for (auto &kv : blocks) std::sort(kv.second.begin(), kv.second.end());

    if (emit_mode) {
        // Emit native C++: one function per procedure. A procedure entry is
        // the reset vector, a direct call target, an RST vector, or an IM1/NMI
        // vector; fixed entries become fn_<addr>, window entries fn_b<bank>_<addr>.
        // `call nn` native-calls (window calls dispatch on the runtime bank
        // latch); `ret` native-returns. Unsupported ops call recomp_trap(addr).
        std::set<u32> entries;
        entries.insert(key_fixed(0));
        entries.insert(key_fixed(0x38));   // IM1 vector — the interrupt hook fires it
        entries.insert(key_fixed(0x66));   // NMI vector (reserved)
        for (auto &kv : decoded) {
            u32 k = kv.first;
            if (kv.second.ctrl == CTRL_CALL) {
                u16 t = kv.second.target;
                if (t < 0x8000) entries.insert(key_fixed(t));
                else if (t < 0xC000) {
                    if (key_is_fixed(k)) { for (int b = 0; b < 4; b++) entries.insert(key_win(b, t)); }
                    else entries.insert(key_win(key_bank(k), t));
                }
            } else if (kv.second.ctrl == CTRL_RST) {
                entries.insert(key_fixed(kv.second.target));
            }
        }
        g_window_entries.clear();
        for (u32 e : entries) if (!key_is_fixed(e)) g_window_entries.insert(e);
        // Entry processing order: FIXED entries first, then window banks 0..3.
        // The directed assignment below is first-come-first-served, and the
        // window descents over-approximate (data decoded as code) — if window
        // entries ran first they would steal fixed-region blocks (measured:
        // a bank-1 garbage cone took the `pop bc; ret` tail at 0x10B0 from
        // its real owner). Fixed code is primary; bank 0 (the only bank whose
        // window code executes) precedes the other banks' cones.
        std::vector<u32> ev(entries.begin(), entries.end());
        std::sort(ev.begin(), ev.end(), [](u32 a, u32 b) {
            bool fa = key_is_fixed(a), fb = key_is_fixed(b);
            if (fa != fb) return fa;
            return a < b;
        });
        auto nearest_entry = [&](u32 b) -> u32 {
            std::vector<u32> ge;
            for (u32 e : ev) if (key_bank(e) == key_bank(b)) ge.push_back(e);
            if (ge.empty()) return b;
            std::sort(ge.begin(), ge.end());
            auto it = std::upper_bound(ge.begin(), ge.end(), b);
            return (it == ge.begin()) ? ge[0] : *(it - 1);
        };
        // Intra-procedural edges (assignment): fallthrough, jump targets, and
        // call/rst RETURN points — callees / ret are NOT followed. A fixed->
        // window jump is bank-dependent (not intra); window->window stays in
        // the caller's bank.
        auto intra = [&](u32 k, std::vector<u32> &out) {
            auto it = decoded.find(k);
            if (it == decoded.end()) return;
            const Insn &in = it->second;
            u16 a = key_addr(k);
            u16 nxt = (u16)(a + in.len);
            int g = key_bank(k);
            auto grp = [&](u16 x) -> u32 {
                if (x >= 0xC000) return 0xFFFFFFFFu;
                if (g == BANK_FIXED && x >= 0x8000) return 0xFFFFFFFFu;
                return group_key(g, x);
            };
            switch (in.ctrl) {
            case CTRL_NONE: { u32 n = grp(nxt); if (n != 0xFFFFFFFFu) out.push_back(n); break; }
            case CTRL_JR: case CTRL_JP:
                if (in.mnem == M_JP_HL) {
                    for (u16 t : in.jp_targets) {
                        u32 tk = (t < 0x8000) ? key_fixed(t) : (g == BANK_FIXED ? 0xFFFFFFFFu : key_win(g, t));
                        if (tk != 0xFFFFFFFFu) out.push_back(tk);
                    }
                } else {
                    u16 t = in.target;
                    if (t < 0x8000) out.push_back(key_fixed(t));
                    else if (t < 0xC000 && g != BANK_FIXED) out.push_back(key_win(g, t));
                    if (in.conditional) { u32 n = grp(nxt); if (n != 0xFFFFFFFFu) out.push_back(n); }
                }
                break;
            case CTRL_CALL: { u32 n = grp(nxt); if (n != 0xFFFFFFFFu) out.push_back(n); break; }
            case CTRL_RST:  { u32 n = grp(nxt); if (n != 0xFFFFFFFFu) out.push_back(n); break; }
            case CTRL_RET: if (in.conditional) { u32 n = grp(nxt); if (n != 0xFFFFFFFFu) out.push_back(n); } break;
            default: break;                              // EXIT: procedure ends
            }
        };
        // Assign blocks to procedures by DIRECTED reachability from each entry
        // (sorted); the first entry to reach a block owns it. This keeps every
        // call target a real function so calls work.
        std::map<u32, std::vector<u32>> proc_blocks; // entry -> block keys
        std::map<u32,u32> block_owner;               // block key -> owning entry
        std::set<u32> assigned, visited;
        for (u32 e : ev) {
            std::vector<u32> stack; stack.push_back(e);
            while (!stack.empty()) {
                u32 a = stack.back(); stack.pop_back();
                if (visited.count(a)) continue;
                visited.insert(a);
                u32 b = block_of(a);
                if (!assigned.count(b)) { assigned.insert(b); proc_blocks[e].push_back(b); block_owner[b] = e; }
                std::vector<u32> nxt; intra(a, nxt);
                for (u32 s : nxt) if (!visited.count(s)) stack.push_back(s);
            }
        }
        for (auto &kv : blocks) if (!assigned.count(kv.first)) {
            u32 e = nearest_entry(kv.first);
            proc_blocks[e].push_back(kv.first); block_owner[kv.first] = e;
        }
        // The IM1 vector (0x38) must be a callable procedure: the interrupt
        // hook native-calls fn_38. Its handler code is usually OWNED by another
        // entry (0x30 falls through into 0x38), leaving fn_38 empty. Duplicate
        // the handler's intra-procedural cone into fn_38: labels are
        // function-scoped, so the duplicate is self-contained.
        {
            const u32 im1 = key_fixed(0x38);
            std::set<u32> cone, seen;
            std::vector<u32> stack{ im1 };
            while (!stack.empty()) {
                u32 a = stack.back(); stack.pop_back();
                if (!seen.insert(a).second) continue;
                cone.insert(block_of(a));
                std::vector<u32> nxt; intra(a, nxt);
                for (u32 s : nxt) if (!seen.count(s)) stack.push_back(s);
            }
            for (u32 b : cone) {
                if (block_owner.count(b) && block_owner[b] == im1) continue;
                proc_blocks[im1].push_back(b);
            }
        }
        for (auto &kv : proc_blocks) std::sort(kv.second.begin(), kv.second.end());
        // Publish ownership + leaders for callee_expr (owner-based call
        // dispatch: a call target enters its owning procedure at the target's
        // label — the shared-code case needs no duplication).
        g_block_owner = block_owner;
        g_leaders = leaders;
        // Dispatch table: EVERY decoded instruction address -> owning procedure.
        // Cross-procedure transfers (fallthrough / goto / return point leaving
        // the current native function) longjmp to the driver, which re-dispatches
        // here — so any instruction address must be dispatchable, not just block
        // starts (a fallthrough target can land mid-block, e.g. 0x67).
        g_dispatch.clear();
        for (auto &kv : decoded) {
            u32 own = block_owner[block_of(kv.first)];
            g_dispatch[key_bank(kv.first)][key_addr(kv.first)] = fn_name(own);
        }

        // Rescue synthesis: ground-truth entries (seeds / statically-resolved
        // transfer targets) that overlap cleanup erased — because a bogus
        // decode spanned them — get a SYNTHETIC single-instruction procedure
        // + dispatch entry. This keeps the block model untouched (they are not
        // leaders and join no existing block, so no control-flow is rerouted —
        // protecting them in-place instead perturbed blocks and broke the
        // 661-frame parity), while transfers to them dispatch to the real
        // instruction. The procedure = entry switch at the entry + emit_one +
        // block-end fallthrough transfer back to the driver (continuation
        // re-dispatches at entry+len).
        for (u32 rk : rescued) {
            int bank = key_bank(rk);
            u16 addr = key_addr(rk);
            int v = key_is_fixed(rk) ? 0 : bank;
            Insn in;
            int len = decode(opv[v].data(), dav[v].data(), addr, in);
            if (len <= 0) continue;              // undecodable: leave as hard error
            in.addr = addr;
            decoded[rk] = in;
            // Synthetic block with a UNIQUE key (high bit set — real block keys
            // are (bank<<16)|addr < 0x1000000): a rescued entry can still be a
            // leader owning a real block (its instruction was erased but the
            // leader survived), and overwriting blocks[rk] would steal that
            // block's instructions (the 0x67 trap case).
            u32 synth = rk | 0x80000000u;
            blocks[synth] = { rk };
            // APPEND, not overwrite: proc_blocks[rk] may already own real
            // blocks (cone assignment — e.g. 0x14AE owning 0x14E7's block);
            // overwriting orphans them while their dispatch entries still
            // point at fn_rk (the 0x14E7 trap case). Appending keeps the real
            // blocks emitted AND adds the synthetic entry (case rk in the
            // entry switch -> L_rk).
            proc_blocks[rk].push_back(synth);
            block_owner[synth] = rk;
            g_dispatch[bank][addr] = fn_name(rk);
            // The procedure emit loop iterates `ev` — make sure fn_rk is emitted.
            bool in_ev = false;
            for (u32 e : ev) if (e == rk) { in_ev = true; break; }
            if (!in_ev) {
                ev.push_back(rk);
                std::sort(ev.begin(), ev.end(), [](u32 a, u32 b) {
                    bool fa = key_is_fixed(a), fb = key_is_fixed(b);
                    if (fa != fb) return fa;
                    return a < b;
                });
            }
            if (!key_is_fixed(rk)) g_window_entries.insert(rk);
        }

        if (getenv("Z80R_DB")) { u32 dbg = strtoul(getenv("Z80R_DB"), nullptr, 16);
            u32 dk = key_fixed(dbg);
            u32 bok = block_of(dk);
            fprintf(stderr, "[dbg] key %04X decoded: %d  in dispatch: %d  leader: %d  rescued: %d  block_of: %08X  insn_in_block: %d\n", dbg,
                    (int)decoded.count(dk),
                    (int)(g_dispatch.count(BANK_FIXED) ? g_dispatch[BANK_FIXED].count(key_addr(dbg)) : 0),
                    (int)leaders.count(dk), (int)rescued.count(dk), bok,
                    (int)(blocks.count(bok) && std::find(blocks[bok].begin(), blocks[bok].end(), dk) != blocks[bok].end())); }
        printf("// Generated by z80recomp --emit from %s (%zu insns, %zu blocks, %zu procs)\n",
               op_path.c_str(), decoded.size(), blocks.size(), ev.size());
        printf("#include \"z80/z80_core.h\"\n");
        printf("#include <csetjmp>\n");
        printf("using namespace z80;\n");
        if (!g_emit_ns.empty()) printf("namespace %s {\n", g_emit_ns.c_str());
        printf("void recomp_trap(unsigned addr);\n");
        printf("void recomp_hard_error(unsigned bank, unsigned addr);\n");
        for (u32 e : ev) printf("namespace { void %s(z80::Cpu&); }\n", fn_name(e).c_str()); // fwd decls
        // --- interrupt / frame-clock runtime (PROMPT §3 "Interrupts", §5 counted
        // delivery) + bank-latch accessor. See the comment block in the prelude. ---
        printf(R"EOF(
// ---------------------------------------------------------------------------
// Interrupt runtime (PROMPT §3 "Interrupts", §5 counted delivery).
// The recompiled code is one native function per procedure, so it cannot be
// interrupted mid-flight. Instead EVERY instruction carries
//     if (cpu.m_tstates >= g_next_irq) recomp_irq(cpu, addr);
// so the vblank IRQ is delivered at the SAME instruction boundary the
// interpreter/MAME takes it at (the frame clock is k * 66560 T-states, the
// cadence MAME's screen device produces). recomp_irq acknowledges with
// Cpu::take_interrupt's exact accounting for IM 0/1/2 (T(2) latency +
// per-mode T + bare wm16_sp push, HOLD_LINE acknowledge), then native-calls
// the recompiled 0x0038 procedure (fn_56). wbml runs IM 0 here: the bus
// vector 0xFF decodes as RST $38.
//
// The handler's RET normally pops the interrupted PC — the native call
// returns and that instruction executes after the handler, exactly like
// hardware. When the handler tail-jumps instead (ex (sp),hl into the main
// loop at 0x3AB/0x3B1, which resets SP and abandons the interrupted
// context), the popped PC differs and control is redirected to the driver
// via longjmp; the driver re-dispatches there through recomp_dispatch (every
// procedure carries an entry switch, so it can be entered at any block
// label). A native unwind to the driver (a RET popping outside the native
// call stack) re-dispatches at the popped PC the same way.
//
// EI's one-instruction mask: EI sets g_ei_block_pc to the next instruction's
// address; the INLINE check there clears the mask and skips delivery for that
// one instruction (the frame clock still advances) — exactly the interpreter's
// m_after_ei, which blocks check_interrupts for one step and is then cleared
// unconditionally. Delivery waits for the check after that.
// ---------------------------------------------------------------------------
namespace {
unsigned long long g_next_irq = 66560;      // next vblank boundary (k * period)
unsigned long long g_frame_period = 66560;  // T-states per frame (measured, MAME 0.264)
int g_irq_line = 0;                          // asserted vblank IRQ line (shadow)
unsigned long g_frame_count = 0;             // boundaries crossed so far
unsigned g_ei_block_pc = 0xFFFFFFFF;         // EI one-instruction mask target
std::jmp_buf *g_recomp_ctx = nullptr;        // driver resume context (redirects)
unsigned g_recomp_resume_pc = 0;             // redirect target after the ack
void (*g_frame_hook)(unsigned long, unsigned long long) = nullptr;
unsigned (*g_recomp_bank_fn)() = nullptr;   // board bank-latch provider (driver)
unsigned long g_recomp_fallback_count = 0;  // always 0: interpreter fallback removed (PROMPT rule 2)
unsigned recomp_fallback_count() { return g_recomp_fallback_count; }
// Sound-CPU validation aid: a driver-settable T-state stop. When g_sound_stop_t != 0
// the emitted sound code yields to the driver (recomp_xfer) at the first instruction
// boundary with m_tstates >= g_sound_stop_t, so a harness can run the recompiled sound
// CPU in bounded segments and compare against the interpreter at matching T-states.
// Default 0 = disabled (shipped builds never set it; the check is one compare-and-
// branch per instruction). g_sound_stop_hit tells the driver the last yield was a stop.
unsigned long long g_sound_stop_t = 0;
int g_sound_stop_hit = 0;
// Optional per-instruction boundary hook (audio co-scheduling): called at the
// TOP of every emitted sound-CPU instruction check, before check_interrupts —
// i.e. exactly at the previous instruction's end boundary. The audio host uses
// it to apply pending PSG writes and tick the PSG base units at every sound-CPU
// instruction boundary — the exact tick-generation point tools/psgaudio has by
// construction (it regenerates after every interpreter step). Default null =
// inert (one null check per instruction). The setter is emitted OUTSIDE this
// anonymous namespace (see recomp_set_psg_hook below) so drivers can reach it.
void (*g_psg_hook)(z80::Cpu &cpu) = nullptr;
// MAME wm16_sp: bare push, 2 x T(memrq), no nomreq (NOT push16's 7T).
void recomp_push_sp(z80::Cpu &cpu, unsigned pc)
{
    cpu.SP.w = (unsigned short)(cpu.SP.w - 1); cpu.wm(cpu.SP.w, (unsigned char)(pc >> 8));
    cpu.SP.w = (unsigned short)(cpu.SP.w - 1); cpu.wm(cpu.SP.w, (unsigned char)pc);
}
}
// The runtime bank latch (PROMPT §2): window calls dispatch on it. Without a
// provider (test harnesses) bank 0 is assumed.
unsigned g_recomp_bank() { return g_recomp_bank_fn ? g_recomp_bank_fn() : 0; }
void recomp_set_bank_fn(unsigned (*fn)()) { g_recomp_bank_fn = fn; }
void recomp_set_frame_period(unsigned long long p) { g_frame_period = p; g_next_irq = p; }
void recomp_set_resume_ctx(std::jmp_buf *ctx) { g_recomp_ctx = ctx; }
unsigned recomp_resume_pc() { return g_recomp_resume_pc; }
void recomp_set_frame_hook(void (*fn)(unsigned long, unsigned long long)) { g_frame_hook = fn; }
void recomp_set_sound_stop_t(unsigned long long t) { g_sound_stop_t = t; g_sound_stop_hit = 0; }
int recomp_sound_stop_hit() { return g_sound_stop_hit; }
void recomp_set_psg_hook(void (*fn)(z80::Cpu &cpu)) { g_psg_hook = fn; }

// Cross-procedure control transfer (the dispatch restructure): a fallthrough /
// goto / return point that leaves the current native function CANNOT be a C++
// goto (labels are function-scoped). Instead: set PC to the target and unwind
// to the driver via the resume context; the driver re-dispatches at the new PC
// through recomp_dispatch (every instruction address is a dispatch entry, and
// every procedure carries an entry switch at every instruction label). This is
// the same mechanism the handler tail-jump redirect already uses. The emulated
// stack is untouched, so a later RET pops correctly and (having unwound past
// the native call frames) re-dispatches through the driver loop.
void recomp_xfer(z80::Cpu &cpu, unsigned target)
{
    cpu.PC.w = (unsigned short)target;
    if (g_recomp_ctx) longjmp(*g_recomp_ctx, 1);
    recomp_trap(target);
}

// One vblank boundary crossed: sample (driver hook), assert the line, advance
// the clock. Runs exactly once per boundary — also when the check is EI-masked
// (the interpreter's m1run asserts/hashes before the step regardless of
// m_after_ei).
void recomp_boundary(z80::Cpu &cpu)
{
    if (g_frame_hook) g_frame_hook(g_frame_count, cpu.m_tstates);
    g_frame_count++;
    g_irq_line = 1;
    g_next_irq += g_frame_period;
}

void recomp_irq(z80::Cpu &cpu, unsigned addr)
{
    // (The EI mask was already handled by the inline check, which only calls
    // recomp_irq when the instruction is NOT masked.)
    // Vblank boundary crossed (the inline check detected it): sample, then assert.
    if (cpu.m_tstates >= g_next_irq) recomp_boundary(cpu);
    if (!g_irq_line || !cpu.IFF1) return;
    // --- acknowledge: mirror Cpu::take_interrupt for IM 0/1/2 exactly ---
    cpu.halted = 0;
    cpu.IFF1 = cpu.IFF2 = 0;
    cpu.R++;
    cpu.m_tstates += 2;                         // MAME interrupt latency
    u8 vec = cpu.m_bus->irq_vector();
    u16 target = cpu.PC.w;                      // IM0 NOP/EI: no control transfer
    if (cpu.IM == 2) {
        cpu.m_tstates += 5;                     // MAME CALL opcode timing
        recomp_push_sp(cpu, cpu.PC.w);          // wm16_sp(m_pc) pushes return addr first
        u16 a = (u16)((vec & 0xff) | (cpu.I << 8));
        u8 lo = cpu.rm(a), hi = cpu.rm((u16)(a + 1));   // rm16: T(3) per byte
        target = (u16)(hi << 8 | lo);
    } else if (cpu.IM == 1) {
        cpu.m_tstates += 5;                     // MAME RST $38 timing
        recomp_push_sp(cpu, cpu.PC.w);
        target = 0x0038;
    } else {                                    // IM 0 — wbml runs IM0 here: the
        if (vec != 0) {                         // bus vector 0xFF decodes as RST $38
            if ((vec & 0xC7) == 0xC7) { cpu.m_tstates += 5; recomp_push_sp(cpu, cpu.PC.w); target = vec & 0x38; }
            else if (vec == 0xFB) { cpu.m_tstates += 4; cpu.IFF1 = cpu.IFF2 = 1; }  // EI
            // else: MAME logs "unexpected opcode in im0" and treats it as NOP
        }
    }
    g_irq_line = 0;                             // HOLD_LINE acknowledge
    if (target == cpu.PC.w) return;             // IM0 NOP/EI: the instruction runs on
    cpu.PC.w = target;
    fn_56(cpu);                                 // native-call the recompiled 0x38 handler
    if (cpu.PC.w != addr) {                     // handler redirected (tail-jump):
        g_recomp_resume_pc = cpu.PC.w;          // unwind to the driver, which
        if (g_recomp_ctx) longjmp(*g_recomp_ctx, 1);
        recomp_trap(addr);                      // re-dispatches at the new PC
    }
    // else: normal return — the instruction at addr runs after the handler.
}

// (PROMPT rule 2 — "No interpreter in the shipped build": the interpreter
// fallback that once bridged dynamically-computed control targets has been
// REMOVED. A dispatch to an address with no recompiled code is now
// recomp_hard_error(bank, addr), provided by the platform/driver (see the
// declaration near the top of the emit). With every dynamic target seeded —
// including the $141A jump-table handlers — it never fires and
// recomp_fallback_count() stays 0: the game runs entirely as native C++.)
)EOF");
        for (u32 e : ev) {
            printf("namespace { void %s(z80::Cpu& cpu) {\n", fn_name(e).c_str());
            auto it = proc_blocks.find(e);
            // Entry dispatch: the function can be entered at ANY of its
            // instruction addresses. Cross-procedure transfers (recomp_xfer)
            // re-dispatch through the driver at an arbitrary PC — including
            // mid-block fallthrough targets (e.g. 0x67, whose leader 0x66's own
            // insn was overlap-cleaned) — so EVERY instruction gets a label and
            // an entry-switch case, not just block starts.
            if (it != proc_blocks.end()) {
                std::vector<u32> starts = it->second;
                // internal(target): the target instruction is emitted in THIS
                // function (owned or duplicated — the fn_38 handler cone). A
                // fixed procedure cannot hold a bank-dependent window target.
                std::set<u32> fn_insns;
                for (u32 s : starts) {
                    auto bit = blocks.find(s);
                    if (bit == blocks.end()) continue;
                    for (u32 a : bit->second) fn_insns.insert(a);
                }
                int ebank = key_bank(e);
                auto internal = [&](u16 t) -> bool {
                    if (t >= 0xC000) return false;
                    u32 tk;
                    if (t < 0x8000) tk = key_fixed(t);
                    else {
                        if (ebank == BANK_FIXED) return false;
                        tk = key_win(ebank, t);
                    }
                    return fn_insns.count(tk) != 0;
                };
                printf("    switch (cpu.PC.w) {\n");
                for (u32 a : fn_insns) printf("    case %u: goto L_%u;\n", key_addr(a), key_addr(a));
                printf("    }\n    %scpu.PC.w); // PC is not an entry of this procedure\n", trap_ref());
                for (u32 s : starts) {
                    auto bit = blocks.find(s);
                    if (bit == blocks.end()) continue;
                    for (u32 a : bit->second) {
                        printf("L_%u:\n", key_addr(a));
                        printf("    // %04X: %s\n", key_addr(a), decoded[a].disasm.c_str());
                        std::string line; emit_one(decoded[a], line, internal); fputs(line.c_str(), stdout);
                    }
                    // Fallthrough leaving this procedure: the emitted code
                    // would silently fall off the end of the function (a native
                    // return) — or worse, fall into the NEXT emitted block —
                    // instead of continuing at addr+len. Transfer to the driver,
                    // which re-dispatches at the fallthrough PC (the dispatch
                    // restructure: cross-procedure control flow is a longjmp +
                    // re-dispatch, not a C++ goto and not a trap).
                    //
                    // Covers plain ops (CTRL_NONE, always fall through) AND
                    // conditional jr/jp/djnz (the NOT-taken path falls through).
                    // Unconditional jr/jp always transfer; ret/ret-cc and
                    // call/rst route their own continuations in emit_one.
                    if (!bit->second.empty()) {
                        u32 last = bit->second.back();
                        const Insn &li = decoded[last];
                        bool ft = (li.ctrl == CTRL_NONE) ||
                                  (li.conditional && (li.ctrl == CTRL_JR || li.ctrl == CTRL_JP));
                        if (ft) {
                            u16 nx = (u16)(key_addr(last) + li.len);
                            if (!internal(nx))
                                printf("    recomp_xfer(cpu, %u); // fallthrough leaves this procedure\n",
                                       nx);
                        }
                    }
                }
            }
            printf("} } // %s\n", fn_name(e).c_str());
        }
        // Driver dispatch: arbitrary PC -> owning procedure (entered via its
        // entry switch at that instruction's label). Every decoded instruction
        // address is a dispatch entry (cross-procedure fallthroughs land
        // mid-block). Window PCs dispatch on the runtime bank latch (PROMPT §2).
        // An UNDECODED code-region PC (< 0xC000) is a dynamic target the static
        // descent never reached — per PROMPT rule 2 that is a HARD ERROR naming
        // (bank, addr) via recomp_hard_error (platform-provided); the fix is to
        // seed it and recompile. With every dynamic target seeded it never fires.
        // PC >= 0xC000 is RAM, never code: a dispatch there is a real bug, trap.
        printf("void recomp_dispatch(z80::Cpu &cpu) {\n");
        printf("    unsigned pc = cpu.PC.w;\n");
        printf("    if (pc >= 0x8000 && pc < 0xC000) {\n");
        printf("        unsigned bank = g_recomp_bank();\n");
        // IF/ELSE chain, NOT switch/case: a switch's cases fall through without
        // an explicit break — the original switch form fell from case N into
        // case N+1 (re-switching on the SAME pc), so any window re-dispatch
        // whose pc was not decoded in bank N+1 hard-errored as (N+1, pc).
        // Latent until the co-scheduling T-state stop made window re-dispatches
        // happen (parity runs execute window code via internal gotos only);
        // found by the audio host's fill-loop re-dispatch (HANDOFF fact 39).
        for (int b = 0; b < 4; b++) {
            printf("        %s(bank == %d) {\n            switch (pc) {\n", b == 0 ? "if" : "else if", b);
            for (auto &kv : g_dispatch[b]) {
                printf("            case %u: %s(cpu); break;\n", kv.first, kv.second.c_str());
            }
            printf("            default: %s%d, pc);\n            }\n        }\n", hard_error_ref(), b);
        }
        printf("        else { %spc); }\n", trap_ref());
        printf("        return;\n    }\n");
        printf("    switch (pc) {\n");
        for (auto &kv : g_dispatch[BANK_FIXED]) {
            printf("    case %u: %s(cpu); break;\n", kv.first, kv.second.c_str());
        }
        printf("    default: if (pc < 0x8000) %s0, pc); else %spc);\n    }\n}\n", hard_error_ref(), trap_ref());
        printf("namespace { void wbml_recompiled(z80::Cpu& cpu) { cpu.PC.w = 0; fn_%u(cpu); } }\n", 0u);
        if (!g_emit_ns.empty()) printf("} // namespace %s\n", g_emit_ns.c_str());
        return 0;
    }

    // Disassembly listing, grouped by bank region.
    size_t total_insn = decoded.size();
    printf("; z80recomp recursive-descent disassembly of %s\n", op_path.c_str());
    printf("; %zu instructions (seeds: %zu)\n", total_insn, seeds.size());
    std::set<int> groups;
    for (auto &kv : decoded) groups.insert(key_bank(kv.first));
    for (int g : groups) {
        std::vector<u32> ks;
        for (auto &kv : decoded) if (key_bank(kv.first) == g) ks.push_back(kv.first);
        std::sort(ks.begin(), ks.end());
        printf("\n; ---- %s (%zu insns) ----\n",
               g == BANK_FIXED ? "fixed 0x0000-0x7FFF" : (std::string("bank ") + std::to_string(g) + " window").c_str(),
               ks.size());
        u32 cur_block = 0xFFFFFFFF;
        for (u32 k : ks) {
            u32 b = block_of(k);
            if (b != cur_block) { cur_block = b; printf("\n%04X_:\n", key_addr(b)); }
            const Insn &in = decoded[k];
            printf("%04X: ", key_addr(k));
            for (int i = 0; i < in.len; i++) printf("%02X ", in.bytes[i]);
            int pad = 9 - in.len * 3; for (int i = 0; i < pad; i++) printf(" ");
            printf("; %s", in.disasm.c_str());
            auto sit = successors.find(k);
            if (sit != successors.end() && !sit->second.empty()) {
                printf("   ->");
                for (u32 t : sit->second) {
                    if (key_is_fixed(t)) printf(" %04X", key_addr(t));
                    else printf(" b%d:%04X", key_bank(t), key_addr(t));
                }
            }
            printf("\n");
        }
    }
    fprintf(stderr, "z80recomp: decoded %zu instructions into %zu basic blocks\n",
            total_insn, blocks.size());
    return 0;
}
