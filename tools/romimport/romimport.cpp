// romimport — WBML ROM import: verify, decrypt, stage for the recompiler.
//
// Reads the user's MAME-format zip (e.g. wbml.zip), verifies every ROM against the
// pinned manifest (CRC32 + SHA1 from MAME's ROM_START(wbml), mame0264), decrypts the
// MC-8123 main-CPU program ROM exactly as MAME does at load, and writes staged images
// to a gitignored build/ directory. Prints SHA1 of each staged image; the Decrypt gate
// compares the main-CPU opcode image hash against MAME's decrypted memory (hash only).
//
// Usage: romimport <path-to-wbml.zip> [--out DIR]
// Exit code 0 on success; nonzero with a clear message on any mismatch/unknown file.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <openssl/sha.h>
#include <zlib.h>

#include "../../src/runtime/mc8123.h"

// ---------------------------------------------------------------------------
// Pinned manifest: MAME 0.264 ROM_START( wbml ), src/mame/sega/system1.cpp.
// (Hash metadata only; no ROM bytes in this repo.)
// ---------------------------------------------------------------------------
struct RomEntry {
    const char *name;
    uint32_t size;
    uint32_t crc32;
    const char *sha1; // 40 hex chars
};

static const RomEntry kManifest[] = {
    { "epr-11031a.90", 0x8000, 0xbd3349e5, "65cc16e5d3b08429388946df254b8122ad1da339" },
    { "epr-11032.91",  0x8000, 0x9d03bdb2, "7dbab23e7c7972d9b51a0d3d046374720b7d6af5" },
    { "epr-11033.92",  0x8000, 0x7076905c, "562fbd9bd60851f7e4e60b725193395b4f193479" },
    { "317-0043.key",  0x2000, 0xe354abfc, "07b0d3c51301ebb25909234b6220a3ed20dbcc7d" },
    { "epr-11037.126", 0x8000, 0x7a4ee585, "050436106cced5dcbf40a3d94d48202eedddc3ad" },
    { "epr-11034.4",   0x8000, 0x37a2077d, "57f032a98022bf03ff98cb2e563178ba97e4b63c" },
    { "epr-11035.5",   0x8000, 0xcdf2a21b, "db2553866f21e03bd9d668c179be3352adbaf8a6" },
    { "epr-11036.6",   0x8000, 0x644687fa, "d6c5bc95da4fc7e81091dcfe6205b6f47d54af76" },
    { "epr-11028.87",  0x8000, 0xaf0b3972, "413825f66b84c7e45aa1855131482abead8f7f3b" },
    { "epr-11027.86",  0x8000, 0x277d8f1d, "7854673503ed03d276abe971805a11f8c992f6d6" },
    { "epr-11030.89",  0x8000, 0xf05ffc76, "f3dbb518240f86430840c3d4cda04bac79c20f69" },
    { "epr-11029.88",  0x8000, 0xcedc9c61, "dbe5744f9b6f2a406b52b910dd4e133db7bce6b2" },
    { "pr11026.20",    0x0100, 0x27057298, "654be7abb937bb0720263ee6512e31194662effe" },
    { "pr11025.14",    0x0100, 0x41e4d86b, "a86e8bb0a465d01b04410edfbb82eb96f12b909f" },
    { "pr11024.8",     0x0100, 0x08d71954, "df045dbfb3d669e4d42fbdba1e7191cd046f7b47" },
    { "pr5317.37",     0x0100, 0x648350b8, "c7986aa9127ef5b50b845434cb4e81dff9861cd2" },
};

// ---------------------------------------------------------------------------
// Minimal ZIP reader (store + deflate), enough for MAME rom zips.
// ---------------------------------------------------------------------------
namespace zipmini {

struct Entry {
    std::string name;
    uint16_t method; // 0 store, 8 deflate
    uint32_t csize, usize;
    uint32_t offset; // local header offset
    uint32_t crc32;
};

static uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static std::vector<uint8_t> read_file(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool read(const std::string &path, std::vector<uint8_t> &zout, std::map<std::string, Entry> &out)
{
    std::vector<uint8_t> z = read_file(path);
    if (z.size() < 22) { fprintf(stderr, "romimport: %s too small\n", path.c_str()); return false; }
    int64_t eocd = -1;
    for (int64_t i = (int64_t)z.size() - 22; i >= std::max<int64_t>(0, (int64_t)z.size() - 65557); i--)
        if (rd32(&z[i]) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { fprintf(stderr, "romimport: no EOCD in %s\n", path.c_str()); return false; }
    uint32_t cd_off = rd32(&z[eocd + 16]);
    uint16_t cd_n = rd16(&z[eocd + 10]);
    uint32_t p = cd_off;
    for (uint16_t i = 0; i < cd_n; i++)
    {
        if (p + 46 > z.size() || rd32(&z[p]) != 0x02014b50) { fprintf(stderr, "romimport: bad central directory\n"); return false; }
        Entry e;
        e.method = rd16(&z[p + 10]);
        e.crc32 = rd32(&z[p + 16]);
        e.csize = rd32(&z[p + 20]);
        e.usize = rd32(&z[p + 24]);
        uint16_t nlen = rd16(&z[p + 28]), elen = rd16(&z[p + 30]), clen = rd16(&z[p + 32]);
        e.offset = rd32(&z[p + 42]);
        e.name.assign((const char *)&z[p + 46], nlen);
        out[e.name] = e;
        p += 46 + nlen + elen + clen;
    }
    zout = std::move(z);
    return true;
}

static bool extract(const std::vector<uint8_t> &z, const Entry &e, std::vector<uint8_t> &out)
{
    uint32_t p = e.offset;
    if (p + 30 > z.size() || rd32(&z[p]) != 0x04034b50) return false;
    uint16_t nlen = rd16(&z[p + 26]), elen = rd16(&z[p + 28]);
    p += 30 + nlen + elen;
    if (p + e.csize > z.size()) return false;
    const uint8_t *data = &z[p];
    out.assign(e.usize, 0);
    if (e.method == 0)
    {
        if (e.csize != e.usize) return false;
        memcpy(out.data(), data, e.usize);
    }
    else if (e.method == 8)
    {
        z_stream s{};
        // zip stores RAW deflate (no zlib header): negative window bits
        if (inflateInit2(&s, -MAX_WBITS) != Z_OK) return false;
        s.next_in = const_cast<Bytef *>(data);
        s.avail_in = e.csize;
        s.next_out = out.data();
        s.avail_out = e.usize;
        int r = inflate(&s, Z_FINISH);
        inflateEnd(&s);
        if (r != Z_STREAM_END) return false;
    }
    else return false;
    return true;
}

} // namespace zipmini

// ---------------------------------------------------------------------------
static std::string sha1_hex(const uint8_t *d, size_t n)
{
    uint8_t h[SHA_DIGEST_LENGTH];
    SHA1(d, n, h);
    static const char *hex = "0123456789abcdef";
    std::string s(SHA_DIGEST_LENGTH * 2, '0');
    for (int i = 0; i < SHA_DIGEST_LENGTH; i++)
    {
        s[2 * i] = hex[h[i] >> 4];
        s[2 * i + 1] = hex[h[i] & 15];
    }
    return s;
}

static uint32_t crc32_of(const std::vector<uint8_t> &d)
{
    // zlib CRC-32 (ISO-HDLC), same as MAME's rom CRCs
    return (uint32_t)crc32(crc32(0L, Z_NULL, 0), d.data(), (uInt)d.size());
}

static bool write_file(const std::string &path, const std::vector<uint8_t> &d)
{
    std::ofstream f(path, std::ios::binary);
    if (!f.good()) return false;
    f.write((const char *)d.data(), d.size());
    return f.good();
}

// ---------------------------------------------------------------------------
int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: romimport <wbml.zip> [--out DIR]\n");
        return 2;
    }
    std::string zippath = argv[1];
    std::string outdir = "build/import";
    for (int i = 2; i < argc - 1; i++)
        if (!strcmp(argv[i], "--out")) outdir = argv[i + 1];

    std::vector<uint8_t> z;
    std::map<std::string, zipmini::Entry> entries;
    if (!zipmini::read(zippath, z, entries)) return 1;

    // verify + load every manifest ROM
    std::map<std::string, std::vector<uint8_t>> blobs;
    int errors = 0;
    for (const RomEntry &m : kManifest)
    {
        auto it = entries.find(m.name);
        if (it == entries.end())
        {
            fprintf(stderr, "romimport: MISSING %s — refusing to continue (unknown revision)\n", m.name);
            errors++;
            continue;
        }
        std::vector<uint8_t> d;
        if (!zipmini::extract(z, it->second, d))
        {
            fprintf(stderr, "romimport: cannot extract %s\n", m.name);
            errors++;
            continue;
        }
        if (d.size() != m.size)
        {
            fprintf(stderr, "romimport: %s size %zu != expected %u\n", m.name, d.size(), m.size);
            errors++;
            continue;
        }
        uint32_t crc = crc32_of(d);
        if (crc != m.crc32)
        {
            fprintf(stderr, "romimport: %s CRC32 %08x != expected %08x — refusing (wrong revision)\n",
                    m.name, crc, m.crc32);
            errors++;
            continue;
        }
        std::string sh = sha1_hex(d.data(), d.size());
        if (sh != m.sha1)
        {
            fprintf(stderr, "romimport: %s SHA1 %s != expected %s — refusing\n", m.name, sh.c_str(), m.sha1);
            errors++;
            continue;
        }
        blobs[m.name] = std::move(d);
        printf("ok   %-16s CRC32 %08x SHA1 %s\n", m.name, crc, sh.c_str());
    }
    if (errors)
    {
        fprintf(stderr, "romimport: %d ROM verification error(s); aborting\n", errors);
        return 1;
    }

    // assemble maincpu image (0x20000) and decrypt (MC-8123, as MAME's decode())
    // NOTE: region offsets 0x08000-0x0FFFF are covered by no ROM_LOAD and are never
    // CPU-mapped (bank0 = 0x0000-0x7FFF, banked = 0x10000+). MAME leaves them 0x00;
    // we match that so the full decrypted image hashes equal to MAME's.
    std::vector<uint8_t> mainrom(0x20000, 0x00);
    auto put = [&](const char *name, uint32_t off) {
        memcpy(&mainrom[off], blobs[name].data(), blobs[name].size());
    };
    put("epr-11031a.90", 0x00000);
    put("epr-11032.91", 0x10000);
    put("epr-11033.92", 0x18000);
    const std::vector<uint8_t> &key = blobs["317-0043.key"];

    std::vector<uint8_t> opcodes, data;
    mc8123::decode(mainrom.data(), key.data(), mainrom.size(), opcodes, data);

    // sanity: the reset vector region should now be valid Z80 code (not 0x00/0xFF soup).
    // Report byte histogram of first 0x100 opcode bytes as a smoke signal only; the real
    // Decrypt gate is the hash comparison against MAME's decrypted memory.
    printf("opcode[0x0000..0x000f]:");
    for (int i = 0; i < 16; i++) printf(" %02x", opcodes[i]);
    printf("\n");

    // stage everything (gitignored build/)
    std::string cmd = "mkdir -p " + outdir;
    if (system(cmd.c_str()) != 0) { fprintf(stderr, "romimport: mkdir failed\n"); return 1; }
    auto stage = [&](const char *fn, const std::vector<uint8_t> &d) {
        std::string p = outdir + "/" + fn;
        if (!write_file(p, d)) { fprintf(stderr, "romimport: cannot write %s\n", p.c_str()); exit(1); }
        printf("staged %-24s %6zu bytes  SHA1 %s\n", fn, d.size(), sha1_hex(d.data(), d.size()).c_str());
    };
    stage("main_opcodes.bin", opcodes); // Decrypt gate: hash vs MAME decrypted memory
    stage("main_data.bin", data);
    stage("main_encrypted.bin", mainrom);
    stage("sound.bin", blobs["epr-11037.126"]);

    auto concat = [&](std::initializer_list<const char*> names, std::vector<uint8_t> &out) {
        out.clear();
        for (const char *n : names) { out.insert(out.end(), blobs[n].begin(), blobs[n].end()); }
    };
    {
        std::vector<uint8_t> t;
        concat({ "epr-11034.4", "epr-11035.5", "epr-11036.6" }, t);
        stage("tiles.bin", t);
        std::vector<uint8_t> s;
        concat({ "epr-11028.87", "epr-11027.86", "epr-11030.89", "epr-11029.88" }, s);
        stage("sprites.bin", s);
        std::vector<uint8_t> c;
        concat({ "pr11026.20", "pr11025.14", "pr11024.8" }, c);
        stage("color_proms.bin", c);
        stage("lookup_proms.bin", blobs["pr5317.37"]);
    }

    printf("romimport: OK\n");
    return 0;
}
