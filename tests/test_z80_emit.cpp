// test_z80_emit — M-recomp runtime gate: the emitted C++ must EXECUTE identically to
// the reference interpreter.
//
// This is the semantic-correctness proof for the recompiler front end. It:
//   1. writes a tiny hand-assembled Z80 procedure: main sets HL/DE/BC, cp $01 (Z=1),
//      call z into a subroutine that does in a,($15)/out ($15),a + two LDI +
//      push af / ld a,$00 / pop af (round-trip: a mis-mapped push/pop AF — e.g. the
//      Z80's nonexistent push/pop SP — clobbers AF or SP and diverges) +
//      ret z (taken; a distinct not-taken fallthrough ld a,$ff makes cond-ret
//      falsifiable); exercises conditional call, I/O, ED block ops, IX and
//      conditional ret in one run;
//   2. runs `z80recomp --emit` to statically recompile it to C++;
//   3. wraps the emitted function in a driver that runs it on a z80::Cpu (stopping at
//      the `ret` via recomp_trap -> longjmp) AND runs the same bytes on the reference
//      interpreter, then diffs the final architectural state;
//   4. compiles that driver against src/z80/z80_core.cpp with the host g++ and runs it.
//
// Falsifiable: any mis-emission (wrong operand, wrong primitive, wrong flag effect)
// makes the recompiled state diverge from the interpreter -> the driver prints FAIL ->
// this gate fails. SKIPs (77) if no host C++ compiler is available.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <fstream>

static bool write_file(const std::string &p, const std::string &c)
{
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f << c;
    return true;
}

int main(int argc, char **argv)
{
    std::string z80recomp = (argc > 1) ? argv[1] : "build/z80recomp";
    std::string srcdir    = (argc > 2) ? argv[2] : "src";
    std::string corecpp   = (argc > 3) ? argv[3] : "src/z80/z80_core.cpp";

    // Need a host C++ compiler to build the emitted code.
    if (std::system("command -v g++ >/dev/null 2>&1") != 0) {
        printf("test_z80_emit: SKIP — no host g++ to compile the emitted code; a skip is not a pass\n");
        return 77;
    }

    const std::string imgp   = "/tmp/test_z80_emit.img";
    const std::string seedsp = "/tmp/test_z80_emit.seeds";
    const std::string cppp   = "/tmp/test_z80_emit.cpp";
    const std::string binp   = "/tmp/test_z80_emit.bin";

    // 1. image: procedure at 0, ret (0xC9) everywhere else.
    std::string img;
    img.resize(0x100, '\xC9');
    const unsigned char prog[] = { 0x3e,0x01,                      // 0000: ld a,$01
                                   0x21,0x00,0x80,                 // 0002: ld hl,$8000 (src)
                                   0x11,0x00,0x90,                 // 0005: ld de,$9000 (dst)
                                   0x01,0x02,0x00,                 // 0008: ld bc,$0002 (count)
                                   0xfe,0x01,                      // 000B: cp $01 (Z=1)
                                   0xcc,0x12,0x00,                 // 000D: call z,$0012 (taken)
                                   0xc9,                           // 0010: ret (main end)
                                   0xc9,                           // 0011: filler
                                   0xdb,0x15,                      // 0012: in a,($15) (sub)
                                   0xd3,0x15,                      // 0014: out ($15),a
                                   0xed,0xa0,                      // 0016: ldi (ED A0)
                                   0xed,0xa0,                      // 0018: ldi (0x18=RST boundary)
                                   0xdd,0x21,0x34,0x12,            // 001A: ld ix,$1234
                                   0xdd,0x23,                      // 001E: inc ix
                                   0xf5,                           // 0020: push af (0x20=RST boundary)
                                   0x3e,0x00,                      // 0021: ld a,$00 (clobber A)
                                   0xf1,                           // 0023: pop af (restores A)
                                   0xc8,                           // 0024: ret z (taken)
                                   0x3e,0xff,                      // 0025: ld a,$ff (not-taken)
                                   0xc9 };                         // 0027: ret
    for (int i = 0; i < 40; i++) img[i] = (char)prog[i];
    if (!write_file(imgp, img)) { printf("test_z80_emit: FAIL — cannot write %s\n", imgp.c_str()); return 1; }
    write_file(seedsp, "0:0000 reset\n");

    // 2. recompile to C++.
    std::string emitcmd = z80recomp + " --emit " + imgp + " " + imgp + " " + seedsp + " 2>/dev/null";
    FILE *pp = popen(emitcmd.c_str(), "r");
    if (!pp) { printf("test_z80_emit: FAIL — popen failed\n"); return 1; }
    std::string emitted;
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, pp)) > 0) emitted.append(buf, n);
    pclose(pp);
    if (emitted.find("wbml_recompiled") == std::string::npos) {
        printf("test_z80_emit: FAIL — emitted code empty/malformed\n"); return 1;
    }

    // 3. driver: run recompiled vs interpreter, diff final state.
    std::string drv;
    drv += "#include \"z80/z80_core.h\"\n";
    drv += "#include <csetjmp>\n#include <cstdio>\n#include <vector>\n";
    drv += "using namespace z80;\n";
    drv += "static jmp_buf g_done;\n";
    drv += "void recomp_trap(unsigned) { longjmp(g_done, 1); }\n";
    // PROMPT rule 2: a dispatch to an address with no recompiled code is a hard
    // error. Platform-provided; in this gate it is never reached (the hand-assembled
    // program is fully decoded), but the emitted dispatch references it, so define it.
    drv += "void recomp_hard_error(unsigned, unsigned) { longjmp(g_done, 1); }\n";
    drv += emitted;   // defines wbml_recompiled (anonymous namespace)
    drv += "static std::vector<u8> g_mem(0x10000, 0xC9);\n";
    drv += "int main() {\n";
    drv += "    u8 prog[] = {0x3e,0x01,0x21,0x00,0x80,0x11,0x00,0x90,0x01,0x02,0x00,0xfe,0x01,0xcc,0x12,0x00,0xc9,0xc9,0xdb,0x15,0xd3,0x15,0xed,0xa0,0xed,0xa0,0xdd,0x21,0x34,0x12,0xdd,0x23,0xf5,0x3e,0x00,0xf1,0xc8,0x3e,0xff,0xc9};\n";
    drv += "    for (int i=0;i<40;i++) g_mem[i]=prog[i];\n";
    drv += "    Bus bus;\n";
    drv += "    bus.data_read=[&](u16 a){return g_mem[a];};\n";
    drv += "    bus.data_write=[&](u16 a,u8 v){g_mem[a]=v;};\n";
    drv += "    bus.opcode_read=[&](u16 a){return g_mem[a];};\n";
    drv += "    bus.io_read=[&](u16 p){(void)p; return 0xAB;};\n";
    drv += "    bus.io_write=[&](u16 p,u8 v){(void)p;(void)v;};\n";
    drv += "    Cpu cpu(&bus); cpu.reset();\n";
    drv += "    Cpu cpu2(&bus); cpu2.reset();\n";
    drv += "    { Pair s; s.w = 0x0050; cpu.push16(s); cpu2.push16(s); } // sentinel return addr\n";
    drv += "    if (setjmp(g_done)==0) wbml_recompiled(cpu);\n";
    drv += "    u16 rHL=cpu.HL.w, rDE=cpu.DE.w, rAF=cpu.AF.w, rSP=cpu.SP.w, rBC=cpu.BC.w, rIX=cpu.IX.w;\n";
    drv += "    unsigned long long rTS=cpu.m_tstates; u8 rR=cpu.R, rQ=cpu.Q; u16 rPC=cpu.PC.w;\n";
    drv += "    int guard=0; while (cpu2.PC.w != 0x0050 && guard++ < 1000) cpu2.step();\n";
    drv += "    bool ok = (rHL==cpu2.HL.w && rDE==cpu2.DE.w && rAF==cpu2.AF.w && rSP==cpu2.SP.w && rBC==cpu2.BC.w && rIX==cpu2.IX.w\n";
    drv += "            && rTS==cpu2.m_tstates && rR==cpu2.R && rQ==cpu2.Q && rPC==cpu2.PC.w);\n";
    drv += "    printf(\"RECOMP HL=%04X DE=%04X BC=%04X IX=%04X AF=%04X SP=%04X T=%llu R=%02X Q=%02X PC=%04X | INTERP HL=%04X DE=%04X BC=%04X IX=%04X AF=%04X SP=%04X T=%llu R=%02X Q=%02X PC=%04X -> %s\\n\",\n";
    drv += "           rHL,rDE,rBC,rIX,rAF,rSP,rTS,rR,rQ,rPC, cpu2.HL.w,cpu2.DE.w,cpu2.BC.w,cpu2.IX.w,cpu2.AF.w,cpu2.SP.w,cpu2.m_tstates,cpu2.R,cpu2.Q,cpu2.PC.w, ok?\"PASS\":\"FAIL\");\n";
    drv += "    return ok?0:1;\n}\n";
    if (!write_file(cppp, drv)) { printf("test_z80_emit: FAIL — cannot write %s\n", cppp.c_str()); return 1; }

    // 4. compile + run.
    std::string flagscpp = srcdir + "/z80/z80_flags.cpp";
    // The driver runs the reference interpreter (cpu2.step()), which lives in the
    // interpreter-loop TU (z80_interp.cpp) after the rule-2 "never linked" split.
    std::string interpcpp = srcdir + "/z80/z80_interp.cpp";
    std::string gppcmd = "g++ -std=c++20 -I" + srcdir + " " + cppp + " " + corecpp + " " + flagscpp + " " + interpcpp + " -o " + binp + " 2>/tmp/test_z80_emit.cc.err";
    int crc = std::system(gppcmd.c_str());
    if (crc != 0) {
        printf("test_z80_emit: FAIL — emitted code failed to compile (g++ exit %d):\n", crc);
        std::ifstream e("/tmp/test_z80_emit.cc.err"); std::string l;
        int c = 0; while (std::getline(e, l) && c++ < 12) printf("  %s\n", l.c_str());
        return 1;
    }
    int rrc = std::system((binp + " 2>&1").c_str());
    if (rrc != 0) { printf("test_z80_emit: FAIL — recompiled state diverged from interpreter\n"); return 1; }
    printf("test_z80_emit: PASS — emitted C++ executes identically to the interpreter (cond call + in/out + LDI + IX + push/pop af + cond ret)\n");
    return 0;
}