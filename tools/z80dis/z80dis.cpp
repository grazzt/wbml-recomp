// z80dis — disassemble a range of a staged (decrypted) image using the ported
// MAME-syntax disassembler. Used to diff our disassembly against `mame -debug`
// as strings (PROMPT §3 tooling requirement).
//
// Usage: z80dis <image.bin> <start-hex> [<end-hex>]
//        z80dis <image.bin> --range <start> <count>

#include "../../src/z80/z80dasm.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>
#include <string>

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: z80dis <image.bin> <start> [end]\n");
        return 2;
    }
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) { fprintf(stderr, "z80dis: cannot open %s\n", argv[1]); return 1; }
    std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    uint32_t start = (uint32_t)strtoul(argv[2], nullptr, 16);
    uint32_t end = (argc > 3) ? (uint32_t)strtoul(argv[3], nullptr, 16) : start + 0x40;
    if (end > img.size()) end = img.size();

    for (uint32_t pc = start; pc < end; )
    {
        z80dasm::Result r = z80dasm::disassemble((uint16_t)pc, img.data());
        if (r.len == 0) r.len = 1;
        printf("%04X: %02x", pc, img[pc]);
        for (uint32_t i = 1; i < r.len; i++) printf("-%02x", img[(pc + i) % img.size()]);
        printf("\t%s\n", r.text.c_str());
        pc += r.len;
    }
    return 0;
}
