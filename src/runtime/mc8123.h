// MC-8123 (NEC V30/Z80-with-encryption) decryption, standalone port.
//
// Ported from MAME src/devices/cpu/z80/mc8123.cpp
//   license: BSD-3-Clause
//   copyright-holders: Nicola Salmoria, David Widel
// See THIRD_PARTY.md. The decrypt algorithm and table-folding logic are a faithful port;
// MAME device plumbing is not included.
//
// Used by the ROM importer to reproduce MAME's load-time decryption exactly:
//   - opcodes: decrypt(adr, src, /*opcode=*/true)
//   - data:    decrypt(adr, src, /*opcode=*/false), applied in place
// where adr = (i >= 0xC000) ? ((i & 0x3FFF) | 0x8000) : i   (see mc8123 decode()).

#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace mc8123 {

// Decrypt a 0x20000 main-CPU ROM image in place, exactly as MAME's mc8123_device::decode()
// does for the *data* view, and also produce the *opcode* view.
//   rom:      0x20000-byte encrypted image (maincpu region: fixed 0x0000-0x7FFF + banks at 0x8000+)
//   key:      0x2000-byte key (317-0043.key)
//   opcodes:  output buffer (>= len bytes), receives decrypted opcode-fetch view
//   data:     output buffer (>= len bytes), receives decrypted data-read view
void decode(const uint8_t *rom, const uint8_t *key, uint32_t len,
            std::vector<uint8_t> &opcodes, std::vector<uint8_t> &data);

// Single-byte entry points (exposed for unit tests).
uint8_t decrypt_byte(uint32_t addr, uint8_t val, const uint8_t key[0x2000], bool opcode);

} // namespace mc8123
