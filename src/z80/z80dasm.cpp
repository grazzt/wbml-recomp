// Z80 disassembler — portable port of MAME's src/devices/cpu/z80/z80dasm.cpp
// license:BSD-3-Clause  copyright-holders:Juergen Buchmueller
// See THIRD_PARTY.md. Tables extracted verbatim into z80dasm_tables.inc.

#include "z80dasm.h"
#include <sstream>
#include <cstdio>
#include <cstdarg>

// names used inside the extracted MAME tables (must precede the include)
enum e_mnemonics
{
    zADC  ,zADD  ,zAND  ,zBIT  ,zCALL ,zCCF  ,zCP   ,zCPD  ,
    zCPDR ,zCPI  ,zCPIR ,zCPL  ,zDAA  ,zDB   ,zDEC  ,zDI   ,
    zDJNZ ,zEI   ,zEX   ,zEXX  ,zHLT  ,zIM   ,zIN   ,zINC  ,
    zIND  ,zINDR ,zINI  ,zINIR ,zJP   ,zJR   ,zLD   ,zLDD  ,
    zLDDR ,zLDI  ,zLDIR ,zNEG  ,zNOP  ,zOR   ,zOTDR ,zOTIR ,
    zOUT  ,zOUTD ,zOUTI ,zPOP  ,zPUSH ,zRES  ,zRET  ,zRETI ,
    zRETN ,zRL   ,zRLA  ,zRLC  ,zRLCA ,zRLD  ,zRR   ,zRRA  ,
    zRRC  ,zRRCA ,zRRD  ,zRST  ,zSBC  ,zSCF  ,zSET  ,zSLA  ,
    zSLL  ,zSRA  ,zSRL  ,zSUB  ,zXOR
};

constexpr uint32_t STEP_OVER = z80dasm::FLAG_STEP_OVER;
constexpr uint32_t STEP_COND = z80dasm::FLAG_STEP_COND;
constexpr uint32_t STEP_OUT = z80dasm::FLAG_STEP_OUT;
constexpr uint32_t SUPPORTED = z80dasm::FLAG_SUPPORTED;

#include "z80dasm_tables.inc"

namespace z80dasm {

namespace {

struct mem_reader {
    const uint8_t *mem;
    uint8_t r8(uint32_t a) const { return mem[a & 0xFFFF]; }
    uint32_t r16(uint32_t a) const { return mem[a & 0xFFFF] | (mem[(a + 1) & 0xFFFF] << 8); }
};

char sign(int8_t offset) { return (offset < 0) ? '-' : '+'; }
uint32_t offs(int8_t offset) { return (offset < 0) ? (uint32_t)(-offset) : (uint32_t)offset; }

std::string fmt(const char *f, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

} // namespace

Result disassemble(uint16_t pc, const uint8_t *mem)
{
    Result res;
    std::ostringstream stream;
    mem_reader opcodes{mem};
    mem_reader params{mem}; // MAME passes separate buffers; for code analysis they are the same bytes

    int8_t offset = 0;
    uint32_t pos = pc;
    std::string ixy = "oops!!";

    const z80dasm_entry *d = nullptr;
    uint8_t op = opcodes.r8(pos++);
    switch (op)
    {
    case 0xcb:
        op = opcodes.r8(pos++);
        d = &mnemonic_cb[op];
        break;
    case 0xed:
        d = &mnemonic_ed[opcodes.r8(pos++)];
        if (d->mnemonic == zDB)
            pos--;
        break;
    case 0xdd:
    {
        ixy = "ix";
        uint8_t op1 = opcodes.r8(pos++);
        if (op1 == 0xcb)
        {
            offset = (int8_t)params.r8(pos++);
            op1 = params.r8(pos++);
            d = &mnemonic_xx_cb[op1];
        }
        else
        {
            d = &mnemonic_xx[op1];
            if (d->mnemonic == zDB)
                pos--;
        }
        break;
    }
    case 0xfd:
    {
        ixy = "iy";
        uint8_t op1 = opcodes.r8(pos++);
        if (op1 == 0xcb)
        {
            offset = (int8_t)params.r8(pos++);
            op1 = params.r8(pos++);
            d = &mnemonic_xx_cb[op1];
        }
        else
        {
            d = &mnemonic_xx[op1];
            if (d->mnemonic == zDB)
                pos--;
        }
        break;
    }
    default:
        d = &mnemonic_main[op];
        break;
    }

    uint32_t flags = s_flags[d->mnemonic];
    if (d->arguments)
    {
        stream << fmt("%-4s ", s_mnemonic[d->mnemonic]);
        const char *src = d->arguments;
        while (*src)
        {
            switch (*src)
            {
            case '?': /* illegal opcode */
                stream << fmt("$%02x", op);
                break;
            case 'A':
                stream << fmt("$%04X", params.r16(pos));
                pos += 2;
                if (src != d->arguments)
                    flags |= FLAG_STEP_COND;
                break;
            case 'B': /* Byte op arg */
                stream << fmt("$%02X", params.r8(pos++));
                break;
            case 'N': /* Immediate 16 bit */
                stream << fmt("$%04X", params.r16(pos));
                pos += 2;
                break;
            case 'O': /* Offset relative to PC */
                stream << fmt("$%04X", (pc + (int8_t)params.r8(pos++) + 2) & 0xffff);
                if (src != d->arguments)
                    flags |= FLAG_STEP_COND;
                break;
            case 'P': /* Port number */
                stream << fmt("$%02X", params.r8(pos++));
                break;
            case 'V': /* Restart vector */
                stream << fmt("$%02X", op & 0x38);
                break;
            case 'W': /* Memory address word */
                stream << fmt("$%04X", params.r16(pos));
                pos += 2;
                break;
            case 'X':
                offset = (int8_t)params.r8(pos++);
                [[fallthrough]];
            case 'Y':
                stream << fmt("(%s%c$%02x)", ixy.c_str(), sign(offset), offs(offset));
                break;
            case 'I':
                stream << ixy;
                break;
            default:
                stream << *src;
            }
            src++;
        }
        if (d->mnemonic == zRET)
            flags |= FLAG_STEP_COND;
    }
    else
    {
        stream << s_mnemonic[d->mnemonic];
    }

    res.len = pos - pc;
    res.flags = flags | FLAG_SUPPORTED;
    res.text = stream.str();
    return res;
}

} // namespace z80dasm
