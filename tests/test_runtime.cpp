// test_runtime — M1 stage 1: the System 1 runtime core + reference interpreter.
//
// ROM-gated: loads the staged decrypt images (build/import/main_opcodes.bin and
// main_data.bin, produced by tools/romimport). Skips (exit 77) if absent.
//
// Verifies:
//   1. opcode/data fetches return the decrypted ROM bytes at the right addresses
//   2. program banking (videomode bits 3-2) selects the right 16K bank
//   3. work/sprite/palette RAM read+write
//   4. the reset vector executes through the bus: DI; LD SP,$A401; JP $07E2
//      (proves interpreter <-> board wiring end to end)

#include "runtime/system1.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <fstream>
#include <string>

static std::vector<uint8_t> load(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

int main(int argc, char **argv)
{
    std::string dir = (argc > 1) ? argv[1] : "build/import";
    auto opcodes = load(dir + "/main_opcodes.bin");
    auto data = load(dir + "/main_data.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        printf("test_runtime: SKIP — no staged images in %s (run tools/romimport first); a skip is not a pass\n", dir.c_str());
        printf("SKIP_TALLY 1\n");
        return 77;
    }

    runtime::System1 s1;
    s1.load_program(data, opcodes);
    s1.reset();

    // 1. opcode/data fetch of bank0 reset vector
    CHECK(s1.opcode_read(0x0000) == opcodes[0x0000], "opcode_read(0) == image[0]");
    CHECK(s1.data_read(0x0000) == data[0x0000], "data_read(0) == image[0]");
    CHECK(s1.opcode_read(0x0004) == opcodes[0x0004], "opcode_read(4)");

    // 2. banking: bank0 vs bank1 at address 0x8000
    s1.prog_bank = 0;
    uint8_t b0 = s1.opcode_read(0x8000);
    CHECK(b0 == opcodes[0x10000], "bank0 0x8000 -> region 0x10000");
    s1.prog_bank = 1;
    uint8_t b1 = s1.opcode_read(0x8000);
    CHECK(b1 == opcodes[0x14000], "bank1 0x8000 -> region 0x14000");
    s1.prog_bank = 3;
    CHECK(s1.opcode_read(0xBFFF) == opcodes[0x1C000 + 0x3FFF], "bank3 0xBFFF -> region 0x1FFFF");
    s1.prog_bank = 0;

    // 3. RAM read/write
    s1.data_write(0xC100, 0xA5);
    CHECK(s1.data_read(0xC100) == 0xA5, "work RAM write/read");
    s1.data_write(0xD010, 0x5C);
    CHECK(s1.data_read(0xD010) == 0x5C, "sprite RAM write/read");
    s1.data_write(0xD820, 0x3B);
    CHECK(s1.data_read(0xD820) == 0x3B, "palette RAM write/read");

    // 4. reset vector through the interpreter (keep the Bus alive — it captures &s1)
    //
    // CRITICAL MC-8123 detail (MAME z80.cpp lines 3484-3485): opcode FETCHES use
    // AS_OPCODES (the opcode-decrypted view) but operand/immediate reads use
    // AS_PROGRAM (the DATA-decrypted view). So for `31 nn lo/hi` the opcode byte
    // comes from main_opcodes.bin but the operand bytes come from main_data.bin.
    z80::Bus bus = s1.make_bus();
    z80::Cpu cpu(&bus);
    s1.reset();
    cpu.reset();

    // expected operand values from the DATA view (operands are data-view reads)
    uint16_t exp_sp = (uint16_t)(data[0x0002] | (data[0x0003] << 8));
    uint16_t exp_jp = (uint16_t)(data[0x0005] | (data[0x0006] << 8));

    cpu.step();               // DI (opcode 0xF3 from opcode view)
    CHECK(cpu.PC.w == 0x0001, "after DI PC=1, got %04X", cpu.PC.w);
    cpu.step();               // LD SP,nn (opcode 0x31; operand from data view)
    CHECK(cpu.SP.w == exp_sp, "LD SP: got %04X expected %04X (data-view operand)", cpu.SP.w, exp_sp);
    CHECK(cpu.PC.w == 0x0004, "after LD SP,nn PC=4, got %04X", cpu.PC.w);
    cpu.step();               // JP nn (opcode 0xC3; target from data view)
    CHECK(cpu.PC.w == exp_jp, "JP: got %04X expected %04X (data-view target)", cpu.PC.w, exp_jp);

    // opcode-view reset bytes: DI, LD SP,nn, JP
    CHECK(opcodes[0x0000] == 0xF3 && opcodes[0x0001] == 0x31 && opcodes[0x0004] == 0xC3,
          "reset vector opcode-view bytes (f3 31 .. c3)");
    // and the data view differs there (proves the two views are distinct)
    CHECK(!(data[0x0002] == opcodes[0x0002] && data[0x0003] == opcodes[0x0003]),
          "data view differs from opcode view at operand bytes");

    if (failures) { printf("test_runtime: %d FAILURE(S)\n", failures); return 1; }
    printf("test_runtime: PASS (memory map, banking, RAM, reset-vector execution)\n");
    return 0;
}
