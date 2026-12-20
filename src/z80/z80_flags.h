// Z80 flag model and lookup tables — verbatim port of MAME 0.264
//   src/devices/cpu/z80/z80.cpp (flag bit defines lines 138-146; tables
//   initialised in device_start() lines 3345-3420).
// license: BSD-3-Clause (MAME contributors) — see THIRD_PARTY.md
//
// These tables are the behavioural reference for every ALU/shift/bit operation
// in the recompiler and the reference interpreter. The undocumented X/Y flag
// bits (bits 3 and 5) are folded in exactly as MAME does, so flag-observable
// behaviour matches the oracle instruction-for-instruction.
//
// Flag byte layout (MAME internal == what PUSH AF pushes):
//   bit7 SF | bit6 ZF | bit5 YF | bit4 HF | bit3 XF | bit2 PF/VF | bit1 NF | bit0 CF
#pragma once

#include <cstdint>

namespace z80 {

// Flag bit masks (MAME z80.cpp lines 138-146)
constexpr uint8_t CF = 0x01;
constexpr uint8_t NF = 0x02;
constexpr uint8_t PF = 0x04;
constexpr uint8_t VF = PF;   // overflow shares the parity flag bit
constexpr uint8_t XF = 0x08; // undocumented bit 3
constexpr uint8_t HF = 0x10;
constexpr uint8_t YF = 0x20; // undocumented bit 5
constexpr uint8_t ZF = 0x40;
constexpr uint8_t SF = 0x80;

// Flag tables (populated on first flags(); read-only afterwards).
// Indexing for the ALU-with-carry tables matches MAME exactly:
//   SZHVC_add[(c << 16) | (oldval << 8) | newval]   (c = carry-in 0/1)
//   SZHVC_sub[(c << 16) | (oldval << 8) | newval]
// where oldval = destination before the op (A for 8-bit, HL for 16-bit) and
// newval = result. MAME names these padd/padc/psub/psbc halves.
struct FlagTables {
    uint8_t SZ[256];       // zero/sign (+ undocumented X/Y from the value)
    uint8_t SZ_BIT[256];   // zero/sign/parity(=zero) for BIT, + X/Y
    uint8_t SZP[256];      // zero/sign/parity, + X/Y
    uint8_t SZHV_inc[256]; // INC r8: zero/sign/half-carry/overflow, + X/Y
    uint8_t SZHV_dec[256]; // DEC r8: zero/sign/half-carry/overflow/ne, + X/Y
    uint8_t *SZHVC_add;    // [2*256*256] ADD/ADC flag matrix (carry-in major)
    uint8_t *SZHVC_sub;    // [2*256*256] SUB/SBC/CP flag matrix
};

// Initialise the tables (idempotent). Called once before first use.
const FlagTables &flags();

} // namespace z80
