// Z80 disassembler — portable port of MAME's src/devices/cpu/z80/z80dasm.cpp
// license:BSD-3-Clause  copyright-holders:Juergen Buchmueller
// See THIRD_PARTY.md. The opcode tables (z80dasm_tables.inc) are extracted
// verbatim from the pinned MAME source; the driver code below is a minimal
// port replacing MAME's data_buffer/ostream plumbing with plain streams.
#pragma once

#include <cstdint>
#include <string>

namespace z80dasm {

// Step/control flags (subset of MAME's util::disasm_interface flags we need)
enum : uint32_t {
    FLAG_SUPPORTED  = 1u << 0,
    FLAG_STEP_COND  = 1u << 1, // conditional instruction
    FLAG_STEP_OVER  = 1u << 2,
    FLAG_STEP_OUT   = 1u << 3,
};

struct Result {
    uint32_t len = 0;      // instruction length in bytes
    uint32_t flags = 0;    // FLAG_* bits
    std::string text;      // formatted instruction
};

// Disassemble one instruction at `pc` from `mem` (64K). `params` mirrors
// MAME's disassembly parameter buffer: for plain code analysis pass the same
// memory (MAME's debug disassembler passes the opcode stream and a params
// stream; for our purposes they are the same bytes).
Result disassemble(uint16_t pc, const uint8_t *mem);

} // namespace z80dasm
