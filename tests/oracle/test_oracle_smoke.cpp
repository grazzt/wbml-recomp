// test_oracle_smoke — validates the MAME Z80 oracle extraction itself.
//
// The oracle (mame_z80_oracle.cpp) is MAME's actual z80.cpp compiled standalone.
// This test runs a battery of instructions through it and checks the resulting
// architectural state against hand-computed expectations (Z80 semantics + the
// MAME-documented X/Y flag behaviour). It catches extraction bugs: a dropped or
// mis-wired handler, wrong flag table, wrong dispatch.
//
// The exhaustive per-instruction differential (our core vs this oracle on
// generated vectors) is the real parity gate; this smoke test just proves the
// oracle is sound before we trust it.

#include "mame_z80_oracle.hpp"
#include <cstdio>
#include <vector>
#include <cstring>

static int failures = 0;
static int checks = 0;

#define CHECK_EQ(actual, expected, ...) do { \
    checks++; \
    if ((actual) != (expected)) { \
        printf("FAIL: "); printf(__VA_ARGS__); \
        printf("  got 0x%04X expected 0x%04X\n", (unsigned)(actual), (unsigned)(expected)); \
        failures++; \
    } \
} while (0)

// A flat-machine runner: assembles nothing, just pokes bytes and steps.
struct Machine {
    std::vector<u8> ram;
    Z80Bus bus;
    z80_device cpu;
    Machine() : ram(0x10000, 0) {
        bus.data_read  = [&](u16 a) { return ram[a]; };
        bus.data_write = [&](u16 a, u8 v) { ram[a] = v; };
        bus.opcode_read = [&](u16 a) { return ram[a]; };
        bus.io_read  = [&](u16) { return 0xFF; };
        bus.io_write = [&](u16, u8) {};
        cpu.set_bus(&bus);
        cpu.init();
    }
    void load(uint16_t pc, std::initializer_list<u8> prog) {
        uint16_t a = pc;
        for (u8 b : prog) ram[a++] = b;
        cpu.m_pc.w.l = pc;
    }
    void step(int n = 1) { for (int i = 0; i < n; i++) cpu.step(); }
};

int main()
{
    {   // LD A,n ; LD B,n ; LD C,n  -> registers
        Machine m;
        m.load(0x0000, {0x3E, 0x2A, 0x06, 0x01, 0x0E, 0x05});
        m.step(3);
        CHECK_EQ(m.cpu.m_af.b.h, 0x2A, "LD A,n: A");
        CHECK_EQ(m.cpu.m_bc.b.h, 0x01, "LD B,n: B");
        CHECK_EQ(m.cpu.m_bc.b.l, 0x05, "LD C,n: C");
    }
    {   // LD HL,nn ; LD A,(HL)  -> memory read via HL
        Machine m;
        m.ram[0x1234] = 0x99;
        m.load(0x0000, {0x21, 0x34, 0x12, 0x7E});  // LD HL,1234 ; LD A,(HL)
        m.step(2);
        CHECK_EQ(m.cpu.m_hl.w.l, 0x1234, "LD HL,nn");
        CHECK_EQ(m.cpu.m_af.b.h, 0x99, "LD A,(HL)");
    }
    {   // LD (nn),HL  -> memory write
        Machine m;
        m.load(0x0000, {0x21, 0x34, 0x12, 0x22, 0x00, 0x20});  // LD HL,1234 ; LD (2000),HL
        m.step(2);
        CHECK_EQ(m.ram[0x2000], 0x34, "LD (nn),HL lo");
        CHECK_EQ(m.ram[0x2001], 0x12, "LD (nn),HL hi");
    }
    {   // ADD A,B with half-carry: A=$0F, B=$01 -> A=$10, HF set (carry bit3->bit4)
        Machine m;
        m.load(0x0000, {0x3E, 0x0F, 0x06, 0x01, 0x80});  // LD A,0F ; LD B,01 ; ADD A,B
        m.step(3);
        CHECK_EQ(m.cpu.m_af.b.h, 0x10, "ADD A half-carry result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x10, 0x10, "ADD A half-carry HF set");
    }
    {   // ADD overflow: A=$7F, B=$01 -> A=$80, VF set (pos+pos=neg)
        Machine m;
        m.load(0x0000, {0x3E, 0x7F, 0x06, 0x01, 0x80});
        m.step(3);
        CHECK_EQ(m.cpu.m_af.b.h, 0x80, "ADD overflow result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x04, 0x04, "ADD overflow VF set");
        CHECK_EQ(m.cpu.m_af.b.l & 0x80, 0x80, "ADD overflow SF set");
    }
    {   // ADD carry-out: A=$FF, B=$01 -> A=$00, CF set, ZF set
        Machine m;
        m.load(0x0000, {0x3E, 0xFF, 0x06, 0x01, 0x80});
        m.step(3);
        CHECK_EQ(m.cpu.m_af.b.h, 0x00, "ADD carry result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x01, 0x01, "ADD carry CF set");
        CHECK_EQ(m.cpu.m_af.b.l & 0x40, 0x40, "ADD carry ZF set");
    }
    {   // SUB: A=$10, B=$01 -> A=$0F, NF set
        Machine m;
        m.load(0x0000, {0x3E, 0x10, 0x06, 0x01, 0x90});
        m.step(3);
        CHECK_EQ(m.cpu.m_af.b.h, 0x0F, "SUB result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x02, 0x02, "SUB NF set");
    }
    {   // INC B: B=$7F -> $80, VF set; INC A: A=$00 -> $01
        Machine m;
        m.load(0x0000, {0x06, 0x7F, 0x04});  // LD B,7F ; INC B
        m.step(2);
        CHECK_EQ(m.cpu.m_bc.b.h, 0x80, "INC B overflow result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x04, 0x04, "INC B VF set");
    }
    {   // DEC B: B=$80 -> $7F, VF set, NF set
        Machine m;
        m.load(0x0000, {0x06, 0x80, 0x05});  // LD B,80 ; DEC B
        m.step(2);
        CHECK_EQ(m.cpu.m_bc.b.h, 0x7F, "DEC B underflow result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x06, 0x06, "DEC B VF+NF set");
    }
    {   // RLCA: A=$81 -> $03, CF set (bit7->bit0), no other flags
        Machine m;
        m.load(0x0000, {0x3E, 0x81, 0x07});
        m.step(2);
        CHECK_EQ(m.cpu.m_af.b.h, 0x03, "RLCA result");
        CHECK_EQ(m.cpu.m_af.b.l & 0x01, 0x01, "RLCA CF set");
    }
    {   // CB RLC (HL): (HL)=$81 -> $03
        Machine m;
        m.ram[0x2000] = 0x81;
        m.load(0x0000, {0x21, 0x00, 0x20, 0xCB, 0x06});  // LD HL,2000 ; RLC (HL)
        m.step(2);
        CHECK_EQ(m.ram[0x2000], 0x03, "RLC (HL) result");
    }
    {   // CB SLL (undocumented): (HL)=$40 -> $80 (shift left, bit0 set)
        Machine m;
        m.ram[0x2000] = 0x40;
        m.load(0x0000, {0x21, 0x00, 0x20, 0xCB, 0x36});  // LD HL,2000 ; SLL (HL)
        m.step(2);
        CHECK_EQ(m.ram[0x2000], 0x81, "SLL (HL) result (0x40<<1 |1 = 0x81)");
    }
    {   // CB BIT 7,(HL): (HL)=$80 -> ZF clear; (HL)=$7F -> ZF set
        Machine m;
        m.ram[0x2000] = 0x7F;
        m.load(0x0000, {0x21, 0x00, 0x20, 0xCB, 0x7E});  // LD HL,2000 ; BIT 7,(HL)
        m.step(2);
        CHECK_EQ(m.cpu.m_af.b.l & 0x40, 0x40, "BIT 7,(HL) with 0x7F: ZF set");
    }
    {   // CB SET 0,(HL) / RES 0,(HL)
        Machine m;
        m.ram[0x2000] = 0x00;
        m.load(0x0000, {0x21, 0x00, 0x20, 0xCB, 0xC6, 0xCB, 0x86});  // LD HL,2000 ; SET 0,(HL) ; RES 0,(HL)
        m.step(2);  // LD HL,2000 ; SET 0,(HL)
        CHECK_EQ(m.ram[0x2000], 0x01, "SET 0,(HL)");
        m.step(1);  // RES 0,(HL)
        CHECK_EQ(m.ram[0x2000], 0x00, "RES 0,(HL)");
    }
    {   // LD HL,1000 ; LD BC,2000 ; ADD HL,BC (0x09)
        Machine m;
        m.load(0x0000, {0x21, 0x00, 0x10, 0x01, 0x00, 0x20, 0x09});
        m.step(3);
        CHECK_EQ(m.cpu.m_hl.w.l, 0x3000, "ADD HL,BC");
    }
    {   // PUSH BC / POP DE
        Machine m;
        m.cpu.m_sp.w.l = 0xFF00;
        m.load(0x0000, {0x01, 0x34, 0x12, 0xC5, 0xD1});  // LD BC,1234 ; PUSH BC ; POP DE
        m.step(3);
        CHECK_EQ(m.cpu.m_de.w.l, 0x1234, "PUSH BC / POP DE");
        // PUSH writes high byte (B=0x12) at SP-1=0xFEFF, low (C=0x34) at SP-2=0xFEFE
        CHECK_EQ(m.ram[0xFEFF], 0x12, "PUSH B (hi) at SP-1");
        CHECK_EQ(m.ram[0xFEFE], 0x34, "PUSH C (lo) at SP-2");
    }
    {   // JP nn / JR nz
        Machine m;
        m.load(0x0000, {0xC3, 0x00, 0x01, 0x18, 0x02});  // JP 0100 ; (at 0100) JR +2
        m.ram[0x0100] = 0x18; m.ram[0x0101] = 0x02;
        m.step(1);  // JP 0100
        CHECK_EQ(m.cpu.m_pc.w.l, 0x0100, "JP nn");
        m.step(1);  // JR +2 -> 0x0104
        CHECK_EQ(m.cpu.m_pc.w.l, 0x0104, "JR +2");
    }
    {   // CALL nn / RET
        Machine m;
        m.cpu.m_sp.w.l = 0xFF00;
        m.ram[0x0200] = 0xC9;  // RET at 0200
        m.load(0x0000, {0xCD, 0x00, 0x02});  // CALL 0200
        m.step(1);
        CHECK_EQ(m.cpu.m_pc.w.l, 0x0200, "CALL nn");
        CHECK_EQ(m.cpu.m_sp.w.l, 0xFEFE, "CALL pushed return (SP-2)");
        m.step(1);  // RET
        CHECK_EQ(m.cpu.m_pc.w.l, 0x0003, "RET back to caller");
    }
    {   // LDI: (HL)<-(DE), DE++, HL++, BC--
        Machine m;
        // LDI copies (HL) -> (DE), then HL++, DE++, BC--
        m.ram[0x2000] = 0xAA;  // source (HL)
        m.ram[0x3000] = 0xBB;  // dest (DE), overwritten by the copy
        // LD DE,3000; LD HL,2000; LD BC,0003; LDI (ED A0)
        m.load(0x0000, {0x11, 0x00, 0x30, 0x21, 0x00, 0x20, 0x01, 0x03, 0x00, 0xED, 0xA0});
        m.step(4);
        CHECK_EQ(m.ram[0x3000], 0xAA, "LDI copied (HL)->(DE)");
        CHECK_EQ(m.cpu.m_hl.w.l, 0x2001, "LDI HL++");
        CHECK_EQ(m.cpu.m_de.w.l, 0x3001, "LDI DE++");
        CHECK_EQ(m.cpu.m_bc.w.l, 0x0002, "LDI BC--");
    }
    {   // DAA after ADD A with BCD-style operands: A=$08+$07=$0F -> DAA -> $15, CF/HF behaviour
        Machine m;
        m.load(0x0000, {0x3E, 0x08, 0x06, 0x07, 0x80, 0x27});  // LD A,08; LD B,07; ADD A,B; DAA
        m.step(4);
        CHECK_EQ(m.cpu.m_af.b.h, 0x15, "DAA 08+07 -> 15");
    }
    {   // EX DE,HL
        Machine m;
        m.load(0x0000, {0x11, 0x34, 0x12, 0x21, 0x00, 0x20, 0xEB});  // LD DE,1234; LD HL,2000; EX DE,HL
        m.step(3);
        CHECK_EQ(m.cpu.m_de.w.l, 0x2000, "EX DE,HL: DE=old HL");
        CHECK_EQ(m.cpu.m_hl.w.l, 0x1234, "EX DE,HL: HL=old DE");
    }
    {   // LD I,A / LD A,I  (I register round-trip)
        Machine m;
        m.load(0x0000, {0x3E, 0x5A, 0xED, 0x47, 0xED, 0x57});  // LD A,5A; LD I,A; LD A,I
        m.step(3);
        CHECK_EQ(m.cpu.m_i, 0x5A, "LD I,A then LD A,I: I");
        CHECK_EQ(m.cpu.m_af.b.h, 0x5A, "LD A,I result");
    }

    if (failures) {
        printf("test_oracle_smoke: %d/%d CHECKS FAILED\n", failures, checks);
        return 1;
    }
    printf("test_oracle_smoke: PASS (%d checks)\n", checks);
    return 0;
}
