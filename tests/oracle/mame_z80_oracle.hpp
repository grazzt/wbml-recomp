// MAME 0.264 Z80 core — standalone oracle extraction (DEV-ONLY test oracle).
//
// This header + mame_z80_oracle.cpp are a faithful, compilable extraction of
// MAME's src/devices/cpu/z80/z80.cpp + z80.h at the pinned commit (5b670ad5,
// tag mame0264). The opcode handlers, ALU helpers, flag logic, interrupt
// handling and register file are MAME's actual code; only the device-framework
// plumbing (address spaces, devcb callbacks, T-state scheduler, savestates,
// daisy chain, logging) is replaced with trivial stubs / a flat bus.
//
// Purpose: the behavioural oracle for differential-testing our own Z80 core
// (src/z80) instruction-for-instruction, per PROMPT-recompd §6 "Unit" tier.
//
// IMPORTANT: this header is deliberately MACRO-FREE. MAME's register/flag/EXEC/OP
// macros are defined inside mame_z80_oracle.cpp only, so they never leak into
// the differential-test translation unit (which also includes our own core).
//
// license: BSD-3-Clause (MAME contributors) — see THIRD_PARTY.md
//
// Regenerate the .cpp with tools/extract_mame_z80.py <mame-src>.
#pragma once

#include <cstdint>
#include <cstring>
#include <functional>

// ---------------------------------------------------------------------------
// Types (MAME emucore.h, LSB_FIRST)
// ---------------------------------------------------------------------------
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using offs_t = uint32_t;

union PAIR
{
    struct { u8 l, h, h2, h3; } b;
    struct { u16 l, h; } w;
    struct { s8 l, h, h2, h3; } sb;
    struct { s16 l, h; } sw;
    u32 d;
    s32 sd;
};

// MAME input-line constants used by the core
enum { INPUT_LINE_NMI = 1, INPUT_LINE_IRQ0 = 2 };
enum { CLEAR_LINE = 0, ASSERT_LINE = 1 };

// Callable no-op stand-in for MAME's devcb callbacks (varying arities).
struct NoopCB {
    template <typename... A> void operator()(A...) const {}
};

// ---------------------------------------------------------------------------
// Bus: flat memory for data/opcode/io, installed by the test harness.
// ---------------------------------------------------------------------------
struct Z80Bus {
    std::function<u8(u16)>         data_read  = [](u16) { return 0xFF; };
    std::function<void(u16, u8)>   data_write = [](u16, u8) {};
    std::function<u8(u16)>         opcode_read = [](u16) { return 0xFF; };
    std::function<u8(u16)>         io_read    = [](u16) { return 0xFF; };
    std::function<void(u16, u8)>   io_write   = [](u16, u8) {};
    std::function<u8()>            irq_vector = []() { return 0xFF; };
};

// ---------------------------------------------------------------------------
// Flag tables — MAME's exact bare names (the verbatim bodies reference them
// unqualified). Defined in the .cpp. Distinct from src/z80/z80_flags.h, which
// namespaces its copy under z80:: for our own core.
// ---------------------------------------------------------------------------
extern u8 SZ[256];
extern u8 SZ_BIT[256];
extern u8 SZP[256];
extern u8 SZHV_inc[256];
extern u8 SZHV_dec[256];
extern u8 SZHVC_add[2 * 256 * 256];
extern u8 SZHVC_sub[2 * 256 * 256];
void z80_init_tables();

// daisy-chain stub type referenced by the verbatim take_interrupt()
struct device_z80daisy_interface { int z80daisy_irq_ack() { return 0xff; } };

// ---------------------------------------------------------------------------
// The extracted core. Class name kept as z80_device so MAME's verbatim handler
// bodies (which say z80_device::) compile unchanged; device base classes
// stripped. Register state is PUBLIC so the harness reads/writes it directly
// (no accessor methods that would collide with MAME's register macros).
// ---------------------------------------------------------------------------
class z80_device {
public:
    z80_device();

    void set_bus(Z80Bus *b) { m_bus = b; }
    void init();          // init flag tables + reset
    void reset();         // power-on state
    bool step();          // run exactly one instruction

    void set_nmi(int state);
    void set_irq(int state);
    void set_wait(int state);

    int icount() const { return m_icount; }

    // --- register file (PUBLIC; read/write directly: dev.m_pc.w.l, dev.A()...) ---
    PAIR m_prvpc, m_pc, m_sp, m_af, m_bc, m_de, m_hl, m_ix, m_iy, m_wz;
    PAIR m_af2, m_bc2, m_de2, m_hl2;
    u8   m_qtemp, m_q, m_r, m_r2, m_iff1, m_iff2, m_halt, m_im, m_i;
    u8   m_nmi_state, m_nmi_pending, m_irq_state;
    int  m_wait_state, m_busrq_state;
    u8   m_after_ei, m_after_ldair;
    u32  m_ea;
    int  m_icount;
    u8   m_rtemp;
    u8   m_m1_cycles, m_memrq_cycles, m_iorq_cycles;

    Z80Bus *m_bus;

protected:
    // --- stubbed framework pieces (no MAME register/flag macros here) ---
    void execute_cycles(u8 icount);
    NoopCB m_irqack_cb, m_refresh_cb, m_nomreq_cb, m_halt_cb;

    device_z80daisy_interface *daisy_get_irq_device() { return nullptr; }
    int standard_irq_callback(int irqline, offs_t pc);
    int daisy_chain_present() { return 0; }
    int daisy_update_irq_state() { return m_irq_state; }
    void daisy_call_reti_device() {}

    void debugger_instruction_hook(offs_t) {}
    const char *tag() const { return "z80oracle"; }
    u32 translate_memory_address(u16 address) { return address; }
    void logerror(const char *, ...) {}

    // --- memory access (bus-backed; defined in the .cpp) ---
    u8 data_read(u16 addr);
    void data_write(u16 addr, u8 value);
    u8 opcode_read();
    u8 arg_read();

    // --- core methods (declarations; bodies extracted verbatim from MAME) ---
    void halt();
    void leave_halt();
    u8 in(u16 port);
    void out(u16 port, u8 value);
    u8 rm(u16 addr);
    u8 rm_reg(u16 addr);
    void rm16(u16 addr, PAIR &r);
    void wm(u16 addr, u8 value);
    void wm16(u16 addr, PAIR &r);
    void wm16_sp(PAIR &r);
    u8 rop();
    u8 arg();
    u16 arg16();
    void eax();
    void eay();
    void pop(PAIR &r);
    void push(PAIR &r);
    void jp(void);
    void jp_cond(bool cond);
    void jr();
    void jr_cond(bool cond, u8 opcode);
    void call();
    void call_cond(bool cond, u8 opcode);
    void ret_cond(bool cond, u8 opcode);
    void retn();
    void reti();
    void ld_r_a();
    void ld_a_r();
    void ld_i_a();
    void ld_a_i();
    void rst(u16 addr);
    u8 inc(u8 value);
    u8 dec(u8 value);
    void rlca();
    void rrca();
    void rla();
    void rra();
    void rrd();
    void rld();
    void add_a(u8 value);
    void adc_a(u8 value);
    void sub(u8 value);
    void sbc_a(u8 value);
    void neg();
    void daa();
    void and_a(u8 value);
    void or_a(u8 value);
    void xor_a(u8 value);
    void cp(u8 value);
    void exx();
    void ex_sp(PAIR &r);
    void add16(PAIR &dr, PAIR &sr);
    void adc_hl(PAIR &r);
    void sbc_hl(PAIR &r);
    u8 rlc(u8 value);
    u8 rrc(u8 value);
    u8 rl(u8 value);
    u8 rr(u8 value);
    u8 sla(u8 value);
    u8 sra(u8 value);
    u8 sll(u8 value);
    u8 srl(u8 value);
    void bit(int bit, u8 value);
    void bit_hl(int bit, u8 value);
    void bit_xy(int bit, u8 value);
    u8 res(int bit, u8 value);
    u8 set(int bit, u8 value);
    void ldi();
    void cpi();
    u8 ini();
    u8 outi();
    void ldd();
    void cpd();
    u8 ind();
    u8 outd();
    void ldir();
    void cpir();
    void inir();
    void otir();
    void lddr();
    void cpdr();
    void indr();
    void otdr();
    void ei();
    void set_f(u8 f);
    void block_io_interrupted_flags(u8 data);

    void check_interrupts();
    void take_interrupt();
    void take_nmi();
    void nomreq_ir(s8 cycles);
    void nomreq_addr(u16 addr, s8 cycles);

    void exec_main(u8 opcode);
    void exec_cb(u8 opcode);
    void exec_dd(u8 opcode);
    void exec_ed(u8 opcode);
    void exec_fd(u8 opcode);
    void exec_xycb(u8 opcode);
    void illegal_1();
    void illegal_2();

#undef PROTOTYPES
#define PROTOTYPES(prefix) \
    void prefix##_00(); void prefix##_01(); void prefix##_02(); void prefix##_03(); \
    void prefix##_04(); void prefix##_05(); void prefix##_06(); void prefix##_07(); \
    void prefix##_08(); void prefix##_09(); void prefix##_0a(); void prefix##_0b(); \
    void prefix##_0c(); void prefix##_0d(); void prefix##_0e(); void prefix##_0f(); \
    void prefix##_10(); void prefix##_11(); void prefix##_12(); void prefix##_13(); \
    void prefix##_14(); void prefix##_15(); void prefix##_16(); void prefix##_17(); \
    void prefix##_18(); void prefix##_19(); void prefix##_1a(); void prefix##_1b(); \
    void prefix##_1c(); void prefix##_1d(); void prefix##_1e(); void prefix##_1f(); \
    void prefix##_20(); void prefix##_21(); void prefix##_22(); void prefix##_23(); \
    void prefix##_24(); void prefix##_25(); void prefix##_26(); void prefix##_27(); \
    void prefix##_28(); void prefix##_29(); void prefix##_2a(); void prefix##_2b(); \
    void prefix##_2c(); void prefix##_2d(); void prefix##_2e(); void prefix##_2f(); \
    void prefix##_30(); void prefix##_31(); void prefix##_32(); void prefix##_33(); \
    void prefix##_34(); void prefix##_35(); void prefix##_36(); void prefix##_37(); \
    void prefix##_38(); void prefix##_39(); void prefix##_3a(); void prefix##_3b(); \
    void prefix##_3c(); void prefix##_3d(); void prefix##_3e(); void prefix##_3f(); \
    void prefix##_40(); void prefix##_41(); void prefix##_42(); void prefix##_43(); \
    void prefix##_44(); void prefix##_45(); void prefix##_46(); void prefix##_47(); \
    void prefix##_48(); void prefix##_49(); void prefix##_4a(); void prefix##_4b(); \
    void prefix##_4c(); void prefix##_4d(); void prefix##_4e(); void prefix##_4f(); \
    void prefix##_50(); void prefix##_51(); void prefix##_52(); void prefix##_53(); \
    void prefix##_54(); void prefix##_55(); void prefix##_56(); void prefix##_57(); \
    void prefix##_58(); void prefix##_59(); void prefix##_5a(); void prefix##_5b(); \
    void prefix##_5c(); void prefix##_5d(); void prefix##_5e(); void prefix##_5f(); \
    void prefix##_60(); void prefix##_61(); void prefix##_62(); void prefix##_63(); \
    void prefix##_64(); void prefix##_65(); void prefix##_66(); void prefix##_67(); \
    void prefix##_68(); void prefix##_69(); void prefix##_6a(); void prefix##_6b(); \
    void prefix##_6c(); void prefix##_6d(); void prefix##_6e(); void prefix##_6f(); \
    void prefix##_70(); void prefix##_71(); void prefix##_72(); void prefix##_73(); \
    void prefix##_74(); void prefix##_75(); void prefix##_76(); void prefix##_77(); \
    void prefix##_78(); void prefix##_79(); void prefix##_7a(); void prefix##_7b(); \
    void prefix##_7c(); void prefix##_7d(); void prefix##_7e(); void prefix##_7f(); \
    void prefix##_80(); void prefix##_81(); void prefix##_82(); void prefix##_83(); \
    void prefix##_84(); void prefix##_85(); void prefix##_86(); void prefix##_87(); \
    void prefix##_88(); void prefix##_89(); void prefix##_8a(); void prefix##_8b(); \
    void prefix##_8c(); void prefix##_8d(); void prefix##_8e(); void prefix##_8f(); \
    void prefix##_90(); void prefix##_91(); void prefix##_92(); void prefix##_93(); \
    void prefix##_94(); void prefix##_95(); void prefix##_96(); void prefix##_97(); \
    void prefix##_98(); void prefix##_99(); void prefix##_9a(); void prefix##_9b(); \
    void prefix##_9c(); void prefix##_9d(); void prefix##_9e(); void prefix##_9f(); \
    void prefix##_a0(); void prefix##_a1(); void prefix##_a2(); void prefix##_a3(); \
    void prefix##_a4(); void prefix##_a5(); void prefix##_a6(); void prefix##_a7(); \
    void prefix##_a8(); void prefix##_a9(); void prefix##_aa(); void prefix##_ab(); \
    void prefix##_ac(); void prefix##_ad(); void prefix##_ae(); void prefix##_af(); \
    void prefix##_b0(); void prefix##_b1(); void prefix##_b2(); void prefix##_b3(); \
    void prefix##_b4(); void prefix##_b5(); void prefix##_b6(); void prefix##_b7(); \
    void prefix##_b8(); void prefix##_b9(); void prefix##_ba(); void prefix##_bb(); \
    void prefix##_bc(); void prefix##_bd(); void prefix##_be(); void prefix##_bf(); \
    void prefix##_c0(); void prefix##_c1(); void prefix##_c2(); void prefix##_c3(); \
    void prefix##_c4(); void prefix##_c5(); void prefix##_c6(); void prefix##_c7(); \
    void prefix##_c8(); void prefix##_c9(); void prefix##_ca(); void prefix##_cb(); \
    void prefix##_cc(); void prefix##_cd(); void prefix##_ce(); void prefix##_cf(); \
    void prefix##_d0(); void prefix##_d1(); void prefix##_d2(); void prefix##_d3(); \
    void prefix##_d4(); void prefix##_d5(); void prefix##_d6(); void prefix##_d7(); \
    void prefix##_d8(); void prefix##_d9(); void prefix##_da(); void prefix##_db(); \
    void prefix##_dc(); void prefix##_dd(); void prefix##_de(); void prefix##_df(); \
    void prefix##_e0(); void prefix##_e1(); void prefix##_e2(); void prefix##_e3(); \
    void prefix##_e4(); void prefix##_e5(); void prefix##_e6(); void prefix##_e7(); \
    void prefix##_e8(); void prefix##_e9(); void prefix##_ea(); void prefix##_eb(); \
    void prefix##_ec(); void prefix##_ed(); void prefix##_ee(); void prefix##_ef(); \
    void prefix##_f0(); void prefix##_f1(); void prefix##_f2(); void prefix##_f3(); \
    void prefix##_f4(); void prefix##_f5(); void prefix##_f6(); void prefix##_f7(); \
    void prefix##_f8(); void prefix##_f9(); void prefix##_fa(); void prefix##_fb(); \
    void prefix##_fc(); void prefix##_fd(); void prefix##_fe(); void prefix##_ff();

    PROTOTYPES(op)
    PROTOTYPES(cb)
    PROTOTYPES(dd)
    PROTOTYPES(ed)
    PROTOTYPES(fd)
    PROTOTYPES(xycb)
#undef PROTOTYPES
};
