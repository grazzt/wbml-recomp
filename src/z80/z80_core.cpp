// Our Z80 core — implementation. See z80_core.h for design notes.
// Semantics mirror MAME 0.264 z80.cpp; the differential test (tests/diff) is
// the proof of parity, not this file's comments. Flag formulas below are
// transcribed from MAME's helpers (verified against the oracle by tests/diff).

#include "z80_core.h"
#include "z80_flags.h"

namespace z80 {

const FlagTables &FT() { return flags(); }

// ---------------------------------------------------------------------------
// reset / set_f / input lines
// ---------------------------------------------------------------------------
void Cpu::reset()
{
    AF.w = BC.w = DE.w = HL.w = IX.w = IY.w = SP.w = PC.w = 0;
    R = I = 0;
    IM = IM_0;
    IFF1 = IFF2 = 0;
    halted = 0;
    Q = 0;
    m_qtemp = 0;
    m_nmi_state = m_irq_state = m_nmi_pending = 0;
    m_after_ei = 0;
}

void Cpu::set_f(u8 f)
{
    AF.l = f;
    m_qtemp = 0;   // MAME set_f: qtemp <- 0 (Q refreshed on next fetch)
}

void Cpu::set_nmi(int state)
{
    if (m_nmi_state == 0 && state != 0) m_nmi_pending = 1;
    m_nmi_state = state;
}
void Cpu::set_irq(int state) { m_irq_state = state; }

// Fetch accounting shared with the recompiler's emitted code: n_m1 M1 fetches
// + n_arg operand reads, each exactly as opcode_read()/arg_read() (same T-states,
// quirk, PC/R/Q side effects, and bus reads) — only the returned value differs.
void Cpu::recomp_fetch(int n_m1, int n_arg)
{
    for (int i = 0; i < n_m1; i++) opcode_read();
    for (int i = 0; i < n_arg; i++) arg_read();
}

void Cpu::ei() { IFF1 = IFF2 = 1; m_after_ei = 1; }

void Cpu::halt_step()
{
    opcode_read();   // MAME: in HALT the fetched opcode is not dispatched
    PC.w--;
}

// ---------------------------------------------------------------------------
// memory access
// ---------------------------------------------------------------------------
// MAME rop(): read opcode at PC, then PC++, R++, Q=qtemp, qtemp=YF|XF.
u8 Cpu::opcode_read()
{
    u8 op = m_bus->opcode_read(PC.w);
    PC.w++;
    R++;
    Q = m_qtemp;
    m_qtemp = YF | XF;
    m_tstates += 4;  // M1 opcode fetch (m_m1_cycles)
    // System 1 adjust_cycles quirk (driver refresh_cb fires on every M1 fetch):
    // (n+2)%5; when the result is <=1 the LS161 divider stretches the fetch by 1.
    // Gated by m_sys1_quirk so the bare Z80 (differential oracle) carries no quirk.
    if (m_sys1_quirk) {
        m_adjust_cycles = (m_adjust_cycles + 2) % 5;
        if (m_adjust_cycles <= 1) m_tstates += 1;
    }
    return op;
}

u8 Cpu::arg_read()
{
    u8 v = m_bus->data_read(PC.w);
    PC.w++;
    m_tstates += 3;  // operand byte read (m_memrq_cycles)
    return v;
}
u16 Cpu::arg16()
{
    u8 lo = arg_read();
    u8 hi = arg_read();
    return (u16)(lo | (hi << 8));
}

u8 Cpu::rm(u16 a)
{
    // Board wait states (e.g. System 1 VRAM FIXST halt) are computed at the
    // access's starting T-state count, before the base memrq T are added —
    // matching MAME, where data_read() runs before T(m_memrq_cycles).
    if (m_bus->mem_wait) m_tstates += m_bus->mem_wait(a, m_tstates);
    m_tstates += 3;
    return m_bus->data_read(a);
}
void Cpu::wm(u16 a, u8 v)
{
    if (m_bus->mem_wait) m_tstates += m_bus->mem_wait(a, m_tstates);
    m_tstates += 3;
    m_bus->data_write(a, v);
}
u8 Cpu::in(u16 port) { m_tstates += 4; return m_bus->io_read(port); }
void Cpu::out(u16 port, u8 v) { m_tstates += 4; m_bus->io_write(port, v); }

void Cpu::push16(Pair &r)
{
    m_tstates += 1;  // MAME push/rst: nomreq_ir(1)
    SP.w--; wm(SP.w, r.h);
    SP.w--; wm(SP.w, r.l);
}
u16 Cpu::pop16()
{
    u8 l = rm(SP.w); SP.w++;
    u8 h = rm(SP.w); SP.w++;
    return (u16)(h << 8 | l);
}

// register file by index: 0=B 1=C 2=D 3=E 4=H 5=L 6=(HL) 7=A
static u8 reg_read(Cpu &c, int idx)
{
    switch (idx) {
        case 0: return c.BC.h; case 1: return c.BC.l;
        case 2: return c.DE.h; case 3: return c.DE.l;
        case 4: return c.HL.h; case 5: return c.HL.l;
        case 6: return c.rm(c.HL.w);
        case 7: return c.AF.h;
    }
    return 0;
}
static void reg_write(Cpu &c, int idx, u8 v)
{
    switch (idx) {
        case 0: c.BC.h = v; break; case 1: c.BC.l = v; break;
        case 2: c.DE.h = v; break; case 3: c.DE.l = v; break;
        case 4: c.HL.h = v; break; case 5: c.HL.l = v; break;
        case 6: c.wm(c.HL.w, v); break;
        case 7: c.AF.h = v; break;
    }
}

// ---------------------------------------------------------------------------
// control flow
// ---------------------------------------------------------------------------
void Cpu::jp(u16 a) { PC.w = a; }
void Cpu::jp_cond(bool c, u16 a) { if (c) PC.w = a; }
void Cpu::jr(s8 off) { m_tstates += 5; PC.w = (u16)(PC.w + off); }  // MAME jr: nomreq_addr(5)
void Cpu::jr_cond(bool c, s8 off) { if (c) { m_tstates += 5; PC.w = (u16)(PC.w + off); } }  // taken: nomreq_addr(5)
void Cpu::call(u16 a) { push16(PC); PC.w = a; }
void Cpu::call_cond(bool c, u16 a) { if (c) call(a); }
void Cpu::ret_cond(bool c) { m_tstates += 1; if (c) PC.w = pop16(); }  // MAME ret_cond: nomreq_ir(1) always
void Cpu::rst(u8 vec) { push16(PC); PC.w = vec; }

// condition codes
static bool cc_true(int cc, u8 f)
{
    switch (cc) {
        case 0: return !(f & ZF); // NZ
        case 1: return (f & ZF);  // Z
        case 2: return !(f & CF); // NC
        case 3: return (f & CF);  // C
        case 4: return !(f & PF); // PO (parity odd -> PF clear)
        case 5: return (f & PF);  // PE
        case 6: return !(f & SF); // P
        case 7: return (f & SF);  // M
    }
    return false;
}

// ---------------------------------------------------------------------------
// interrupts
// ---------------------------------------------------------------------------
void Cpu::check_interrupts()
{
    if (m_nmi_pending) take_nmi();
    else if (m_irq_state && IFF1 && !m_after_ei) take_interrupt();
}

void Cpu::take_nmi()
{
    halted = 0;
    IFF1 = 0;
    R++;
    push16(PC);
    PC.w = 0x0066;
    m_nmi_pending = 0;
}

void Cpu::take_interrupt()
{
    halted = 0;
    IFF1 = IFF2 = 0;
    R++;
    u8 vec = m_bus->irq_vector();
    // MAME take_interrupt: T(2) 'interrupt latency' + per-mode T(5)/T(11)/T(10)
    // + a BARE wm16_sp push (2*T(memrq)=6T, NO nomreq). The PUSH instruction's
    // push() helper adds nomreq_ir(1) (7T), but take_interrupt does not.
    m_tstates += 2;
    auto push_sp = [this](Pair &r) {   // MAME wm16_sp: no nomreq
        SP.w--; wm(SP.w, r.h);
        SP.w--; wm(SP.w, r.l);
    };
    if (IM == 2)
    {
        m_tstates += 5;               // MAME: CALL opcode timing T(5)
        push_sp(PC);                  // wm16_sp(m_pc): push return addr first
        u16 addr = (u16)((vec & 0xff) | (I << 8));
        u8 lo = rm(addr), hi = rm((u16)(addr + 1));   // rm16: T(3) per byte
        PC.w = (u16)(hi << 8 | lo);
    }
    else if (IM == 1)
    {
        m_tstates += 5;               // MAME: RST $38 timing T(5)
        push_sp(PC);                  // wm16_sp(m_pc); wbml's handler ends in RET
        PC.w = 0x0038;
    }
    else // IM 0
    {
        if (vec != 0x00)
        {
            if ((vec & 0xC7) == 0xC7) { m_tstates += 5; push_sp(PC); PC.w = vec & 0x38; }  // RST $xx
            else if (vec == 0xFB) { m_tstates += 4; IFF1 = IFF2 = 1; }                     // EI
            // else: MAME logs "unexpected opcode in im0" and treats as NOP
        }
    }
    m_irq_state = CLEAR_LINE;   // HOLD_LINE acknowledge: System 1 vblank IRQ is held until taken
}

// ---------------------------------------------------------------------------
// ALU primitives — exact MAME flag formulas
// ---------------------------------------------------------------------------
u8 Cpu::inc8(u8 v)
{
    u8 res = (u8)(v + 1);
    set_f((F() & CF) | FT().SZHV_inc[res]);
    return res;
}
u8 Cpu::dec8(u8 v)
{
    u8 res = (u8)(v - 1);
    set_f((F() & CF) | FT().SZHV_dec[res]);
    return res;
}

void Cpu::add_a(u8 v)
{
    u8 old = AF.h;
    u8 res = (u8)(old + v);
    set_f(FT().SZHVC_add[(old << 8) | res]);
    AF.h = res;
}
void Cpu::adc_a(u8 v)
{
    u8 old = AF.h;
    u8 c = (F() & CF) ? 1 : 0;
    u8 res = (u8)(old + v + c);
    set_f(FT().SZHVC_add[(c << 16) | (old << 8) | res]);
    AF.h = res;
}
void Cpu::sub(u8 v)
{
    u8 old = AF.h;
    u8 res = (u8)(old - v);
    set_f(FT().SZHVC_sub[(old << 8) | res]);
    AF.h = res;
}
void Cpu::sbc_a(u8 v)
{
    u8 old = AF.h;
    u8 c = (F() & CF) ? 1 : 0;
    u8 res = (u8)(old - v - c);
    set_f(FT().SZHVC_sub[(c << 16) | (old << 8) | res]);
    AF.h = res;
}
void Cpu::and_a(u8 v) { AF.h &= v; set_f(FT().SZP[AF.h] | HF); }
void Cpu::or_a(u8 v)  { AF.h |= v; set_f(FT().SZP[AF.h]); }
void Cpu::xor_a(u8 v) { AF.h ^= v; set_f(FT().SZP[AF.h]); }
void Cpu::cp(u8 v)
{
    u8 old = AF.h;
    u8 res = (u8)(old - v);
    set_f((FT().SZHVC_sub[(old << 8) | res] & ~(YF | XF)) | (v & (YF | XF)));
}

void Cpu::daa()
{
    u8 a = AF.h;
    u8 f = F();
    u8 orig = AF.h;   // MAME tests the ORIGINAL register A in BOTH conditions;
                      // the adjustments accumulate in the local `a` only.
    if (f & NF)
    {
        if ((f & HF) || ((orig & 0xf) > 9)) a = (u8)(a - 6);
        if ((f & CF) || (orig > 0x99)) a = (u8)(a - 0x60);
    }
    else
    {
        if ((f & HF) || ((orig & 0xf) > 9)) a = (u8)(a + 6);
        if ((f & CF) || (orig > 0x99)) a = (u8)(a + 0x60);
    }
    set_f((f & (CF | NF)) | ((orig > 0x99) ? 1 : 0) | ((orig ^ a) & HF) | FT().SZP[a]);
    AF.h = a;
}

void Cpu::neg()
{
    u8 value = AF.h;
    AF.h = 0;
    sub(value);
}

// CPL / SCF / CCF — exposed as methods so the static recompiler's emitted code shares
// ONE definition of each (behaviour identical to the former inline cases, which now
// call these).
void Cpu::cpl() { AF.h = (u8)(AF.h ^ 0xFF); set_f((F() & (SF|ZF|PF|CF)) | HF | NF | (AF.h & (YF|XF))); }
void Cpu::scf() { set_f((F() & (SF|ZF|PF)) | CF | (((F() & Q) | AF.h) & (YF|XF))); }
void Cpu::ccf() { set_f(((F() & (SF|ZF|PF|CF)) ^ CF) | ((F() & CF) << 4) | (((F() & Q) | AF.h) & (YF|XF))); }

// MAME add16: ADD dst,src preserves S/Z/V (16-bit add does not affect them),
// sets H/N=0/C + undocumented X/Y from the result, and WZ = dst + 1.
void Cpu::add_pair(Pair &dst, Pair &src)
{
    m_tstates += 7;  // MAME add16 / ADD IX,rr: nomreq_ir(7)
    u32 res = (u32)dst.w + (u32)src.w;
    WZ = (u16)(dst.w + 1);
    set_f((F() & (SF | ZF | VF)) |
          (((dst.w ^ res ^ src.w) >> 8) & HF) |
          ((res >> 16) & CF) |
          ((res >> 8) & (YF | XF)));
    dst.w = (u16)res;
}
void Cpu::add_hl(Pair &r) { add_pair(HL, r); }

// MAME adc_hl / sbc_hl: unlike add16 these DO set S/Z/V (carry arithmetic can
// overflow); WZ = HL + 1.
void Cpu::adc_hl(Pair &r)
{
    m_tstates += 7;  // MAME adc_hl: nomreq_ir(7)
    u32 res = (u32)HL.w + (u32)r.w + (F() & CF ? 1 : 0);
    WZ = (u16)(HL.w + 1);
    set_f((((HL.w ^ res ^ r.w) >> 8) & HF) |
           ((res >> 16) & CF) |
           ((res >> 8) & (SF | YF | XF)) |
           ((res & 0xffff) ? 0 : ZF) |
           (((r.w ^ HL.w ^ 0x8000) & (r.w ^ res) & 0x8000) >> 13));
    HL.w = (u16)res;
}
void Cpu::sbc_hl(Pair &r)
{
    m_tstates += 7;  // MAME sbc_hl: nomreq_ir(7)
    u32 res = (u32)HL.w - (u32)r.w - (F() & CF ? 1 : 0);
    WZ = (u16)(HL.w + 1);
    set_f((((HL.w ^ res ^ r.w) >> 8) & HF) | NF |
           ((res >> 16) & CF) |
           ((res >> 8) & (SF | YF | XF)) |
           ((res & 0xffff) ? 0 : ZF) |
           (((r.w ^ HL.w) & (HL.w ^ res) & 0x8000) >> 13));
    HL.w = (u16)res;
}

// MAME eax/eay: effective address = idx + (s8)displacement; WZ = m_ea.
u16 Cpu::ea(Pair &idx)
{
    m_ea = (u16)(idx.w + (s8)arg_read());
    WZ = m_ea;
    return m_ea;
}

u8 Cpu::rlc(u8 v) { u8 c = (v >> 7) & 1; u8 r = (u8)((v << 1) | c); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::rrc(u8 v) { u8 c = v & 1; u8 r = (u8)((v >> 1) | (c << 7)); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::rl(u8 v)  { u8 ci = F() & CF ? 1 : 0; u8 c = (v >> 7) & 1; u8 r = (u8)((v << 1) | ci); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::rr(u8 v)  { u8 ci = F() & CF ? 1 : 0; u8 c = v & 1; u8 r = (u8)((v >> 1) | (ci << 7)); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::sla(u8 v) { u8 c = (v >> 7) & 1; u8 r = (u8)(v << 1); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::sra(u8 v) { u8 c = v & 1; u8 r = (u8)((v >> 1) | (v & 0x80)); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::sll(u8 v) { u8 c = (v >> 7) & 1; u8 r = (u8)((v << 1) | 1); set_f(FT().SZP[r] | c); return r; }
u8 Cpu::srl(u8 v) { u8 c = v & 1; u8 r = (u8)(v >> 1); set_f(FT().SZP[r] | c); return r; }

void Cpu::rlca()
{
    AF.h = (u8)((AF.h << 1) | (AF.h >> 7));
    set_f((F() & (SF | ZF | PF)) | (AF.h & (YF | XF | CF)));
}
void Cpu::rrca()
{
    set_f((F() & (SF | ZF | PF)) | (AF.h & CF));
    AF.h = (u8)((AF.h >> 1) | (AF.h << 7));
    AF.l |= (AF.h & (YF | XF));
}
void Cpu::rla()
{
    u8 res = (u8)((AF.h << 1) | (F() & CF ? 1 : 0));
    u8 c = (AF.h & 0x80) ? CF : 0;
    set_f((F() & (SF | ZF | PF)) | c | (res & (YF | XF)));
    AF.h = res;
}
void Cpu::rra()
{
    u8 res = (u8)((AF.h >> 1) | (F() << 7));
    u8 c = (AF.h & 0x01) ? CF : 0;
    set_f((F() & (SF | ZF | PF)) | c | (res & (YF | XF)));
    AF.h = res;
}

void Cpu::bit(u8 bitno, u8 v)
{
    set_f((F() & CF) | HF | (FT().SZ_BIT[v & (1 << bitno)] & ~(YF | XF)) | (v & (YF | XF)));
}
u8 Cpu::res(u8 bitno, u8 v) { return (u8)(v & ~(1 << bitno)); }
u8 Cpu::set(u8 bitno, u8 v) { return (u8)(v | (1 << bitno)); }

void Cpu::rrd()
{
    u8 n = rm(HL.w);
    m_tstates += 4;  // MAME rrd: nomreq_addr(HL,4)
    wm(HL.w, (u8)((n >> 4) | (AF.h << 4)));
    AF.h = (u8)((AF.h & 0xf0) | (n & 0x0f));
    set_f((F() & CF) | FT().SZP[AF.h]);
}
void Cpu::rld()
{
    u8 n = rm(HL.w);
    m_tstates += 4;  // MAME rld: nomreq_addr(HL,4)
    wm(HL.w, (u8)((n << 4) | (AF.h & 0x0f)));
    AF.h = (u8)((AF.h & 0xf0) | (n >> 4));
    set_f((F() & CF) | FT().SZP[AF.h]);
}

// ---------------------------------------------------------------------------
// block transfer (MAME ldi/cpi/ini/outi + R variants)
// ---------------------------------------------------------------------------
// Block ops — exact MAME formulas (z80.cpp ldi/ldd/cpi/cpd/ini/ind/outi/outd
// and the R variants). LDIR/CPIR families loop on 16-bit BC; INIR/OTIR families
// loop on B only.
void Cpu::ldi()
{
    u8 io = rm(HL.w);
    wm(DE.w, io);
    m_tstates += 2;  // MAME ldi: nomreq_addr(DE,2)
    set_f(F() & (SF | ZF | CF));
    if ((AF.h + io) & 0x02) AF.l |= YF;
    if ((AF.h + io) & 0x08) AF.l |= XF;
    HL.w++; DE.w++; BC.w--;
    if (BC.w) AF.l |= VF;
}
void Cpu::ldd()
{
    u8 io = rm(HL.w);
    wm(DE.w, io);
    m_tstates += 2;  // MAME ldd: nomreq_addr(DE,2)
    set_f(F() & (SF | ZF | CF));
    if ((AF.h + io) & 0x02) AF.l |= YF;
    if ((AF.h + io) & 0x08) AF.l |= XF;
    HL.w--; DE.w--; BC.w--;
    if (BC.w) AF.l |= VF;
}
void Cpu::ldir()
{
    ldi();
    if (BC.w) { m_tstates += 5; PC.w -= 2; WZ = (u16)(PC.w + 1); AF.l &= ~(YF | XF); AF.l |= (PC.w >> 8) & (YF | XF); }
}
void Cpu::lddr()
{
    ldd();
    if (BC.w) { m_tstates += 5; PC.w -= 2; WZ = (u16)(PC.w + 1); AF.l &= ~(YF | XF); AF.l |= (PC.w >> 8) & (YF | XF); }
}

void Cpu::cpi()
{
    u8 val = rm(HL.w);
    m_tstates += 5;  // MAME cpi: nomreq_addr(HL,5)
    u8 res = (u8)(AF.h - val);
    WZ++;
    HL.w++;
    BC.w--;
    set_f((F() & CF) | (FT().SZ[res] & ~(YF | XF)) | ((AF.h ^ val ^ res) & HF) | NF);
    if (F() & HF) res--;
    if (res & 0x02) AF.l |= YF;
    if (res & 0x08) AF.l |= XF;
    if (BC.w) AF.l |= VF;
}
void Cpu::cpd()
{
    u8 val = rm(HL.w);
    m_tstates += 5;  // MAME cpd: nomreq_addr(HL,5)
    u8 res = (u8)(AF.h - val);
    WZ--;
    HL.w--;
    BC.w--;
    set_f((F() & CF) | (FT().SZ[res] & ~(YF | XF)) | ((AF.h ^ val ^ res) & HF) | NF);
    if (F() & HF) res--;
    if (res & 0x02) AF.l |= YF;
    if (res & 0x08) AF.l |= XF;
    if (BC.w) AF.l |= VF;
}
void Cpu::cpir()
{
    cpi();
    if (BC.w && !(F() & ZF)) { m_tstates += 5; PC.w -= 2; WZ = (u16)(PC.w + 1); AF.l &= ~(YF | XF); AF.l |= (PC.w >> 8) & (YF | XF); }
}
void Cpu::cpdr()
{
    cpd();
    if (BC.w && !(F() & ZF)) { m_tstates += 5; PC.w -= 2; WZ = (u16)(PC.w + 1); AF.l &= ~(YF | XF); AF.l |= (PC.w >> 8) & (YF | XF); }
}

// shared INI/IND/OUTI/OUTD flag tail (MAME): t = (C±1 & 0xff) + io
static void io_flags(Cpu &c, u8 io, unsigned t)
{
    if (io & SF) c.AF.l |= NF;
    if (t & 0x100) c.AF.l |= HF | CF;
    c.AF.l |= FT().SZP[(u8)(t & 0x07) ^ c.BC.h] & PF;
}

u8 Cpu::ini()
{
    m_tstates += 1;  // MAME ini: nomreq_ir(1)
    u8 io = in(BC.w);
    WZ = (u16)(BC.w + 1);
    BC.h--;
    wm(HL.w, io);
    HL.w++;
    set_f(FT().SZ[BC.h]);
    unsigned t = (unsigned)((BC.l + 1) & 0xff) + (unsigned)io;
    io_flags(*this, io, t);
    return io;
}
u8 Cpu::ind()
{
    m_tstates += 1;  // MAME ind: nomreq_ir(1)
    u8 io = in(BC.w);
    WZ = (u16)(BC.w - 1);
    BC.h--;
    wm(HL.w, io);
    HL.w--;
    set_f(FT().SZ[BC.h]);
    unsigned t = (unsigned)((BC.l - 1) & 0xff) + (unsigned)io;
    io_flags(*this, io, t);
    return io;
}
u8 Cpu::outi()
{
    m_tstates += 1;  // MAME outi: nomreq_ir(1)
    u8 io = rm(HL.w);
    BC.h--;
    WZ = (u16)(BC.w + 1);
    out(BC.w, io);
    HL.w++;
    set_f(FT().SZ[BC.h]);
    unsigned t = (unsigned)HL.l + (unsigned)io;  // MAME outi uses L (HL low), not C
    io_flags(*this, io, t);
    return io;
}
u8 Cpu::outd()
{
    m_tstates += 1;  // MAME outd: nomreq_ir(1)
    u8 io = rm(HL.w);
    BC.h--;
    WZ = (u16)(BC.w - 1);
    out(BC.w, io);
    HL.w--;
    set_f(FT().SZ[BC.h]);
    unsigned t = (unsigned)HL.l + (unsigned)io;  // MAME outd uses L (HL low), not C
    io_flags(*this, io, t);
    return io;
}
void Cpu::inir() { ini(); if (BC.h) PC.w -= 2; }
void Cpu::indr() { ind(); if (BC.h) PC.w -= 2; }
void Cpu::otir() { outi(); if (BC.h) PC.w -= 2; }
void Cpu::otdr() { outd(); if (BC.h) PC.w -= 2; }

// ---------------------------------------------------------------------------
// main opcode dispatch
// ---------------------------------------------------------------------------
void Cpu::exec_main(u8 op)
{
    // --- LD r,r' matrix (0x40-0x7F), 0x76 = HALT ---
    if (op >= 0x40 && op <= 0x7F)
    {
        if (op == 0x76) { halted = 1; return; }
        u8 v = reg_read(*this, op & 7);
        reg_write(*this, (op >> 3) & 7, v);   // dst register is (op>>3)&7, not op>>3
        return;
    }
    // --- ALU r matrix (0x80-0xBF) ---
    if (op >= 0x80 && op <= 0xBF)
    {
        u8 v = reg_read(*this, op & 7);
        switch ((op >> 3) & 7) {
            case 0: add_a(v); break;   case 1: adc_a(v); break;
            case 2: sub(v);   break;   case 3: sbc_a(v); break;
            case 4: and_a(v); break;   case 5: xor_a(v); break;
            case 6: or_a(v);  break;   case 7: cp(v);    break;
        }
        return;
    }

    switch (op)
    {
    case 0x00: break; // NOP
    case 0x01: BC.w = arg16(); break;
    case 0x02: wm(BC.w, AF.h); break;
    case 0x03: m_tstates += 2; BC.w++; break;
    // inc/dec/ld-imm: register index is (op>>3)&7, NOT op&7
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C: {
        int idx = (op >> 3) & 7; u8 v = reg_read(*this, idx);
        if (idx == 6) m_tstates += 1;  // MAME rm_reg(HL): nomreq_addr(1) on the (HL) RMW read
        reg_write(*this, idx, inc8(v)); break;
    }
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
        int idx = (op >> 3) & 7; u8 v = reg_read(*this, idx);
        if (idx == 6) m_tstates += 1;  // MAME rm_reg(HL): nomreq_addr(1) on the (HL) RMW read
        reg_write(*this, idx, dec8(v)); break;
    }
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E:
        reg_write(*this, (op >> 3) & 7, arg_read()); break;
    case 0x07: rlca(); break;
    case 0x08: { Pair t = AF; AF = AF2; AF2 = t; } break; // EX AF,AF'
    case 0x09: add_hl(BC); break;
    case 0x0A: AF.h = rm(BC.w); break;
    case 0x0B: m_tstates += 2; BC.w--; break;
    case 0x0F: rrca(); break;
    case 0x10: {  // DJNZ b,o — MAME: nomreq_ir(1); B--; jr_cond(B,0x10) => 8T not-taken / 13T taken
        m_tstates += 1;                                   // nomreq_ir(1)
        s8 off = (s8)arg_read();                          // displacement (3T), read either way
        if (--BC.h) { m_tstates += 5; PC.w = (u16)(PC.w + off); }  // taken: jr() nomreq_addr(PCD-1,5)
    } break;
    case 0x11: DE.w = arg16(); break;
    case 0x12: wm(DE.w, AF.h); break;
    case 0x13: m_tstates += 2; DE.w++; break;
    case 0x17: rla(); break;
    case 0x18: jr((s8)arg_read()); break;
    case 0x19: add_hl(DE); break;
    case 0x1A: AF.h = rm(DE.w); break;
    case 0x1B: m_tstates += 2; DE.w--; break;
    case 0x1F: rra(); break;
    case 0x20: jr_cond(cc_true(0, F()), (s8)arg_read()); break;
    case 0x21: HL.w = arg16(); break;
    case 0x22: { u16 a = arg16(); wm(a, HL.l); wm((u16)(a+1), HL.h); } break;
    case 0x23: m_tstates += 2; HL.w++; break;
    case 0x27: daa(); break;
    case 0x28: jr_cond(cc_true(1, F()), (s8)arg_read()); break;
    case 0x29: add_hl(HL); break;
    case 0x2A: { u16 a = arg16(); HL.l = rm(a); HL.h = rm((u16)(a+1)); } break;
    case 0x2B: m_tstates += 2; HL.w--; break;
    case 0x2F: cpl(); break;
    case 0x30: jr_cond(cc_true(2, F()), (s8)arg_read()); break;
    case 0x31: SP.w = arg16(); break;
    case 0x32: { u16 a = arg16(); wm(a, AF.h); } break;
    case 0x33: m_tstates += 2; SP.w++; break;
    case 0x37: scf(); break;
    case 0x38: jr_cond(cc_true(3, F()), (s8)arg_read()); break;
    case 0x39: add_hl(SP); break;
    case 0x3A: { u16 a = arg16(); AF.h = rm(a); } break;
    case 0x3B: m_tstates += 2; SP.w--; break;
    case 0x3F: ccf(); break;
    // ALU imm (0xC6..0xFE step 8)
    case 0xC6: add_a(arg_read()); break;
    case 0xCE: adc_a(arg_read()); break;
    case 0xD6: sub(arg_read()); break;
    case 0xDE: sbc_a(arg_read()); break;
    case 0xE6: and_a(arg_read()); break;
    case 0xEE: xor_a(arg_read()); break;
    case 0xF6: or_a(arg_read()); break;
    case 0xFE: cp(arg_read()); break;
    // control flow
    case 0xC0: ret_cond(cc_true(0, F())); break;
    case 0xC1: BC = Pair(pop16()); break;
    case 0xC2: jp_cond(cc_true(0, F()), arg16()); break;
    case 0xC3: jp(arg16()); break;
    case 0xC4: call_cond(cc_true(0, F()), arg16()); break;
    case 0xC5: push16(BC); break;
    case 0xC7: rst(0x00); break;
    case 0xC8: ret_cond(cc_true(1, F())); break;
    case 0xC9: PC.w = pop16(); break;
    case 0xCA: jp_cond(cc_true(1, F()), arg16()); break;
    case 0xCB: exec_cb(opcode_read()); break;
    case 0xCC: call_cond(cc_true(1, F()), arg16()); break;
    case 0xCD: call(arg16()); break;
    case 0xD0: ret_cond(cc_true(2, F())); break;
    case 0xD1: DE = Pair(pop16()); break;
    case 0xD2: jp_cond(cc_true(2, F()), arg16()); break;
    case 0xD3: { u8 n = arg_read(); out((u16)(n | (AF.h << 8)), AF.h); } break;
    case 0xD4: call_cond(cc_true(2, F()), arg16()); break;
    case 0xD5: push16(DE); break;
    case 0xD7: rst(0x10); break;
    case 0xD8: ret_cond(cc_true(3, F())); break;
    case 0xD9: { Pair t; t=BC; BC=BC2; BC2=t; t=DE; DE=DE2; DE2=t; t=HL; HL=HL2; HL2=t; } break; // EXX
    case 0xDA: jp_cond(cc_true(3, F()), arg16()); break;
    case 0xDB: { u8 n = arg_read(); AF.h = in((u16)(n | (AF.h << 8))); } break;
    case 0xDC: call_cond(cc_true(3, F()), arg16()); break;
    case 0xDD: exec_prefix(opcode_read(), IX); break;
    case 0xE0: ret_cond(cc_true(4, F())); break;
    case 0xE1: HL = Pair(pop16()); break;
    case 0xE2: jp_cond(cc_true(4, F()), arg16()); break;
    case 0xE3: { m_tstates += 2; u16 t = pop16(); push16(HL); HL.w = t; } break; // EX (SP),HL: MAME ex_sp nomreq_addr(1)+(2)
    case 0xE4: call_cond(cc_true(4, F()), arg16()); break;
    case 0xE5: push16(HL); break;
    case 0xE7: rst(0x20); break;
    case 0xE8: ret_cond(cc_true(5, F())); break;
    case 0xE9: jp(HL.w); break;
    case 0xEA: jp_cond(cc_true(5, F()), arg16()); break;
    case 0xEB: { Pair t = DE; DE = HL; HL = t; } break; // EX DE,HL
    case 0xEC: call_cond(cc_true(5, F()), arg16()); break;
    case 0xED: exec_ed(opcode_read()); break;
    case 0xF0: ret_cond(cc_true(6, F())); break;
    case 0xF1: AF = Pair(pop16()); break;
    case 0xF2: jp_cond(cc_true(6, F()), arg16()); break;
    case 0xF3: IFF1 = IFF2 = 0; break; // DI
    case 0xF4: call_cond(cc_true(6, F()), arg16()); break;
    case 0xF5: push16(AF); break;
    case 0xF7: rst(0x30); break;
    case 0xF8: ret_cond(cc_true(7, F())); break;
    case 0xF9: SP = HL; break;
    case 0xFA: jp_cond(cc_true(7, F()), arg16()); break;
    case 0xFB: ei(); break; // EI
    case 0xFC: call_cond(cc_true(7, F()), arg16()); break;
    case 0xFD: exec_prefix(opcode_read(), IY); break;
    default:
        if ((op & 0xC7) == 0xC7) rst(op & 0x38);  // RST vectors
        break;
    }
}

// ---------------------------------------------------------------------------
// CB dispatch (rot/shift, bit, res, set)
// ---------------------------------------------------------------------------
void Cpu::exec_cb(u8 op)
{
    int reg = op & 7;
    if (reg == 6) m_tstates += 1;  // MAME rm_reg(HL): nomreq_addr(1) on the (HL) RMW read
    if (op < 0x40)
    {
        u8 v = reg_read(*this, reg);
        u8 r;
        switch (op >> 3) {
            case 0: r = rlc(v); break; case 1: r = rrc(v); break;
            case 2: r = rl(v);  break; case 3: r = rr(v);  break;
            case 4: r = sla(v); break; case 5: r = sra(v); break;
            case 6: r = sll(v); break; case 7: r = srl(v); break;
            default: r = v; break;
        }
        reg_write(*this, reg, r);
        return;
    }
    int bitno = (op >> 3) & 7;
    u8 group = op >> 6;  // 1=bit, 2=res, 3=set
    if (group == 1)
    {
        u8 v = reg_read(*this, reg);
        if (reg == 6)
        {
            // BIT n,(HL): MAME bit_hl — X/Y come from the WZ high byte (possibly stale)
            set_f((F() & CF) | HF | (FT().SZ_BIT[v & (1 << bitno)] & ~(YF | XF)) | ((WZ >> 8) & (YF | XF)));
        }
        else
        {
            bit((u8)bitno, v);
        }
    }
    else if (group == 2)
    {
        u8 v = reg_read(*this, reg);
        reg_write(*this, reg, res((u8)bitno, v));
    }
    else
    {
        u8 v = reg_read(*this, reg);
        reg_write(*this, reg, set((u8)bitno, v));
    }
}

// ---------------------------------------------------------------------------
// ED dispatch (common operations; block ops + others refined by diff)
// ---------------------------------------------------------------------------
void Cpu::exec_ed(u8 op)
{
    // IN r,(C) / OUT (C),r share the 0x40-0x7F block with ADC/SBC/NEG/IM/etc.
    if ((op & 1) == 0 && op >= 0x40 && op <= 0x7F && (op & 0x07) == 0)
    {
        // IN r,(C): r = (op>>3)&7 ; r==6 (0x70) stores nowhere (MAME ED 70)
        int r = (op >> 3) & 7;
        u8 v = in(BC.w);
        if (r != 6) reg_write(*this, r, v);
        set_f((F() & CF) | FT().SZP[v]);
        return;
    }
    if ((op & 1) == 1 && op >= 0x41 && op <= 0x79 && (op & 0x07) == 1)
    {
        // OUT (C),r
        int r = (op >> 3) & 7;
        out(BC.w, reg_read(*this, r));
        return;
    }

    switch (op)
    {
    // ADC / SBC HL,rr  (MAME: 0x42=SBC BC, 0x4A=ADC BC, ...)
    case 0x42: sbc_hl(BC); break;
    case 0x4A: adc_hl(BC); break;
    case 0x52: sbc_hl(DE); break;
    case 0x5A: adc_hl(DE); break;
    case 0x62: sbc_hl(HL); break;
    case 0x6A: adc_hl(HL); break;
    case 0x72: sbc_hl(SP); break;
    case 0x7A: adc_hl(SP); break;
    // LD (nn),rr / LD rr,(nn)
    case 0x43: { u16 a = arg16(); wm(a, BC.l); wm((u16)(a+1), BC.h); } break;
    case 0x4B: { u16 a = arg16(); BC.l = rm(a); BC.h = rm((u16)(a+1)); } break;
    case 0x53: { u16 a = arg16(); wm(a, DE.l); wm((u16)(a+1), DE.h); } break;
    case 0x5B: { u16 a = arg16(); DE.l = rm(a); DE.h = rm((u16)(a+1)); } break;
    case 0x63: { u16 a = arg16(); wm(a, HL.l); wm((u16)(a+1), HL.h); } break;
    case 0x6B: { u16 a = arg16(); HL.l = rm(a); HL.h = rm((u16)(a+1)); } break;
    case 0x73: { u16 a = arg16(); wm(a, SP.l); wm((u16)(a+1), SP.h); } break;
    case 0x7B: { u16 a = arg16(); SP.l = rm(a); SP.h = rm((u16)(a+1)); } break;
    // NEG + undocumented NEG mirrors (MAME: 0x44,0x4C,0x54,0x5C,0x64,0x6C,0x74,0x7C)
    case 0x44: case 0x4C: case 0x54: case 0x5C:
    case 0x64: case 0x6C: case 0x74: case 0x7C:
        neg(); break;
    // RETN / RETI (+ undocumented mirrors): pop PC, IFF1 = IFF2 (MAME retn/reti)
    case 0x45: case 0x4D: case 0x55: case 0x5D:
    case 0x65: case 0x6D: case 0x75: case 0x7D:
        PC.w = pop16(); IFF1 = IFF2; break;
    // IM (MAME mirrors: 0x46/0x4E/0x66/0x6E -> IM0, 0x56/0x76 -> IM1, 0x5E/0x7E -> IM2)
    case 0x46: case 0x4E: case 0x66: case 0x6E: IM = IM_0; break;
    case 0x56: case 0x76: IM = IM_1; break;
    case 0x5E: case 0x7E: IM = IM_2; break;
    // LD I,A / LD R,A / LD A,I / LD A,R
    case 0x47: m_tstates += 1; I = AF.h; break;  // MAME ld_i_a: nomreq_ir(1)
    case 0x4F: R = AF.h; break;
    case 0x57: m_tstates += 1; AF.h = I; set_f((F() & CF) | FT().SZ[AF.h] | (IFF2 << 2)); break;  // MAME ld_a_i: nomreq_ir(1)
    case 0x5F: AF.h = R; set_f((F() & CF) | FT().SZ[AF.h] | (IFF2 << 2)); break;
    case 0x67: rrd(); break;
    case 0x6F: rld(); break;
    // block transfer / search / I-O
    case 0xA0: ldi(); break;
    case 0xA8: ldd(); break;
    case 0xB0: ldir(); break;
    case 0xB8: lddr(); break;
    case 0xA1: cpi(); break;
    case 0xA9: cpd(); break;
    case 0xB1: cpir(); break;
    case 0xB9: cpdr(); break;
    case 0xA2: ini(); break;
    case 0xAA: ind(); break;
    case 0xB2: inir(); break;
    case 0xBA: indr(); break;
    case 0xA3: outi(); break;
    case 0xAB: outd(); break;
    case 0xB3: otir(); break;
    case 0xBB: otdr(); break;
    default:
        break; // undefined ED -> NOP (MAME behaviour)
    }
}

// ---------------------------------------------------------------------------
// DD/FD prefix (IX/IY). Mirrors MAME's dd/fd handlers: index-eligible opcodes
// use IX/IY (with the HX/LX vs H/L quirks); non-index-eligible opcodes are
// re-decoded as the unprefixed opcode (MAME: illegal_1(); op_XX();).
// ---------------------------------------------------------------------------
void Cpu::exec_prefix(u8 op, Pair &idx)
{
    if (op == 0xCB)
    {
        // DD CB d <op>: displacement (arg), then the CB op byte (arg, a data read
        // — not a full M1), operating on (IX+d). MAME: eax(); u8 a = arg(); EXEC(xycb,a).
        ea(idx);              // reads displacement, WZ = m_ea
        u8 cb = arg_read();   // CB op byte
        m_tstates += 2;       // MAME OP(dd,cb): nomreq_addr(PCD-1,2)
        exec_xycb(cb);
        return;
    }

    // index-eligible 16-bit / control / byte-access opcodes
    switch (op)
    {
    case 0x09: add_pair(idx, BC); return;
    case 0x19: add_pair(idx, DE); return;
    case 0x29: add_pair(idx, idx); return;
    case 0x39: add_pair(idx, SP); return;
    case 0x21: idx.w = arg16(); return;
    case 0x22: { u16 a = arg16(); wm(a, idx.l); wm((u16)(a+1), idx.h); WZ = (u16)(a+1); } return;
    case 0x2A: { u16 a = arg16(); idx.l = rm(a); idx.h = rm((u16)(a+1)); WZ = (u16)(a+1); } return;
    case 0x23: m_tstates += 2; idx.w++; return;
    case 0x2B: m_tstates += 2; idx.w--; return;
    case 0x33: m_tstates += 2; SP.w++; return;
    case 0x3B: m_tstates += 2; SP.w--; return;
    case 0x24: idx.h = inc8(idx.h); return;   // INC IXH
    case 0x25: idx.h = dec8(idx.h); return;   // DEC IXH
    case 0x26: idx.h = arg_read(); return;    // LD IXH,n
    case 0x2C: idx.l = inc8(idx.l); return;   // INC IXL
    case 0x2D: idx.l = dec8(idx.l); return;   // DEC IXL
    case 0x2E: idx.l = arg_read(); return;    // LD IXL,n
    case 0x34: { u16 e = ea(idx); wm(e, inc8(rm(e))); } return;
    case 0x35: { u16 e = ea(idx); wm(e, dec8(rm(e))); } return;
    case 0x36: { u16 e = ea(idx); wm(e, arg_read()); } return;
    case 0xE1: idx.w = pop16(); return;
    case 0xE3: { m_tstates += 2; u16 t = pop16(); push16(idx); idx.w = t; WZ = idx.w; } return;  // EX (SP),IX: MAME ex_sp nomreq
    case 0xE5: push16(idx); return;
    case 0xE9: jp(idx.w); return;
    case 0xF9: SP = idx; return;
    default: break;
    }

    // LD matrix (0x40-0x7F) with HX/LX/(IX+d) and the H/L-vs-HX/LX quirks
    if (op >= 0x40 && op <= 0x7F)
    {
        if (op == 0x76) { exec_main(op); return; }   // DD 76 -> HALT (MAME re-decode)
        int dst_grp = (op >> 3) & 7, src = op & 7;
        bool eligible;
        if (src == 6) eligible = true;                    // source (IX+d)
        else if (src == 4 || src == 5) eligible = true;   // source HX/LX
        else eligible = (dst_grp == 4 || dst_grp == 5 || dst_grp == 6); // dest HX/LX/(IX+d)
        if (!eligible) { exec_main(op); return; }

        bool need_ea = (src == 6 || dst_grp == 6);
        u16 e = need_ea ? ea(idx) : 0;
        if (need_ea) m_tstates += 5;  // MAME indexed (IX+d) memory: nomreq_addr(PCD-1,5)

        u8 val;
        if (src == 6) val = rm(e);
        else if (src == 4) val = (dst_grp == 6) ? HL.h : idx.h;
        else if (src == 5) val = (dst_grp == 6) ? HL.l : idx.l;
        else val = reg_read(*this, src);

        switch (dst_grp)
        {
        case 0: BC.h = val; break;
        case 1: BC.l = val; break;
        case 2: DE.h = val; break;
        case 3: DE.l = val; break;
        case 4: if (src == 6) HL.h = val; else idx.h = val; break;  // 0x66 -> real H
        case 5: if (src == 6) HL.l = val; else idx.l = val; break;  // 0x6E -> real L
        case 6: wm(e, val); break;
        case 7: AF.h = val; break;
        }
        return;
    }

    // ALU matrix (0x80-0xBF): src 4/5/6 -> HX/LX/(IX+d); else re-decode
    if (op >= 0x80 && op <= 0xBF)
    {
        int alu = (op >> 3) & 7, src = op & 7;
        if (src == 4 || src == 5 || src == 6)
        {
            u8 v;
            if (src == 6) { u16 e = ea(idx); m_tstates += 5; v = rm(e); }  // MAME nomreq_addr(PCD-1,5)
            else if (src == 4) v = idx.h;
            else v = idx.l;
            switch (alu)
            {
            case 0: add_a(v); break; case 1: adc_a(v); break;
            case 2: sub(v);   break; case 3: sbc_a(v); break;
            case 4: and_a(v); break; case 5: xor_a(v); break;
            case 6: or_a(v);  break; case 7: cp(v);    break;
            }
        }
        else
        {
            exec_main(op);   // ADD A,B/C/D/E/A etc. (non-index)
        }
        return;
    }

    // everything else: re-decode the unprefixed opcode (MAME illegal_1(); op_XX();)
    exec_main(op);
}

// ---------------------------------------------------------------------------
// DD CB / FD CB: rot/bit/set/res on (IX+d)/(IY+d) at m_ea. MAME xycb quirks:
//  - BIT n,(IX+d) uses bit_xy (X/Y from m_ea >> 8).
//  - rot/shift with reg != 6 ALSO leaves the result in that register.
// ---------------------------------------------------------------------------
void Cpu::exec_xycb(u8 op)
{
    int reg = op & 7;
    m_tstates += 1;  // MAME xycb reads (IX+d) via rm_reg: nomreq_addr(1)
    if (op < 0x40)
    {
        u8 v = rm(m_ea);
        u8 r;
        switch (op >> 3) {
            case 0: r = rlc(v); break; case 1: r = rrc(v); break;
            case 2: r = rl(v);  break; case 3: r = rr(v);  break;
            case 4: r = sla(v); break; case 5: r = sra(v); break;
            case 6: r = sll(v); break; case 7: r = srl(v); break;
            default: r = v; break;
        }
        wm(m_ea, r);
        if (reg != 6) reg_write(*this, reg, r);   // MAME xycb register side-effect
        return;
    }
    int bitno = (op >> 3) & 7;
    u8 group = op >> 6;
    u8 v = rm(m_ea);
    if (group == 1)
    {
        // BIT n,(IX+d): MAME bit_xy — X/Y from m_ea >> 8
        set_f((F() & CF) | HF | (FT().SZ_BIT[v & (1 << bitno)] & ~(YF | XF)) | ((m_ea >> 8) & (YF | XF)));
    }
    else if (group == 2) wm(m_ea, res((u8)bitno, v));
    else wm(m_ea, set((u8)bitno, v));
}

} // namespace z80
