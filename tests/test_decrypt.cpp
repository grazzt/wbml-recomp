// test_decrypt — ROM-gated Decrypt gate (PROMPT §6).
//
// Decrypts the user's wbml.zip main-CPU ROM with the runtime port
// (src/runtime/mc8123.cpp) and with the verbatim MAME oracle
// (tests/mc8123_mame_oracle.hpp, extracted from the pinned mame0264 source),
// and asserts the two are byte-identical for both the opcode and data views.
//
// This is a port-vs-source regression gate: it catches transcription drift in
// the runtime port (e.g. the decrypt_type1b BITS(6,2,1,0) bug, docs/falsified.md F2).
// The oracle itself was validated byte-for-byte against MAME's runtime
// m_banked_decrypted_opcodes dump (capture grade, see PROGRESS.md).
//
// Without ROMs the test SKIPS and reports a skip tally — a skip is not a pass.
//
// Usage: test_decrypt <path-to-wbml.zip>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <fstream>
#include <map>
#include <zlib.h>

#include "runtime/mc8123.h"
#include "mc8123_mame_oracle.hpp"

namespace {
// raw-deflate (zip method 8) into dst
bool inflate_raw(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_len)
{
    z_stream s{};
    if (inflateInit2(&s, -MAX_WBITS) != Z_OK) return false;
    s.next_in = const_cast<Bytef *>(src);
    s.avail_in = src_len;
    s.next_out = dst;
    s.avail_out = dst_len;
    int r = inflate(&s, Z_FINISH);
    inflateEnd(&s);
    return r == Z_STREAM_END;
}
} // namespace

// --- minimal zip reader (same approach as tools/romimport) ---
namespace {
struct Entry { std::string name; uint16_t method; uint32_t csize, usize, offset; };
uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

bool read_zip(const std::string &path, std::vector<uint8_t> &z, std::map<std::string, Entry> &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    z = std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (z.size() < 22) return false;
    int64_t eocd = -1;
    for (int64_t i = (int64_t)z.size() - 22; i >= std::max<int64_t>(0, (int64_t)z.size() - 65557); i--)
        if (rd32(&z[i]) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) return false;
    uint32_t p = rd32(&z[eocd + 16]);
    uint16_t n = rd16(&z[eocd + 10]);
    for (uint16_t i = 0; i < n; i++)
    {
        if (p + 46 > z.size() || rd32(&z[p]) != 0x02014b50) return false;
        Entry e;
        e.method = rd16(&z[p + 10]);
        e.csize = rd32(&z[p + 20]);
        e.usize = rd32(&z[p + 24]);
        uint16_t nlen = rd16(&z[p + 28]), elen = rd16(&z[p + 30]), clen = rd16(&z[p + 32]);
        e.offset = rd32(&z[p + 42]);
        e.name.assign((const char *)&z[p + 46], nlen);
        out[e.name] = e;
        p += 46 + nlen + elen + clen;
    }
    return true;
}
} // namespace

int main(int argc, char **argv)
{
    if (argc < 2 || argv[1][0] == '\0')
    {
        fprintf(stderr, "test_decrypt: SKIP — no ROM zip configured (WBML_ROMS unset); a skip is not a pass\nSKIP_TALLY 1\n");
        return 77;
    }
    std::vector<uint8_t> z;
    std::map<std::string, Entry> entries;
    if (!read_zip(argv[1], z, entries))
    {
        fprintf(stderr, "test_decrypt: SKIP — cannot read %s (missing/unreadable ROM); a skip is not a pass\nSKIP_TALLY 1\n", argv[1]);
        return 77;
    }
    auto get = [&](const char *name) -> std::vector<uint8_t> {
        auto it = entries.find(name);
        if (it == entries.end()) return {};
        std::vector<uint8_t> d;
        // use inflate for deflate too
        uint32_t p = it->second.offset;
        uint16_t nlen = rd16(&z[p + 26]), elen = rd16(&z[p + 28]);
        p += 30 + nlen + elen;
        d.resize(it->second.usize);
        if (it->second.method == 0) { memcpy(d.data(), &z[p], it->second.usize); return d; }
        inflate_raw(&z[p], it->second.csize, d.data(), it->second.usize);
        return d;
    };

    std::vector<uint8_t> rom90 = get("epr-11031a.90");
    std::vector<uint8_t> rom91 = get("epr-11032.91");
    std::vector<uint8_t> rom92 = get("epr-11033.92");
    std::vector<uint8_t> key = get("317-0043.key");
    if (rom90.empty() || rom91.empty() || rom92.empty() || key.empty())
    {
        fprintf(stderr, "test_decrypt: SKIP — ROM members missing from %s (a skip is not a pass)\n", argv[1]);
        fprintf(stderr, "SKIP_TALLY 1\n");
        return 77; // CTest skip code
    }

    std::vector<uint8_t> mainrom(0x20000, 0x00);
    memcpy(&mainrom[0x00000], rom90.data(), rom90.size());
    memcpy(&mainrom[0x10000], rom91.data(), rom91.size());
    memcpy(&mainrom[0x18000], rom92.data(), rom92.size());

    // runtime port
    std::vector<uint8_t> rt_op, rt_data;
    mc8123::decode(mainrom.data(), key.data(), mainrom.size(), rt_op, rt_data);

    // MAME verbatim oracle
    std::vector<uint8_t> or_op(mainrom.size()), or_data(mainrom.size());
    mame_oracle::decode(mainrom.data(), key.data(), mainrom.size(), or_op.data(), or_data.data());

    int diffs_op = 0, diffs_data = 0;
    for (size_t i = 0; i < mainrom.size(); i++)
    {
        if (rt_op[i] != or_op[i]) diffs_op++;
        if (rt_data[i] != or_data[i]) diffs_data++;
    }
    printf("test_decrypt: opcode-view diffs=%d, data-view diffs=%d (over %zu bytes)\n",
           diffs_op, diffs_data, mainrom.size());
    if (diffs_op || diffs_data)
    {
        fprintf(stderr, "test_decrypt: FAIL — runtime port diverges from MAME oracle\n");
        return 1;
    }
    printf("test_decrypt: PASS — runtime port byte-identical to MAME oracle\n");
    return 0;
}
