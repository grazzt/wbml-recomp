// MC-8123 decryption — standalone port of MAME's src/devices/cpu/z80/mc8123.cpp
// license: BSD-3-Clause
// copyright-holders: Nicola Salmoria, David Widel
// See THIRD_PARTY.md.
//
// The decrypt function bodies below are a line-faithful port of MAME's; only
//   - bitswap<8>(v, ...)  -> bitswap8(v, ...)  (same MSB-first semantics, see coretmpl.h)
//   - offs_t              -> uint32_t
//   - required_region_ptr -> plain pointer
// were changed. The BITS(...) variadic macro is kept verbatim so the XOR masks
// cannot drift from upstream.

#include "mc8123.h"

namespace mc8123 {
namespace {

// MAME bitswap<8>(val, b0, ..., b7): arguments listed from MOST significant
// output position to least (src/lib/util/coretmpl.h):
//   result bit7 <- val bit b0 ... result bit0 <- val bit b7.
inline uint8_t bitswap8(uint8_t v, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3,
                        uint8_t b4, uint8_t b5, uint8_t b6, uint8_t b7)
{
    return (uint8_t)(((v >> b0) & 1) << 7 | ((v >> b1) & 1) << 6 | ((v >> b2) & 1) << 5 |
                     ((v >> b3) & 1) << 4 | ((v >> b4) & 1) << 3 | ((v >> b5) & 1) << 2 |
                     ((v >> b6) & 1) << 1 | ((v >> b7) & 1));
}

template <typename T> constexpr uint8_t BITS(T b) { return uint8_t(1) << b; }
template <typename T, typename... U> constexpr uint8_t BITS(T b, U... c) { return (uint8_t(1) << b) | BITS(c...); }

template <typename T> inline constexpr uint8_t BIT(T v, unsigned n) { return (v >> n) & 1; }

uint8_t decrypt_type0(uint8_t val, uint8_t param, unsigned swap)
{
    if (swap == 0) val = bitswap8(val, 7, 5, 3, 1, 2, 0, 6, 4);
    if (swap == 1) val = bitswap8(val, 5, 3, 7, 2, 1, 0, 4, 6);
    if (swap == 2) val = bitswap8(val, 0, 3, 4, 6, 7, 1, 5, 2);
    if (swap == 3) val = bitswap8(val, 0, 7, 3, 2, 6, 4, 1, 5);

    if (BIT(param, 3) && BIT(val, 7))
        val ^= BITS(5, 3, 0);

    if (BIT(param, 2) && BIT(val, 6))
        val ^= BITS(7, 2, 1);

    if (BIT(val, 6)) val ^= BITS(7);

    if (BIT(param, 1) && BIT(val, 7))
        val ^= BITS(6);

    if (BIT(val, 2)) val ^= BITS(5, 0);

    val ^= BITS(4, 3, 1);

    if (BIT(param, 2)) val ^= BITS(5, 2, 0);
    if (BIT(param, 1)) val ^= BITS(7, 6);
    if (BIT(param, 0)) val ^= BITS(5, 0);

    if (BIT(param, 0)) val = bitswap8(val, 7, 6, 5, 1, 4, 3, 2, 0);

    return val;
}

uint8_t decrypt_type1a(uint8_t val, uint8_t param, unsigned swap)
{
    if (swap == 0) val = bitswap8(val, 4, 2, 6, 5, 3, 7, 1, 0);
    if (swap == 1) val = bitswap8(val, 6, 0, 5, 4, 3, 2, 1, 7);
    if (swap == 2) val = bitswap8(val, 2, 3, 6, 1, 4, 0, 7, 5);
    if (swap == 3) val = bitswap8(val, 6, 5, 1, 3, 2, 7, 0, 4);

    if (BIT(param, 2)) val = bitswap8(val, 7, 6, 1, 5, 3, 2, 4, 0);

    if (BIT(val, 1)) val ^= BITS(0);
    if (BIT(val, 6)) val ^= BITS(3);
    if (BIT(val, 7)) val ^= BITS(6, 3);
    if (BIT(val, 2)) val ^= BITS(6, 3, 1);
    if (BIT(val, 4)) val ^= BITS(7, 6, 2);

    if (BIT(val, 7) ^ BIT(val, 2))
        val ^= BITS(4);

    val ^= BITS(6, 3, 1, 0);

    if (BIT(param, 3)) val ^= BITS(7, 2);
    if (BIT(param, 1)) val ^= BITS(6, 3);

    if (BIT(param, 0)) val = bitswap8(val, 7, 6, 1, 4, 3, 2, 5, 0);

    return val;
}

uint8_t decrypt_type1b(uint8_t val, uint8_t param, unsigned swap)
{
    if (swap == 0) val = bitswap8(val, 1, 0, 3, 2, 5, 6, 4, 7);
    if (swap == 1) val = bitswap8(val, 2, 0, 5, 1, 7, 4, 6, 3);
    if (swap == 2) val = bitswap8(val, 6, 4, 7, 2, 0, 5, 1, 3);
    if (swap == 3) val = bitswap8(val, 7, 1, 3, 6, 0, 2, 5, 4);

    if (BIT(val, 2) && BIT(val, 0))
        val ^= BITS(7, 4);

    if (BIT(val, 7)) val ^= BITS(2);
    if (BIT(val, 5)) val ^= BITS(7, 2);
    if (BIT(val, 1)) val ^= BITS(5);
    if (BIT(val, 6)) val ^= BITS(1);
    if (BIT(val, 4)) val ^= BITS(6, 5);
    if (BIT(val, 0)) val ^= BITS(6, 2, 1);
    if (BIT(val, 3)) val ^= BITS(7, 6, 2, 1, 0);

    val ^= BITS(6, 4, 0);

    if (BIT(param, 3)) val ^= BITS(4, 1);
    if (BIT(param, 2)) val ^= BITS(7, 6, 3, 0);
    if (BIT(param, 1)) val ^= BITS(4, 3);
    if (BIT(param, 0)) val ^= BITS(6, 2, 1, 0);

    return val;
}

uint8_t decrypt_type2a(uint8_t val, uint8_t param, unsigned swap)
{
    if (swap == 0) val = bitswap8(val, 0, 1, 4, 3, 5, 6, 2, 7);
    if (swap == 1) val = bitswap8(val, 6, 3, 0, 5, 7, 4, 1, 2);
    if (swap == 2) val = bitswap8(val, 1, 6, 4, 5, 0, 3, 7, 2);
    if (swap == 3) val = bitswap8(val, 4, 6, 7, 5, 2, 3, 1, 0);

    if (BIT(val, 3) || (BIT(param, 1) && BIT(val, 2)))
        val = bitswap8(val, 6, 0, 7, 4, 3, 2, 1, 5);

    if (BIT(val, 5)) val ^= BITS(7);
    if (BIT(val, 6)) val ^= BITS(5);
    if (BIT(val, 0)) val ^= BITS(6);
    if (BIT(val, 4)) val ^= BITS(3, 0);
    if (BIT(val, 1)) val ^= BITS(2);

    val ^= BITS(7, 6, 5, 4, 1);

    if (BIT(param, 2)) val ^= BITS(4, 3, 2, 1, 0);

    if (BIT(param, 3))
    {
        if (BIT(param, 0))
            val = bitswap8(val, 7, 6, 5, 3, 4, 1, 2, 0);
        else
            val = bitswap8(val, 7, 6, 5, 1, 2, 4, 3, 0);
    }
    else if (BIT(param, 0))
    {
        val = bitswap8(val, 7, 6, 5, 2, 1, 3, 4, 0);
    }

    return val;
}

uint8_t decrypt_type2b(uint8_t val, uint8_t param, unsigned swap)
{
    // only 0x20 possible encryptions for this method - all others have 0x40
    // this happens because BIT(param,2) cancels the other three

    if (swap == 0) val = bitswap8(val, 1, 3, 4, 6, 5, 7, 0, 2);
    if (swap == 1) val = bitswap8(val, 0, 1, 5, 4, 7, 3, 2, 6);
    if (swap == 2) val = bitswap8(val, 3, 5, 4, 1, 6, 2, 0, 7);
    if (swap == 3) val = bitswap8(val, 5, 2, 3, 0, 4, 7, 6, 1);

    if (BIT(val, 7) && BIT(val, 3))
        val ^= BITS(6, 4, 0);

    if (BIT(val, 7)) val ^= BITS(2);
    if (BIT(val, 5)) val ^= BITS(7, 3);
    if (BIT(val, 1)) val ^= BITS(5);
    if (BIT(val, 4)) val ^= BITS(7, 5, 3, 1);

    if (BIT(val, 7) && BIT(val, 5))
        val ^= BITS(4, 0);

    if (BIT(val, 5) && BIT(val, 1))
        val ^= BITS(4, 0);

    if (BIT(val, 6)) val ^= BITS(7, 5);
    if (BIT(val, 3)) val ^= BITS(7, 6, 5, 1);
    if (BIT(val, 2)) val ^= BITS(3, 1);

    val ^= BITS(7, 3, 2, 1);

    if (BIT(param, 3)) val ^= BITS(6, 3, 1);
    if (BIT(param, 2)) val ^= BITS(7, 6, 5, 3, 2, 1); // same as the other three combined
    if (BIT(param, 1)) val ^= BITS(7);
    if (BIT(param, 0)) val ^= BITS(5, 2);

    return val;
}

uint8_t decrypt_type3a(uint8_t val, uint8_t param, unsigned swap)
{
    if (swap == 0) val = bitswap8(val, 5, 3, 1, 7, 0, 2, 6, 4);
    if (swap == 1) val = bitswap8(val, 3, 1, 2, 5, 4, 7, 0, 6);
    if (swap == 2) val = bitswap8(val, 5, 6, 1, 2, 7, 0, 4, 3);
    if (swap == 3) val = bitswap8(val, 5, 6, 7, 0, 4, 2, 1, 3);

    if (BIT(val, 2)) val ^= BITS(7, 5, 4);
    if (BIT(val, 3)) val ^= BITS(0);

    if (BIT(param, 0)) val = bitswap8(val, 7, 2, 5, 4, 3, 1, 0, 6);

    if (BIT(val, 1)) val ^= BITS(6, 0);
    if (BIT(val, 3)) val ^= BITS(4, 2, 1);

    if (BIT(param, 3)) val ^= BITS(4, 3);

    if (BIT(val, 3)) val = bitswap8(val, 5, 6, 7, 4, 3, 2, 1, 0);

    if (BIT(val, 5)) val ^= BITS(2, 1);

    val ^= BITS(6, 5, 4, 3);

    if (BIT(param, 2)) val ^= BITS(7);
    if (BIT(param, 1)) val ^= BITS(4);
    if (BIT(param, 0)) val ^= BITS(0);

    return val;
}

uint8_t decrypt_type3b(uint8_t val, uint8_t param, unsigned swap)
{
    if (swap == 0) val = bitswap8(val, 3, 7, 5, 4, 0, 6, 2, 1);
    if (swap == 1) val = bitswap8(val, 7, 5, 4, 6, 1, 2, 0, 3);
    if (swap == 2) val = bitswap8(val, 7, 4, 3, 0, 5, 1, 6, 2);
    if (swap == 3) val = bitswap8(val, 2, 6, 4, 1, 3, 7, 0, 5);

    if (BIT(val, 2)) val ^= BITS(7);

    if (BIT(val, 7)) val = bitswap8(val, 7, 6, 3, 4, 5, 2, 1, 0);

    if (BIT(param, 3)) val ^= BITS(7);

    if (BIT(val, 4)) val ^= BITS(6);
    if (BIT(val, 1)) val ^= BITS(6, 4, 2);

    if (BIT(val, 7) && BIT(val, 6))
        val ^= BITS(1);

    if (BIT(val, 7)) val ^= BITS(1);

    if (BIT(param, 3)) val ^= BITS(7);
    if (BIT(param, 2)) val ^= BITS(0);

    if (BIT(param, 3)) val = bitswap8(val, 4, 6, 3, 2, 5, 0, 1, 7);

    if (BIT(val, 4)) val ^= BITS(1);
    if (BIT(val, 5)) val ^= BITS(4);
    if (BIT(val, 7)) val ^= BITS(2);

    val ^= BITS(5, 3, 2);

    if (BIT(param, 1)) val ^= BITS(7);
    if (BIT(param, 0)) val ^= BITS(3);

    return val;
}

uint8_t decrypt_internal(uint8_t val, uint8_t key, bool opcode)
{
    unsigned type = 0;
    unsigned swap = 0;
    uint8_t param = 0;

    key ^= 0xff;

    // no encryption
    if (key == 0x00)
        return val;

    type ^= BIT(key, 0) << 0;
    type ^= BIT(key, 2) << 0;
    type ^= BIT(key, 0) << 1;
    type ^= BIT(key, 1) << 1;
    type ^= BIT(key, 2) << 1;
    type ^= BIT(key, 4) << 1;
    type ^= BIT(key, 4) << 2;
    type ^= BIT(key, 5) << 2;

    swap ^= BIT(key, 0) << 0;
    swap ^= BIT(key, 1) << 0;
    swap ^= BIT(key, 2) << 1;
    swap ^= BIT(key, 3) << 1;

    param ^= BIT(key, 0) << 0;
    param ^= BIT(key, 0) << 1;
    param ^= BIT(key, 2) << 1;
    param ^= BIT(key, 3) << 1;
    param ^= BIT(key, 0) << 2;
    param ^= BIT(key, 1) << 2;
    param ^= BIT(key, 6) << 2;
    param ^= BIT(key, 1) << 3;
    param ^= BIT(key, 6) << 3;
    param ^= BIT(key, 7) << 3;

    if (!opcode)
    {
        param ^= BITS(0);
        type ^= BITS(0);
    }

    switch (type)
    {
    default:
    case 0: return decrypt_type0(val, param, swap);
    case 1: return decrypt_type0(val, param, swap);
    case 2: return decrypt_type1a(val, param, swap);
    case 3: return decrypt_type1b(val, param, swap);
    case 4: return decrypt_type2a(val, param, swap);
    case 5: return decrypt_type2b(val, param, swap);
    case 6: return decrypt_type3a(val, param, swap);
    case 7: return decrypt_type3b(val, param, swap);
    }
}

// MAME: offs_t const tbl_num = bitswap<12>(addr,15,14,13,12,11,10,8,6,4,2,1,0);
// 12 args, MSB-first: result bit11 <- addr15 ... result bit0 <- addr0.
uint16_t table_num(uint32_t addr)
{
    return (uint16_t)(BIT(addr, 15) << 11 | BIT(addr, 14) << 10 | BIT(addr, 13) << 9 |
                      BIT(addr, 12) << 8 | BIT(addr, 11) << 7 | BIT(addr, 10) << 6 |
                      BIT(addr, 8) << 5 | BIT(addr, 6) << 4 | BIT(addr, 4) << 3 |
                      BIT(addr, 2) << 2 | BIT(addr, 1) << 1 | BIT(addr, 0));
}

} // namespace

uint8_t decrypt_byte(uint32_t addr, uint8_t val, const uint8_t key[0x2000], bool opcode)
{
    uint16_t tbl = table_num(addr);
    return decrypt_internal(val, key[tbl | (opcode ? 0x0000 : 0x1000)], opcode);
}

void decode(const uint8_t *rom, const uint8_t *key, uint32_t len,
            std::vector<uint8_t> &opcodes, std::vector<uint8_t> &data)
{
    opcodes.resize(len);
    data.resize(len);
    for (uint32_t i = 0; i < len; i++)
    {
        // MAME decode(): unsigned const adr = (i >= 0xc000) ? ((i & 0x3fff) | 0x8000) : i;
        uint32_t adr = (i >= 0xC000) ? ((i & 0x3FFF) | 0x8000) : i;
        uint8_t src = rom[i];
        opcodes[i] = decrypt_byte(adr, src, key, true);
        data[i] = decrypt_byte(adr, src, key, false);
    }
}

} // namespace mc8123
