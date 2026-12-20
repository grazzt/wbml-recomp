// z80_decode.h — structured Z80 decoder shared by the static recompiler.
//
// PROMPT-recompd §3: "a Z80 decoder shared by the disassembler and the recompiler."
// This decoder produces a structured Insn (mnemonic, operands, length, control-flow
// kind + target) from a flat opcode-view image. It does NOT execute anything; it is
// the static-analysis front end. The reference interpreter (src/z80) remains the
// behavioural oracle; this decoder must agree with it on instruction length and
// control-flow for every statically reachable instruction (checked by z80recomp_gate).
//
// Decoding follows MAME's Z80 executor (src/devices/cpu/z80/z80.cpp) for the
// undocumented / quirk cases: SLL (CB 3x), the DDCB/FDCB register forms, ED block
// ops, and the IX/IY displacement-before-opcode CB encoding (DD CB <d> <op>).
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace z80recomp {

using u8 = uint8_t;
using u16 = uint16_t;
using s8 = int8_t;

// --- mnemonics (ids stable for diffing; kept adjacent to their operand kinds) ---
enum Mnemonic {
    M_NOP, M_STOP, // STOP unused on Z80 but kept for completeness
    // 8-bit loads
    M_LD_r_r, M_LD_r_n, M_LD_r_HL, M_LD_HL_r, M_LD_HL_n,
    // 16-bit loads
    M_LD_rr_nn, M_LD_SS_rr, M_LD_rr_SS, M_LD_HL_IX_nn, M_LD_IDX_NN, M_LD_NN_IDX, M_LD_IDX_NNMEM, M_ED_LD_NN_RR, M_ED_LD_RR_NN,
    M_LD_A_BC, M_LD_A_DE, M_LD_A_HL, M_LD_BC_A, M_LD_DE_A, M_LD_HL_A,
    M_LD_HL_IX_A,
    // exchange / translate / block
    M_EX_DE_HL, M_EX_AF_AF, M_EXX, M_EX_SP_HL,
    M_RRD, M_RLD,
    M_LDI, M_LDD, M_LDIR, M_LDDR, M_CPI, M_CPD, M_CPIR, M_CPDR,
    M_INI, M_IND, M_INIR, M_INDR, M_OUTI, M_OUTD, M_OTIR, M_OTDR,
    // 16-bit arithmetic
    M_ADD_HL_rr, M_ADC_HL_rr, M_SUB_HL_rr, M_SBC_HL_rr, M_INC_rr, M_DEC_rr,
    M_ADD_IX_rr, M_INC_IX, M_DEC_IX,
    // 8-bit arithmetic
    M_ADD_A_r, M_ADC_A_r, M_SUB_r, M_SBC_A_r, M_AND_r, M_XOR_r, M_OR_r, M_CP_r,
    M_ADD_A_n, M_ADC_A_n, M_SUB_n, M_SBC_A_n, M_AND_n, M_XOR_n, M_OR_n, M_CP_n,
    M_INC_r, M_DEC_r,
    // general-purpose
    M_DAA, M_CPL, M_NEG, M_CCF, M_SCF,
    // rotate / shift ( accumulator )
    M_RLCA, M_RRCA, M_RLA, M_RRA,
    // CB group
    M_RLC_r, M_RRC_r, M_RL_r, M_RR_r, M_SLA_r, M_SRA_r, M_SLL_r, M_SRL_r,
    M_RLC_HL, M_RRC_HL, M_RL_HL, M_RR_HL, M_SLA_HL, M_SRA_HL, M_SLL_HL, M_SRL_HL,
    M_BIT_b_r, M_RES_b_r, M_SET_b_r,
    M_BIT_b_HL, M_RES_b_HL, M_SET_b_HL,
    // jump / call / return
    M_JP_nn, M_JP_HL, M_JP_IX, M_JP_C_nn, M_JP_Z_nn, M_JP_NC_nn, M_JP_NZ_nn,
    M_JP_P_nn, M_JP_M_nn, M_JP_PE_nn, M_JP_PO_nn,
    M_JR_e, M_JR_Z_e, M_JR_NZ_e, M_JR_C_e, M_JR_NC_e, M_DJNZ_e,
    M_CALL_nn, M_CALL_Z_nn, M_CALL_NZ_nn, M_CALL_C_nn, M_CALL_NC_nn,
    M_CALL_P_nn, M_CALL_M_nn, M_CALL_PE_nn, M_CALL_PO_nn,
    M_RET, M_RET_Z, M_RET_NZ, M_RET_C, M_RET_NC, M_RET_P, M_RET_M, M_RET_PE, M_RET_PO,
    M_RETN, M_RETI,
    M_RST,
    // stack
    M_PUSH_rr, M_POP_rr,
    // IN / OUT
    M_IN_A_n, M_OUT_n_A, M_IN_r_C, M_OUT_C_r,
    // block IN/OUT covered above
    // Z80 interrupt / CPU control
    M_EI, M_DI, M_IM0, M_IM1, M_IM2,
    M_LD_I_A, M_LD_R_A, M_LD_A_I, M_LD_A_R,
    // HALT / unknown
    M_HALT, M_ILD,
};

// condition codes (for conditional branch/call/ret)
enum Cond { CC_NZ, CC_Z, CC_NC, CC_C, CC_PO, CC_PE, CC_P, CC_M };

// operand kinds
enum OpKind {
    OP_NONE, OP_R8, OP_R16, OP_COND, OP_A8,      // A8 = the accumulator (always 'a')
    OP_IMM8, OP_IMM16, OP_REL8, OP_PORT8, OP_BIT,
    OP_HL_MEM,          // (HL)
    OP_IXD_MEM,         // (IX+d) / (IY+d)
    OP_IMM16_IX,        // a 16-bit absolute used with IX/IY (ld ix,nn etc.)
};

// 8-bit register ids (order matches the Z80 rrr field: b c d e h l (hl) a)
enum R8 { R_B, R_C, R_D, R_E, R_H, R_L, R_HL, R_A };
// 16-bit register pair ids. NOTE: the push/pop rr field encodes bc/de/hl/AF
// (the Z80 has NO push/pop sp — field 3 is AF, and the core implements 0xF1/0xF5
// as AF = pop16()/push16(AF)). R16_AF is a distinct id so the push/pop decoder
// can tell it apart from R16_SP (ld sp,nn / inc sp / sbc hl,sp ...).
enum R16 { R16_BC, R16_DE, R16_HL, R16_SP, R16_AF = 4 };

struct Operand {
    OpKind kind = OP_NONE;
    int  reg = 0;    // R8 / R16 / Cond id
    int  bit = 0;    // OP_BIT: 0..7
    u16  imm16 = 0;  // OP_IMM16 / OP_IMM16_IX / target
    u8   imm8 = 0;   // OP_IMM8 / OP_PORT8
    s8   rel = 0;    // OP_REL8
    s8   disp = 0;   // OP_IXD_MEM displacement
};

enum CtrlKind {
    CTRL_NONE,        // not a transfer of control
    CTRL_JR,          // relative jump (JR / DJNZ)
    CTRL_JP,          // absolute jump
    CTRL_CALL,        // absolute call
    CTRL_RET,         // return
    CTRL_RST,         // restart
    CTRL_EXIT,        // HALT / STOP / unknown-terminator (treat as block end)
};

struct Insn {
    u16  addr = 0;
    u8   bytes[4] = {0,0,0,0};
    int  len = 0;
    Mnemonic mnem = M_ILD;
    Cond   cond = CC_NZ;       // meaningful for conditional CTRL_*
    bool   conditional = false;
    Operand ops[3];
    int    nops = 0;
    CtrlKind ctrl = CTRL_NONE;
    u16  target = 0;           // absolute target (JP/CALL/RST) or addr+len+rel (JR)
    bool target_is_rel = false;
    bool writes_mem = false;
    bool reads_mem = false;
    bool uses_ix = false;      // DD/FD-prefixed
    bool is_iy = false;        // FD (IY) when true, DD (IX) when false
    bool is_prefix_cb = false; // CB / DDCB / FDCB group
    bool is_prefix_ed = false;
    std::string disasm;        // rendered mnemonic+operands (MAME disassembler syntax)
    std::vector<u16> jp_targets; // resolved jp (hl) jump-table targets (M_JP_HL only)
    bool cross_proc = false;     // jump target lies in another procedure -> emit a trap stub
};

// Decode one instruction at `addr`. `op` is the opcode-view image, `da` the
// data-view image (for System 1 MC-8123 they differ; pass the same buffer for a
// plain single-map ROM such as the sound CPU). Returns the instruction length
// (1..4), or 0 if the byte is not a valid opcode (treated as a 1-byte .byte).
int decode(const u8 *op, const u8 *da, u16 addr, Insn &out);

// Render an Insn to MAME-disassembler-style text (for string-diffing against MAME).
std::string render(const Insn &in);

} // namespace z80recomp