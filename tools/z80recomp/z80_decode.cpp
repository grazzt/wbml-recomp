// z80_decode.cpp — structured Z80 decoder implementation.
//
// Byte order / operand fetch follows the MAME Z80 executor. For System 1 MC-8123 the
// opcode-view (`op`) and data-view (`da`) differ; instruction bytes come from `op`,
// immediate/displacement bytes from `da` (matching MAME's split address_map). For a
// single-map ROM (sound CPU) the caller passes the same buffer for both.
#include "z80_decode.h"

namespace z80recomp {

namespace {

// Convenience accessors. `pc` points at the first byte of the current instruction.
struct Ctx {
    const u8 *op;
    const u8 *da;
    u16 pc;
    u8 ob(int n) const { return op[(pc + n) & 0xFFFF]; }   // opcode-view byte
    u8 db(int n) const { return da[(pc + n) & 0xFFFF]; }   // data-view byte (imm/disp)
    u16 imm16() const { return (u16)db(1) | ((u16)db(2) << 8); }
    u16 imm16_ix() const { return (u16)db(2) | ((u16)db(3) << 8); }  // DD/FD 16-bit imm sits at offset 2-3
};

const char *R8N[8] = {"b","c","d","e","h","l","(hl)","a"};
const char *R16N[4] = {"bc","de","hl","sp"};
const char *CCN[8] = {"nz","z","nc","c","po","pe","p","m"};

// 8-bit reg field -> R8 id; the (hl) slot is index 6.
inline int r8(int f) { return f & 7; }

void set_op(Insn &in, int i, OpKind k, int reg = 0, int bit = 0, u16 imm16 = 0,
            u8 imm8 = 0, s8 rel = 0, s8 disp = 0)
{
    Operand &o = in.ops[i];
    o.kind = k; o.reg = reg; o.bit = bit; o.imm16 = imm16; o.imm8 = imm8; o.rel = rel; o.disp = disp;
    if (in.nops < i + 1) in.nops = i + 1;
}

// Build the disasm string from mnemonic + operands.
std::string render_impl(const Insn &in);

// ---- CB group (rot/shift/bit/res/set), shared by CB, DDCB, FDCB ----
// `memsel`: how to render the (hl)/(ix+d) operand. regname is the register mnemonic suffix.
Mnemonic cb_mnemonic(int op, Operand &memop)
{
    int grp = (op >> 6) & 3;      // 0=rot, 1=bit, 2=res, 3=set
    int rot = (op >> 3) & 7;
    (void)memop;
    if (grp == 0) {
        switch (rot) {
        case 0: return M_RLC_r; case 1: return M_RRC_r; case 2: return M_RL_r; case 3: return M_RR_r;
        case 4: return M_SLA_r; case 5: return M_SRA_r; case 6: return M_SLL_r; case 7: return M_SRL_r;
        }
    }
    if (grp == 1) return M_BIT_b_r;
    if (grp == 2) return M_RES_b_r;
    return M_SET_b_r;
}

} // namespace

int decode(const u8 *op, const u8 *da, u16 addr, Insn &out)
{
    out = Insn{};
    out.addr = addr;
    Ctx c{op, da, addr};
    u8 b = c.ob(0);
    out.bytes[0] = b;

    auto fin = [&](int len, Mnemonic m) {
        out.len = len; out.mnem = m;
        for (int i = 0; i < len && i < 4; i++) out.bytes[i] = c.ob(i); // raw opcode-view bytes
        out.target_is_rel = (out.ctrl == CTRL_JR);
        out.disasm = render_impl(out);
        return len;
    };

    // ---- prefixes ----
    if (b == 0xCB) {
        // CB: DD CB <disp> <op> when preceded by DD/FD is handled in exec_prefix; here a
        // bare CB is the plain form: CB <op>.
        u8 op2 = c.ob(1);
        out.bytes[1] = op2;
        out.is_prefix_cb = true;
        int r = r8(op2);
        bool mem = (r == 6);
        if ((op2 >> 6) & 3) { // bit/res/set
            set_op(out, 0, OP_BIT, 0, (op2 >> 3) & 7);
            set_op(out, 1, mem ? OP_HL_MEM : OP_R8, r);
            out.mnem = cb_mnemonic(op2, out.ops[1]);
            // remap to the (HL) variants for the mem case
            if (mem) {
                if (out.mnem == M_BIT_b_r) out.mnem = M_BIT_b_HL;
                else if (out.mnem == M_RES_b_r) out.mnem = M_RES_b_HL;
                else out.mnem = M_SET_b_HL;
            }
        } else {
            out.mnem = cb_mnemonic(op2, out.ops[0]);
            set_op(out, 0, mem ? OP_HL_MEM : OP_R8, r);
            if (mem) {
                switch ((op2 >> 3) & 7) {
                case 0: out.mnem = M_RLC_HL; break; case 1: out.mnem = M_RRC_HL; break; case 2: out.mnem = M_RL_HL; break;
                case 3: out.mnem = M_RR_HL; break; case 4: out.mnem = M_SLA_HL; break; case 5: out.mnem = M_SRA_HL; break;
                case 6: out.mnem = M_SLL_HL; break; case 7: out.mnem = M_SRL_HL; break;
                }
            }
        }
        return fin(2, out.mnem);
    }

    if (b == 0xED) {
        u8 op2 = c.ob(1);
        out.bytes[1] = op2;
        out.is_prefix_ed = true;
        // Mirror Cpu::exec_ed exactly (the interpreter is the MAME-verified reference).
        // IN r,(C) / OUT (C),r share 0x40-0x7F with ADC/SBC/NEG/IM/etc., selected by
        // (op&7); handle them first. Neither CPU uses the r,(C) form (the main CPU uses
        // port I/O, the sound CPU has no I/O), but decode for completeness.
        if ((op2 & 1) == 0 && op2 >= 0x40 && op2 <= 0x7F && (op2 & 0x07) == 0) {
            out.mnem = M_IN_r_C; set_op(out,0,OP_R8,0); set_op(out,1,OP_R8,(op2>>3)&7); return fin(2, out.mnem);
        }
        if ((op2 & 1) == 1 && op2 >= 0x41 && op2 <= 0x79 && (op2 & 0x07) == 1) {
            out.mnem = M_OUT_C_r; set_op(out,0,OP_R8,(op2>>3)&7); set_op(out,1,OP_R8,R_A); return fin(2, out.mnem);
        }
        switch (op2) {
        // SBC / ADC HL,rr (ED 42/4A/52/5A/62/6A/72/7A)
        case 0x42: out.mnem = M_SBC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_BC); break;
        case 0x4A: out.mnem = M_ADC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_BC); break;
        case 0x52: out.mnem = M_SBC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_DE); break;
        case 0x5A: out.mnem = M_ADC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_DE); break;
        case 0x62: out.mnem = M_SBC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_HL); break;
        case 0x6A: out.mnem = M_ADC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_HL); break;
        case 0x72: out.mnem = M_SBC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_SP); break;
        case 0x7A: out.mnem = M_ADC_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,R16_SP); break;
        // LD (nn),rr / LD rr,(nn) — 16-bit immediate at offset 2-3 -> imm16_ix()
        case 0x43: out.mnem = M_ED_LD_NN_RR; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_BC); out.writes_mem=true; return fin(4,out.mnem);
        case 0x4B: out.mnem = M_ED_LD_RR_NN; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_BC); return fin(4,out.mnem);
        case 0x53: out.mnem = M_ED_LD_NN_RR; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_DE); out.writes_mem=true; return fin(4,out.mnem);
        case 0x5B: out.mnem = M_ED_LD_RR_NN; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_DE); return fin(4,out.mnem);
        case 0x63: out.mnem = M_ED_LD_NN_RR; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_HL); out.writes_mem=true; return fin(4,out.mnem);
        case 0x6B: out.mnem = M_ED_LD_RR_NN; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_HL); return fin(4,out.mnem);
        case 0x73: out.mnem = M_ED_LD_NN_RR; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_SP); out.writes_mem=true; return fin(4,out.mnem);
        case 0x7B: out.mnem = M_ED_LD_RR_NN; set_op(out,0,OP_IMM16,0,0,c.imm16_ix()); set_op(out,1,OP_R16,R16_SP); return fin(4,out.mnem);
        // NEG (+ undocumented mirrors)
        case 0x44: case 0x4C: case 0x54: case 0x5C: case 0x64: case 0x6C: case 0x74: case 0x7C:
            out.mnem = M_NEG; break;
        // RETN (+ mirrors)
        case 0x45: case 0x4D: case 0x55: case 0x5D: case 0x65: case 0x6D: case 0x75: case 0x7D:
            out.mnem = M_RETN; out.ctrl=CTRL_RET; break;
        // IM (+ mirrors) — MAME: 0x46/4E/66/6E -> IM0, 0x56/76 -> IM1, 0x5E/7E -> IM2
        case 0x46: case 0x4E: case 0x66: case 0x6E: out.mnem = M_IM0; break;
        case 0x56: case 0x76: out.mnem = M_IM1; break;
        case 0x5E: case 0x7E: out.mnem = M_IM2; break;
        // LD I,A / LD R,A / LD A,I / LD A,R
        case 0x47: out.mnem = M_LD_I_A; break;
        case 0x4F: out.mnem = M_LD_R_A; break;
        case 0x57: out.mnem = M_LD_A_I; break;
        case 0x5F: out.mnem = M_LD_A_R; break;
        // RRD / RLD
        case 0x67: out.mnem = M_RRD; break;
        case 0x6F: out.mnem = M_RLD; break;
        // Block transfer/search operations
        case 0xA0: out.mnem = M_LDI; break;
        case 0xA1: out.mnem = M_CPI; break;
        case 0xA2: out.mnem = M_INI; break;
        case 0xA3: out.mnem = M_OUTI; break;
        case 0xA8: out.mnem = M_LDD; break;
        case 0xA9: out.mnem = M_CPD; break;
        case 0xAA: out.mnem = M_IND; break;
        case 0xAB: out.mnem = M_OUTD; break;
        case 0xB0: out.mnem = M_LDIR; break;
        case 0xB1: out.mnem = M_CPIR; break;
        case 0xB2: out.mnem = M_INIR; break;
        case 0xB3: out.mnem = M_OTIR; break;
        case 0xB8: out.mnem = M_LDDR; break;
        case 0xB9: out.mnem = M_CPDR; break;
        case 0xBA: out.mnem = M_INDR; break;
        case 0xBB: out.mnem = M_OTDR; break;
        default: out.mnem = M_NOP; break;   // undefined ED -> NOP (MAME behaviour)
        }
        return fin(2, out.mnem);
    }

    if (b == 0xDD || b == 0xFD) {
        // IX/IY prefix. The displacement precedes the opcode for CB; for other
        // index-eligible opcodes the standard operand bytes follow.
        bool iy = (b == 0xFD);
        u8 op2 = c.ob(1);
        out.bytes[1] = op2;
        out.uses_ix = true;
        out.is_iy = iy;
        if (op2 == 0xCB) {
            // DD CB <disp> <op>  (displacement from data view, op byte from opcode view)
            u8 disp = c.db(2);
            u8 op3 = c.ob(3);
            out.bytes[2] = disp; out.bytes[3] = op3;
            out.is_prefix_cb = true;
            int r = r8(op3);
            set_op(out, 0, OP_BIT, 0, (op3 >> 3) & 7);
            set_op(out, 1, OP_IXD_MEM, r, 0, 0, 0, 0, (s8)disp);
            out.mnem = cb_mnemonic(op3, out.ops[1]);
            if (((op3 >> 6) & 3) == 0) {
                // rotate group on (ix+d) or register
                out.mnem = cb_mnemonic(op3, out.ops[1]);
            }
            return fin(4, out.mnem);
        }
        // index-eligible 16-bit / control opcodes
        switch (op2) {
        case 0x09: case 0x19: case 0x29: case 0x39:
            out.mnem = M_ADD_IX_rr; set_op(out,0,OP_R16,iy?R16_SP:R16_HL); // placeholder; refined in render
            set_op(out,1,OP_R16,(op2==0x09)?R16_BC:(op2==0x19)?R16_DE:(op2==0x29)?(iy?R16_SP:R16_HL):R16_SP);
            return fin(2, out.mnem);
        case 0x21: out.mnem = M_LD_IDX_NN; set_op(out,0,OP_IMM16_IX,0,0,c.imm16_ix()); return fin(4, out.mnem); // ld ix,nn / ld iy,nn
        case 0x22: out.mnem = M_LD_NN_IDX; set_op(out,0,OP_IMM16_IX,0,0,c.imm16_ix()); return fin(4, out.mnem); // ld (nn),ix / ld (nn),iy
        case 0x23: out.mnem = M_INC_rr; set_op(out,0,OP_R16, iy?R16_SP:R16_HL); out.mnem=M_INC_IX; return fin(2, out.mnem);
        case 0x2B: out.mnem = M_DEC_IX; return fin(2, out.mnem);
        case 0x2A: out.mnem = M_LD_IDX_NNMEM; set_op(out,0,OP_IMM16_IX,0,0,c.imm16_ix()); return fin(4, out.mnem); // ld ix,(nn) / ld iy,(nn)
        case 0x34: case 0x35: {
            s8 d = (s8)c.db(2);
            out.mnem = (op2==0x34)?M_INC_r:M_DEC_r;
            set_op(out,0,OP_IXD_MEM,0,0,0,0,0,d);
            return fin(3, out.mnem);
        }
        case 0x36: {
            s8 d = (s8)c.db(2); u8 n = c.db(3);
            out.mnem = M_LD_HL_n;
            set_op(out,0,OP_IXD_MEM,0,0,0,n,0,d);
            return fin(4, out.mnem);
        }
        case 0x3A: out.mnem = M_LD_A_HL; set_op(out,0,OP_IMM16_IX,0,0,c.imm16()); return fin(4, out.mnem);
        default: break;
        }
        // Generic: the LD matrix (0x40-0x7F), the ALU matrix (0x80-0xBF), the
        // remaining index-eligible ops, and anything else. The EMITTER delegates
        // execution of EVERY DD/FD-prefixed instruction to the runtime
        // exec_prefix (recomp_prefix_ix/iy — the interpreter's own code), so only
        // the LENGTH (CFG alignment) and the control-flow kind matter here; the
        // length must mirror exec_prefix's dispatch byte-for-byte:
        //   INC/DEC SP, INC/DEC IXH/IXL, POP/EX/PUSH/LD SP,IX : 2 bytes
        //   LD IXH/IXL,n                                       : 3 bytes
        //   JP (IX)                                            : 2 bytes (dynamic; unused by wbml)
        //   DD 76 -> HALT (exec_main re-decode)                : 2 bytes
        //   LD matrix: (IX+d)-eligible (src=6 or dst_grp=6) -> 3 (DD op disp);
        //              HX/LX-eligible (src/dst 4/5)           -> 2 (no disp);
        //              otherwise exec_main re-decodes unprefixed -> 1 + len.
        //   ALU matrix: src=6 -> 3; src=4/5 -> 2; else re-decode -> 1 + len.
        //   anything else: exec_main re-decodes the unprefixed opcode (DD/FD
        //   ignored) -> 1 + len(unprefixed). The unprefixed opcode is at addr+1.
        out.uses_ix = true; out.is_iy = iy;
        auto redecode = [&]() {   // DD/FD + unprefixed opcode (exec_main path)
            Insn s2; int sl2 = decode(op, da, addr + 1, s2);
            if (sl2 <= 0) { out.ctrl = CTRL_NONE; return fin(2, M_ILD); }
            out.ctrl = s2.ctrl; out.target = s2.target;
            return fin(1 + sl2, M_ILD);
        };
        switch (op2) {
        case 0x33: case 0x3B: case 0x24: case 0x25: case 0x2C: case 0x2D:
        case 0xE1: case 0xE3: case 0xE5: case 0xF9:
            out.ctrl = CTRL_NONE; return fin(2, M_ILD);
        case 0x26: case 0x2E:
            out.ctrl = CTRL_NONE; return fin(3, M_ILD);
        case 0xE9:
            out.ctrl = CTRL_JP; out.target = 0; return fin(2, M_JP_IX);
        }
        if (op2 == 0x76) { out.ctrl = CTRL_EXIT; return fin(2, M_HALT); }
        if (op2 >= 0x40 && op2 <= 0x7F) {
            int src = op2 & 7, dst_grp = (op2 >> 3) & 7;
            bool eligible = (src == 6) || (src == 4) || (src == 5) ||
                            (dst_grp == 4 || dst_grp == 5 || dst_grp == 6);
            if (!eligible) return redecode();
            out.ctrl = CTRL_NONE;
            return fin((src == 6 || dst_grp == 6) ? 3 : 2, M_ILD);
        }
        if (op2 >= 0x80 && op2 <= 0xBF) {
            int src = op2 & 7;
            if (src == 6)     { out.ctrl = CTRL_NONE; return fin(3, M_ILD); }
            if (src == 4 || src == 5) { out.ctrl = CTRL_NONE; return fin(2, M_ILD); }
            return redecode();
        }
        return redecode();
    }

    // ---- main opcode map ----
    // 0x00 nop
    if (b == 0x00) { out.mnem = M_NOP; return fin(1, out.mnem); }
    if (b == 0x76) { out.mnem = M_HALT; out.ctrl = CTRL_EXIT; return fin(1, out.mnem); }
    if (b == 0xF3) { out.mnem = M_DI; return fin(1, out.mnem); }
    if (b == 0xFB) { out.mnem = M_EI; return fin(1, out.mnem); }

    // ld rr,nn (0x01 bc, 0x11 de, 0x21 hl, 0x31 sp): (b & 0xCF)==0x01
    if ((b & 0xCF) == 0x01) {
        out.mnem = M_LD_rr_nn; set_op(out,0,OP_R16,(b>>4)&3); set_op(out,1,OP_IMM16,0,0,c.imm16());
        return fin(3, out.mnem);
    }
    // jr / djnz / jr cond
    if (b == 0x18) { out.mnem=M_JR_e; out.ctrl=CTRL_JR; set_op(out,0,OP_REL8,0,0,0,0,(s8)c.db(1)); out.target=(u16)(addr+2+(s8)c.db(1)); return fin(2,out.mnem); }
    if (b == 0x10) { out.mnem=M_DJNZ_e; out.ctrl=CTRL_JR; out.conditional=true; out.cond=CC_NZ; set_op(out,0,OP_REL8,0,0,0,0,(s8)c.db(1)); out.target=(u16)(addr+2+(s8)c.db(1)); return fin(2,out.mnem); }
    if (b == 0x20) { out.mnem=M_JR_NZ_e; out.ctrl=CTRL_JR; out.conditional=true; out.cond=CC_NZ; set_op(out,0,OP_REL8,0,0,0,0,(s8)c.db(1)); out.target=(u16)(addr+2+(s8)c.db(1)); return fin(2,out.mnem); }
    if (b == 0x28) { out.mnem=M_JR_Z_e; out.ctrl=CTRL_JR; out.conditional=true; out.cond=CC_Z; set_op(out,0,OP_REL8,0,0,0,0,(s8)c.db(1)); out.target=(u16)(addr+2+(s8)c.db(1)); return fin(2,out.mnem); }
    if (b == 0x30) { out.mnem=M_JR_NC_e; out.ctrl=CTRL_JR; out.conditional=true; out.cond=CC_NC; set_op(out,0,OP_REL8,0,0,0,0,(s8)c.db(1)); out.target=(u16)(addr+2+(s8)c.db(1)); return fin(2,out.mnem); }
    if (b == 0x38) { out.mnem=M_JR_C_e; out.ctrl=CTRL_JR; out.conditional=true; out.cond=CC_C; set_op(out,0,OP_REL8,0,0,0,0,(s8)c.db(1)); out.target=(u16)(addr+2+(s8)c.db(1)); return fin(2,out.mnem); }

    // jp nn family
    if (b == 0xC3) { out.mnem=M_JP_nn; out.ctrl=CTRL_JP; set_op(out,0,OP_IMM16,0,0,c.imm16()); out.target=c.imm16(); return fin(3,out.mnem); }
    if (b == 0xE9) { out.mnem=M_JP_HL; out.ctrl=CTRL_JP; return fin(1,out.mnem); }
    if (b == 0xF9) { out.mnem=M_LD_SS_rr; set_op(out,0,OP_R16,R16_SP); set_op(out,1,OP_R16,R16_HL); return fin(1,out.mnem); }
    if ((b & 0xC7) == 0xC2) { // jp cc,nn  (0xC2 nz,0xCA z,0xD2 nc,0xDA c,0xE2 po,0xEA pe,0xF2 p,0xFA m)
        static const Cond jc[8] = {CC_NZ,CC_Z,CC_NC,CC_C,CC_PO,CC_PE,CC_P,CC_M};
        out.mnem=M_JP_nn; out.ctrl=CTRL_JP; out.conditional=true; out.cond=jc[(b>>3)&7];
        set_op(out,0,OP_COND,0,(b>>3)&7); set_op(out,1,OP_IMM16,0,0,c.imm16()); out.target=c.imm16();
        return fin(3,out.mnem);
    }
    // call nn family
    if (b == 0xCD) { out.mnem=M_CALL_nn; out.ctrl=CTRL_CALL; set_op(out,0,OP_IMM16,0,0,c.imm16()); out.target=c.imm16(); return fin(3,out.mnem); }
    if ((b & 0xC7) == 0xC4) { // call cc,nn (0xC4 nz,0xCC z,0xD4 nc,0xDC c,0xE4 po,0xEC pe,0xF4 p,0xFC m)
        static const Cond cc[8] = {CC_NZ,CC_Z,CC_NC,CC_C,CC_PO,CC_PE,CC_P,CC_M};
        out.mnem=M_CALL_nn; out.ctrl=CTRL_CALL; out.conditional=true; out.cond=cc[(b>>3)&7];
        set_op(out,0,OP_COND,0,(b>>3)&7); set_op(out,1,OP_IMM16,0,0,c.imm16()); out.target=c.imm16();
        return fin(3,out.mnem);
    }
    // ret family
    if (b == 0xC9) { out.mnem=M_RET; out.ctrl=CTRL_RET; return fin(1,out.mnem); }
    if ((b & 0xC7) == 0xC0) { // ret cc (0xC0 nz,0xC8 z,0xD0 nc,0xD8 c,0xE0 po,0xE8 pe,0xF0 p,0xF8 m)
        static const Cond rc[8] = {CC_NZ,CC_Z,CC_NC,CC_C,CC_PO,CC_PE,CC_P,CC_M};
        out.mnem=M_RET; out.ctrl=CTRL_RET; out.conditional=true; out.cond=rc[(b>>3)&7];
        set_op(out,0,OP_COND,0,(b>>3)&7);
        return fin(1,out.mnem);
    }
    // rst
    if ((b & 0xC7) == 0xC7) { out.mnem=M_RST; out.ctrl=CTRL_RST; set_op(out,0,OP_IMM16,0,b & 0x38); out.target=b & 0x38; return fin(1,out.mnem); }
    // in / out (n),a
    if (b == 0xD3) { out.mnem=M_OUT_n_A; set_op(out,0,OP_PORT8,0,0,0,c.db(1)); out.writes_mem=true; return fin(2,out.mnem); }
    if (b == 0xDB) { out.mnem=M_IN_A_n; set_op(out,0,OP_PORT8,0,0,0,c.db(1)); out.reads_mem=true; return fin(2,out.mnem); }
    // push / pop
    if ((b & 0xCF) == 0xC5) { out.mnem=M_PUSH_rr; int rr=(b>>4)&3; set_op(out,0,OP_R16, rr==3 ? R16_AF : rr); return fin(1,out.mnem); }
    if ((b & 0xCF) == 0xC1) { out.mnem=M_POP_rr;  int rr=(b>>4)&3; set_op(out,0,OP_R16, rr==3 ? R16_AF : rr); return fin(1,out.mnem); }
    // ex (sp),hl
    if (b == 0xE3) { out.mnem=M_EX_SP_HL; return fin(1,out.mnem); }
    // ex de,hl / ex af,af' / exx
    if (b == 0xEB) { out.mnem=M_EX_DE_HL; return fin(1,out.mnem); }
    if (b == 0x08) { out.mnem=M_EX_AF_AF; return fin(1,out.mnem); }
    if (b == 0xD9) { out.mnem=M_EXX; return fin(1,out.mnem); }
    // accum / cpu control single-byte
    if (b == 0x27) { out.mnem=M_DAA; return fin(1,out.mnem); }
    if (b == 0x2F) { out.mnem=M_CPL; return fin(1,out.mnem); }
    if (b == 0x37) { out.mnem=M_SCF; return fin(1,out.mnem); }
    if (b == 0x3F) { out.mnem=M_CCF; return fin(1,out.mnem); }
    if (b == 0x07) { out.mnem=M_RLCA; return fin(1,out.mnem); }
    if (b == 0x0F) { out.mnem=M_RRCA; return fin(1,out.mnem); }
    if (b == 0x17) { out.mnem=M_RLA; return fin(1,out.mnem); }
    if (b == 0x1F) { out.mnem=M_RRA; return fin(1,out.mnem); }

    // ld r,r' (0x40-0x7F, excluding 0x76 halt handled above)
    if (b >= 0x40 && b <= 0x7F) {
        int dst = (b >> 3) & 7, src = b & 7;
        out.mnem = M_LD_r_r;
        set_op(out,0, dst==6?OP_HL_MEM:OP_R8, dst);
        set_op(out,1, src==6?OP_HL_MEM:OP_R8, src);
        if (dst==6 || src==6) { out.reads_mem = (src==6); out.writes_mem = (dst==6); }
        return fin(1, out.mnem);
    }
    // ALU op r (0x80-0xBF)
    if (b >= 0x80 && b <= 0xBF) {
        int alu = (b >> 3) & 7, r = b & 7;
        static const Mnemonic am[8] = {M_ADD_A_r,M_ADC_A_r,M_SUB_r,M_SBC_A_r,M_AND_r,M_XOR_r,M_OR_r,M_CP_r};
        out.mnem = am[alu];
        set_op(out,0, r==6?OP_HL_MEM:OP_R8, r);
        if (r==6) out.reads_mem = true;
        return fin(1, out.mnem);
    }
    // inc/dec rr (0x03,0x13,0x23,0x3b), add hl,rr (0x09,0x19,0x29,0x39),
    // inc/dec r (0x04..), ld r,n (0x06..), etc. — handled by the remaining patterns.
    if ((b & 0xCF) == 0x03) { out.mnem=M_INC_rr; set_op(out,0,OP_R16,(b>>4)&3); return fin(1,out.mnem); }
    if ((b & 0xCF) == 0x0B) { out.mnem=M_DEC_rr; set_op(out,0,OP_R16,(b>>4)&3); return fin(1,out.mnem); }
    if ((b & 0xCF) == 0x09) { out.mnem=M_ADD_HL_rr; set_op(out,0,OP_R16,R16_HL); set_op(out,1,OP_R16,(b>>4)&3); return fin(1,out.mnem); }
    // inc/dec r8 (0x04,0x0C,0x14,0x1C,0x24,0x2C,0x34? no 0x34 is (hl)) pattern x04/x0C..: r fields
    if ((b & 0xC7) == 0x04) { // inc r : b c d e h l (hl) a
        int rr = (b >> 3) & 7;
        out.mnem = M_INC_r;
        set_op(out,0, rr==6?OP_HL_MEM:OP_R8, rr);
        if (rr==6) out.writes_mem=true;
        return fin(1, out.mnem);
    }
    if ((b & 0xC7) == 0x05) { // dec r
        int rr = (b >> 3) & 7;
        out.mnem = M_DEC_r;
        set_op(out,0, rr==6?OP_HL_MEM:OP_R8, rr);
        if (rr==6) out.writes_mem=true;
        return fin(1, out.mnem);
    }
    // ld r,n (0x06,0x0E,0x16,0x1E,0x26,0x2E,0x36,0x3E)
    if ((b & 0xC7) == 0x06) { // ld r,n
        int rr = (b >> 3) & 7;
        out.mnem = M_LD_r_n;
        set_op(out,0, rr==6?OP_HL_MEM:OP_R8, rr);
        set_op(out,1, OP_IMM8, 0,0,0, c.db(1));
        if (rr==6) out.writes_mem=true;
        return fin(2, out.mnem);
    }
    // ALU op n (0xC6,0xCE,0xD6,0xDE,0xE6,0xEE,0xF6,0xFE)
    if ((b & 0xC7) == 0xC6) {
        static const Mnemonic an[8] = {M_ADD_A_n,M_ADC_A_n,M_SUB_n,M_SBC_A_n,M_AND_n,M_XOR_n,M_OR_n,M_CP_n};
        out.mnem = an[(b>>3)&7];
        set_op(out,0,OP_IMM8,0,0,0,c.db(1));
        return fin(2, out.mnem);
    }
    // ld (bc),a / ld (de),a / ld a,(bc) / ld a,(de)
    if (b == 0x02) { out.mnem=M_LD_BC_A; out.writes_mem=true; return fin(1,out.mnem); }
    if (b == 0x12) { out.mnem=M_LD_DE_A; out.writes_mem=true; return fin(1,out.mnem); }
    if (b == 0x0A) { out.mnem=M_LD_A_BC; out.reads_mem=true; return fin(1,out.mnem); }
    if (b == 0x1A) { out.mnem=M_LD_A_DE; out.reads_mem=true; return fin(1,out.mnem); }
    // ld (nn),hl / ld hl,(nn) / ld (nn),a / ld a,(nn) — op0=nn, op1=the transferred reg
    if (b == 0x22) { out.mnem=M_LD_HL_A; set_op(out,0,OP_IMM16,0,0,c.imm16()); set_op(out,1,OP_R16,R16_HL); out.writes_mem=true; return fin(3,out.mnem); }
    if (b == 0x2A) { out.mnem=M_LD_A_HL; set_op(out,0,OP_IMM16,0,0,c.imm16()); set_op(out,1,OP_R16,R16_HL); out.reads_mem=true; return fin(3,out.mnem); }
    if (b == 0x32) { out.mnem=M_LD_HL_A; set_op(out,0,OP_IMM16,0,0,c.imm16()); set_op(out,1,OP_R8,R_A); out.writes_mem=true; return fin(3,out.mnem); }
    if (b == 0x3A) { out.mnem=M_LD_A_HL; set_op(out,0,OP_IMM16,0,0,c.imm16()); set_op(out,1,OP_R8,R_A); out.reads_mem=true; return fin(3,out.mnem); }

    // fallback: treat as 1-byte unknown
    out.mnem = M_ILD;
    return fin(1, out.mnem);
}

namespace {

std::string fmt_u16(u16 v) { char t[8]; snprintf(t, sizeof t, "%04X", v); return std::string("$") + t; }

std::string render_impl(const Insn &in)
{
    auto opstr = [&](const Operand &o) -> std::string {
        switch (o.kind) {
        case OP_R8: return R8N[o.reg & 7];
        case OP_R16: return o.reg == R16_AF ? "af" : R16N[o.reg & 3];
        case OP_COND: return CCN[o.reg & 7];
        case OP_HL_MEM: return "(hl)";
        case OP_IXD_MEM: { char t[16]; snprintf(t,sizeof t,"(ix%+d)",(int)o.disp); return t; }
        case OP_IMM8: { char t[8]; snprintf(t,sizeof t,"$%02X",o.imm8); return t; }
        case OP_IMM16: case OP_IMM16_IX: return fmt_u16(o.imm16);
        case OP_REL8: { int t=(int)o.rel; char b[16]; snprintf(b,sizeof b,"%+d",t); return std::string(b); }
        case OP_PORT8: { char t[8]; snprintf(t,sizeof t,"$%02X",o.imm8); return t; }
        case OP_BIT: { char t[4]; snprintf(t,sizeof t,"%d",o.bit); return t; }
        default: return "";
        }
    };
    std::string m;
    switch (in.mnem) {
    case M_NOP: return "nop";
    case M_HALT: return "halt";
    case M_DI: return "di";
    case M_EI: return "ei";
    case M_RLCA: return "rlca"; case M_RRCA: return "rrca"; case M_RLA: return "rla"; case M_RRA: return "rra";
    case M_DAA: return "daa"; case M_CPL: return "cpl"; case M_SCF: return "scf"; case M_CCF: return "ccf";
    case M_NEG: return "neg";
    case M_RET: return in.conditional ? (std::string("ret ") + CCN[in.cond]) : "ret";
    case M_RETN: return "retn"; case M_RETI: return "reti";
    case M_EXX: return "exx"; case M_EX_DE_HL: return "ex de,hl"; case M_EX_AF_AF: return "ex af,af'";
    case M_EX_SP_HL: return "ex (sp),hl";
    case M_JP_HL: return "jp (hl)";
    case M_RST: return "rst " + fmt_u16(in.target);
    default: break;
    }
    // generic: mnemonic base + operands
    std::string base;
    bool comma = false;
    auto add = [&](const char *s){ base += s; };
    auto addop = [&](int i){ if (i < in.nops) { if (comma) base += ","; base += opstr(in.ops[i]); comma = true; } };
    switch (in.mnem) {
    case M_LD_r_r: add("ld "); addop(0); addop(1); break;
    case M_LD_r_n: add("ld "); addop(0); addop(1); break;
    case M_LD_rr_nn: add("ld "); addop(0); addop(1); break;
    case M_LD_SS_rr: add("ld sp,hl"); break;
    case M_LD_HL_A: base = "ld ("; base += fmt_u16(in.ops[0].imm16); base += "),"; base += opstr(in.ops[1]); break; // ld (nn),hl / ld (nn),a
    case M_LD_A_HL: base = "ld "; base += opstr(in.ops[1]); base += ",("; base += fmt_u16(in.ops[0].imm16); base += ")"; break; // ld hl,(nn) / ld a,(nn)
    case M_LD_BC_A: base = "ld (bc),a"; break;
    case M_LD_DE_A: base = "ld (de),a"; break;
    case M_LD_A_BC: base = "ld a,(bc)"; break;
    case M_LD_A_DE: base = "ld a,(de)"; break;
    case M_LD_HL_IX_nn: add("ld ix,"); base += fmt_u16(in.ops[0].imm16); break;
    case M_LD_IDX_NN: add(in.is_iy ? "ld iy," : "ld ix,"); base += fmt_u16(in.ops[0].imm16); break;
    case M_INC_rr: add("inc "); addop(0); break;
    case M_DEC_rr: add("dec "); addop(0); break;
    case M_ADD_HL_rr: add("add hl,"); addop(1); break;
    case M_ADC_HL_rr: add("adc hl,"); addop(1); break;
    case M_SBC_HL_rr: add("sbc hl,"); addop(1); break;
    case M_INC_IX: add(in.is_iy ? "inc iy" : "inc ix"); break;
    case M_DEC_IX: add(in.is_iy ? "dec iy" : "dec ix"); break;
    case M_ADD_IX_rr: add(in.is_iy ? "add iy," : "add ix,"); addop(1); break;
    case M_LD_NN_IDX: add("ld ("); base += fmt_u16(in.ops[0].imm16); add(in.is_iy ? "),iy" : "),ix"); break;
    case M_LD_IDX_NNMEM: add(in.is_iy ? "ld iy,(" : "ld ix,("); base += fmt_u16(in.ops[0].imm16); add(")"); break;
    case M_ED_LD_NN_RR: base = "ld ("; base += fmt_u16(in.ops[0].imm16); base += "),"; base += opstr(in.ops[1]); break;
    case M_ED_LD_RR_NN: base = "ld "; base += opstr(in.ops[1]); base += ",("; base += fmt_u16(in.ops[0].imm16); base += ")"; break;
    case M_INC_r: add("inc "); addop(0); break;
    case M_DEC_r: add("dec "); addop(0); break;
    case M_ADD_A_r: add("add a,"); addop(0); break;
    case M_ADC_A_r: add("adc a,"); addop(0); break;
    case M_SUB_r: add("sub "); addop(0); break;
    case M_SBC_A_r: add("sbc a,"); addop(0); break;
    case M_AND_r: add("and "); addop(0); break;
    case M_XOR_r: add("xor "); addop(0); break;
    case M_OR_r: add("or "); addop(0); break;
    case M_CP_r: add("cp "); addop(0); break;
    case M_ADD_A_n: add("add a,"); addop(0); break;
    case M_ADC_A_n: add("adc a,"); addop(0); break;
    case M_SUB_n: add("sub "); addop(0); break;
    case M_SBC_A_n: add("sbc a,"); addop(0); break;
    case M_AND_n: add("and "); addop(0); break;
    case M_XOR_n: add("xor "); addop(0); break;
    case M_OR_n: add("or "); addop(0); break;
    case M_CP_n: add("cp "); addop(0); break;
    case M_JR_e: case M_JR_Z_e: case M_JR_NZ_e: case M_JR_C_e: case M_JR_NC_e: case M_DJNZ_e: {
        const char *nm = (in.mnem==M_JR_e)?"jr":(in.mnem==M_DJNZ_e)?"djnz":
                         (in.mnem==M_JR_Z_e)?"jr z":(in.mnem==M_JR_NZ_e)?"jr nz":
                         (in.mnem==M_JR_C_e)?"jr c":"jr nc";
        base = nm; base += " "; base += fmt_u16(in.target); break; // MAME shows the absolute target
    }
    case M_JP_nn: base = "jp "; for (int i=0;i<in.nops;i++) addop(i); break;
    case M_CALL_nn: base = "call "; for (int i=0;i<in.nops;i++) addop(i); break;
    case M_PUSH_rr: add("push "); addop(0); break;
    case M_POP_rr: add("pop "); addop(0); break;
    case M_OUT_n_A: add("out ("); addop(0); base += "),a"; break;
    case M_IN_A_n: add("in a,("); addop(0); base += ")"; break;
    case M_IM0: return "im 0"; case M_IM1: return "im 1"; case M_IM2: return "im 2";
    case M_LD_A_I: return "ld a,i"; case M_LD_I_A: return "ld i,a";
    case M_LD_A_R: return "ld a,r"; case M_LD_R_A: return "ld r,a";
    case M_RRD: return "rrd"; case M_RLD: return "rld";
    case M_LDI: return "ldi"; case M_LDD: return "ldd"; case M_LDIR: return "ldir"; case M_LDDR: return "lddr";
    case M_CPI: return "cpi"; case M_CPD: return "cpd"; case M_CPIR: return "cpir"; case M_CPDR: return "cpdr";
    case M_INI: return "ini"; case M_IND: return "ind"; case M_INIR: return "inir"; case M_INDR: return "indr";
    case M_OUTI: return "outi"; case M_OUTD: return "outd"; case M_OTIR: return "otir"; case M_OTDR: return "otdr";
    default: break;
    }
    // CB group rendering
    {
        int grp = -1;
        const char *rotname = nullptr;
        switch (in.mnem) {
        case M_RLC_r: case M_RLC_HL: rotname="rlc"; break;
        case M_RRC_r: case M_RRC_HL: rotname="rrc"; break;
        case M_RL_r:  case M_RL_HL:  rotname="rl"; break;
        case M_RR_r:  case M_RR_HL:  rotname="rr"; break;
        case M_SLA_r: case M_SLA_HL: rotname="sla"; break;
        case M_SRA_r: case M_SRA_HL: rotname="sra"; break;
        case M_SLL_r: case M_SLL_HL: rotname="sli"; break;
        case M_SRL_r: case M_SRL_HL: rotname="srl"; break;
        case M_BIT_b_r: case M_BIT_b_HL: grp=1; break;
        case M_RES_b_r: case M_RES_b_HL: grp=2; break;
        case M_SET_b_r: case M_SET_b_HL: grp=3; break;
        default: break;
        }
        if (rotname) { base = rotname; comma=false; addop(0); return base; }
        if (grp > 0) {
            base = (grp==1)?"bit":(grp==2)?"res":"set";
            // operand 0 is the bit number, operand 1 is the register/mem
            char bitstr[4]; snprintf(bitstr,sizeof bitstr,"%d",in.ops[0].bit);
            base += bitstr; base += ","; base += opstr(in.ops[1]);
            return base;
        }
    }
    if (!base.empty()) return base;
    // unknown: emit .byte
    std::string s = ".byte ";
    for (int i = 0; i < in.len; i++) { char t[8]; snprintf(t,sizeof t,"%02X ",in.bytes[i]); s += t; }
    return s;
}

} // namespace

std::string render(const Insn &in) { return render_impl(in); }

} // namespace z80recomp