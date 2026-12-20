// test_z80_flags — verifies the ported MAME flag tables against independent
// first-principles Z80 facts (not against the port itself), so the test can
// actually fail. Covers parity, sign/zero, the undocumented X/Y bit folding,
// INC/DEC overflow + half-carry, and spot checks of the ADD/ADC/SUB/SBC/CP
// carry matrices (including the carry-in-major indexing MAME uses).

#include "z80/z80_flags.h"
#include <cstdio>
#include <cstdlib>

using namespace z80;

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static int popcount(uint8_t v) { int p = 0; while (v) { p += v & 1; v >>= 1; } return p; }

int main()
{
    const FlagTables &t = flags();

    // --- parity: PF set iff even number of set bits (standard even parity) ---
    for (int i = 0; i < 256; i++)
    {
        bool even = (popcount((uint8_t)i) % 2) == 0;
        bool pf = (t.SZP[i] & PF) != 0;
        CHECK(even == pf, "SZP[%d] parity: got PF=%d expected %d", i, pf, even);
    }

    // --- sign / zero ---
    CHECK((t.SZ[0x00] & ZF) != 0 && (t.SZ[0x00] & SF) == 0, "SZ[0] should be Z, not S");
    CHECK((t.SZ[0x80] & SF) != 0 && (t.SZ[0x80] & ZF) == 0, "SZ[0x80] should be S, not Z");
    CHECK((t.SZ[0x7f] & SF) == 0 && (t.SZ[0x7f] & ZF) == 0, "SZ[0x7f] should be neither S nor Z");
    for (int i = 1; i < 256; i++)
        CHECK((t.SZ[i] & ZF) == 0, "SZ[%d] nonzero must not set Z", i);

    // --- undocumented X/Y bits: bits 3 and 5 of the value copy into flags ---
    for (int i = 0; i < 256; i++)
    {
        CHECK((t.SZ[i] & (XF | YF)) == (uint8_t)(i & (XF | YF)),
              "SZ[%d] X/Y bits: got %02x expected value bits %02x", i, t.SZ[i] & (XF | YF), i & (XF | YF));
        CHECK((t.SZP[i] & (XF | YF)) == (uint8_t)(i & (XF | YF)),
              "SZP[%d] X/Y bits mismatch", i);
    }

    // --- SZ_BIT[0] = ZF|PF (BIT with tested bit clear); MAME z80.cpp ---
    CHECK(t.SZ_BIT[0x00] == (ZF | PF), "SZ_BIT[0] expected ZF|PF=%02x got %02x", ZF | PF, t.SZ_BIT[0]);

    // --- INC: overflow when result==0x80, half-carry when low nibble==0 ---
    CHECK((t.SZHV_inc[0x80] & VF) != 0, "INC result 0x80 must set V");
    CHECK((t.SZHV_inc[0x7f] & VF) == 0, "INC result 0x7f must not set V");
    CHECK((t.SZHV_inc[0x00] & HF) != 0, "INC result 0x00 must set H");
    CHECK((t.SZHV_inc[0x01] & HF) == 0, "INC result 0x01 must not set H");
    CHECK((t.SZHV_inc[0x10] & HF) != 0, "INC result 0x10 must set H");

    // --- DEC: always NF; overflow when result==0x7f; half-carry when low nibble==0xf ---
    for (int i = 0; i < 256; i++)
        CHECK((t.SZHV_dec[i] & NF) != 0, "DEC result %d must set N", i);
    CHECK((t.SZHV_dec[0x7f] & VF) != 0, "DEC result 0x7f must set V");
    CHECK((t.SZHV_dec[0x80] & VF) == 0, "DEC result 0x80 must not set V");
    CHECK((t.SZHV_dec[0x0f] & HF) != 0, "DEC result 0x0f must set H");
    CHECK((t.SZHV_dec[0x00] & HF) == 0, "DEC result 0x00 must not set H");

    // --- ADD matrix (carry-in 0): 0xFF + 0x01 = 0x00, carry out, half-carry ---
    {
        uint8_t f = t.SZHVC_add[(0 << 16) | (0xFF << 8) | 0x00];
        CHECK((f & CF) != 0, "ADD 0xFF+0x01 must set C");
        CHECK((f & HF) != 0, "ADD 0xFF+0x01 must set H");
        CHECK((f & ZF) != 0, "ADD 0xFF+0x01 result 0 must set Z");
    }
    // --- ADD matrix (carry-in 1): 0xFF + 0x00 + 1 = 0x00, carry out ---
    {
        uint8_t f = t.SZHVC_add[(1 << 16) | (0xFF << 8) | 0x00];
        CHECK((f & CF) != 0, "ADC 0xFF+0+1 must set C");
    }
    // --- ADD no carry: 0x01 + 0x02 = 0x03, no flags except none ---
    {
        uint8_t f = t.SZHVC_add[(0 << 16) | (0x01 << 8) | 0x03];
        CHECK((f & (CF | HF | ZF | SF | NF)) == 0, "ADD 0x01+0x02=0x03 must set no S/Z/H/C/N");
        CHECK((f & (XF | YF)) == (0x03 & (XF | YF)), "ADD 0x01+0x02 X/Y from result");
    }
    // --- SUB matrix (carry-in 0): 0x00 - 0x01 = 0xFF, borrow (C), N set ---
    {
        uint8_t f = t.SZHVC_sub[(0 << 16) | (0x00 << 8) | 0xFF];
        CHECK((f & CF) != 0, "SUB 0x00-0x01 must set C (borrow)");
        CHECK((f & NF) != 0, "SUB must set N");
    }
    // --- SUB no borrow: 0x05 - 0x03 = 0x02 ---
    {
        uint8_t f = t.SZHVC_sub[(0 << 16) | (0x05 << 8) | 0x02];
        CHECK((f & CF) == 0, "SUB 0x05-0x03 must not set C");
        CHECK((f & NF) != 0, "SUB must set N");
        CHECK((f & ZF) == 0, "SUB 0x05-0x03 result 2 must not set Z");
    }
    // --- SBC with carry-in 1: 0x00 - 0x00 - 1 = 0xFF, borrow ---
    {
        uint8_t f = t.SZHVC_sub[(1 << 16) | (0x00 << 8) | 0xFF];
        CHECK((f & CF) != 0, "SBC 0x00-0-1 must set C");
    }
    // --- CP indexes SUB by (A<<8)|result. CP 0x05 vs 0x05 -> result 0x00: zero, no borrow ---
    {
        uint8_t f = t.SZHVC_sub[(0 << 16) | (0x05 << 8) | 0x00];
        CHECK((f & ZF) != 0, "CP 0x05 vs 0x05 (result 0) must set Z");
        CHECK((f & CF) == 0, "CP 0x05 vs 0x05 must not set C");
        CHECK((f & NF) != 0, "CP must set N");
    }
    // --- CP 0x05 vs 0x0A -> result 0xFB, borrow set ---
    {
        uint8_t f = t.SZHVC_sub[(0 << 16) | (0x05 << 8) | 0xFB];
        CHECK((f & CF) != 0, "CP 0x05 vs 0x0A (A<value) must set C");
        CHECK((f & ZF) == 0, "CP 0x05 vs 0x0A result nonzero must not set Z");
    }

    if (failures)
    {
        printf("test_z80_flags: %d FAILURE(S)\n", failures);
        return 1;
    }
    printf("test_z80_flags: PASS (all flag-table checks)\n");
    return 0;
}
