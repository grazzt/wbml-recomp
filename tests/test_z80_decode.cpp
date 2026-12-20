// test_z80_decode — falsifiable gate for the Z80 static-recompiler decoder.
//
// Verifies instruction LENGTH and control-flow (kind + target) for hand-verified
// vectors covering the decoder's main paths: the System 1 reset vector, 16-bit
// loads, JP/CALL/RET/JR, RST, the IX/IY prefix (incl. the DD CB <disp> <op>
// displacement-before-opcode encoding), CB SET/RES/BIT, ED block ops, and the
// 0x00-0x3F column group (add hl,rr / inc rr / ld r,n). A mis-decode (wrong
// length -> CFG misalignment, or wrong target) fails this gate.
//
// No ROM needed: the vectors are hand-assembled. Pure unit test.
#include "z80_decode.h"

#include <cstdio>
#include <vector>
#include <string>

using namespace z80recomp;

static int g_fail = 0;
static int g_check = 0;

static void expect(bool cond, const std::string &what)
{
    g_check++;
    if (!cond) { g_fail++; printf("FAIL: %s\n", what.c_str()); }
}

// Decode `bytes` (as a flat image at 0) and check length + optional ctrl/target.
static void check(const std::vector<u8> &bytes, int exp_len, CtrlKind exp_ctrl,
                  u16 exp_target, const std::string &name)
{
    // pad so operand bytes past the vector read as zero, not out-of-bounds
    std::vector<u8> img = bytes;
    img.resize(std::max(img.size(), (size_t)exp_len + 4), 0);
    Insn in;
    int len = decode(img.data(), img.data(), 0, in);
    char buf[160];
    snprintf(buf, sizeof buf, "%s: len got %d want %d", name.c_str(), len, exp_len);
    expect(len == exp_len, buf);
    if (exp_ctrl != CTRL_NONE) {
        snprintf(buf, sizeof buf, "%s: ctrl got %d want %d", name.c_str(), (int)in.ctrl, (int)exp_ctrl);
        expect(in.ctrl == exp_ctrl, buf);
    }
    if (exp_ctrl == CTRL_JP || exp_ctrl == CTRL_CALL || exp_ctrl == CTRL_JR) {
        snprintf(buf, sizeof buf, "%s: target got %04X want %04X", name.c_str(), in.target, exp_target);
        expect(in.target == exp_target, buf);
    }
}

int main()
{
    // --- System 1 reset vector (sound CPU): di / ld sp,$8400 / jp $0097 ---
    check({0xF3},             1, CTRL_NONE, 0,      "di");
    check({0x31,0x00,0x84},   3, CTRL_NONE, 0,      "ld sp,$8400");
    check({0xC3,0x97,0x00},   3, CTRL_JP,   0x0097, "jp $0097");

    // --- 16-bit loads / arithmetic (0x00-0x3F column group) ---
    check({0x01,0x34,0x12},   3, CTRL_NONE, 0,      "ld bc,$1234");
    check({0x11,0x00,0x80},   3, CTRL_NONE, 0,      "ld de,$8000");
    check({0x21,0x40,0x80},   3, CTRL_NONE, 0,      "ld hl,$8040");
    check({0x09},             1, CTRL_NONE, 0,      "add hl,bc");
    check({0x19},             1, CTRL_NONE, 0,      "add hl,de");
    check({0x39},             1, CTRL_NONE, 0,      "add hl,sp");
    check({0x03},             1, CTRL_NONE, 0,      "inc bc");
    check({0x33},             1, CTRL_NONE, 0,      "inc sp");
    check({0x0B},             1, CTRL_NONE, 0,      "dec bc");
    check({0x3E,0x01},        2, CTRL_NONE, 0,      "ld a,$01");
    check({0x06,0x05},        2, CTRL_NONE, 0,      "ld b,$05");
    check({0x36,0xAB},        2, CTRL_NONE, 0,      "ld (hl),$AB");

    // --- control flow ---
    check({0xCD,0x34,0x03},   3, CTRL_CALL, 0x0334, "call $0334");
    check({0xC9},             1, CTRL_RET,  0,      "ret");
    check({0xC0},             1, CTRL_RET,  0,      "ret nz");
    check({0x18,0xFE},        2, CTRL_JR,   0x0000, "jr $0000 (rel -2)"); // 0+2+(-2)=0
    check({0x10,0x02},        2, CTRL_JR,   0x0004, "djnz $0004");        // 0+2+2=4
    check({0xE9},             1, CTRL_JP,   0,      "jp (hl)");
    check({0xC7},             1, CTRL_RST,  0x00,   "rst $00");
    check({0x38,0x06},        1+1, CTRL_JR, 0x0008, "jr c $0008");        // 0+2+6=8 (len checked as 2)

    // --- CB group ---
    check({0xCB,0xC6},        2, CTRL_NONE, 0,      "set 0,(hl)");
    check({0xCB,0x46},        2, CTRL_NONE, 0,      "bit 0,(hl)");
    check({0xCB,0x86},        2, CTRL_NONE, 0,      "res 0,(hl)");
    check({0xCB,0x7E},        2, CTRL_NONE, 0,      "bit 7,(hl)"); // wait 0x7E is bit7,(hl)? 0x7E=0111_1110 -> bit7, reg 6 (hl)

    // --- ED block ops ---
    check({0xED,0xB0},        2, CTRL_NONE, 0,      "ldir");
    check({0xED,0x56},        2, CTRL_NONE, 0,      "im 0");
    check({0xED,0x57},        2, CTRL_NONE, 0,      "im 1");

    // --- IX/IY prefix ---
    check({0xDD,0x21,0x80,0x80}, 4, CTRL_NONE, 0,   "ld ix,$8080");
    check({0xDD,0xCB,0x00,0x7E}, 4, CTRL_NONE, 0,   "bit 7,(ix+0)");
    check({0xDD,0xCB,0x00,0xC6}, 4, CTRL_NONE, 0,   "set 0,(ix+0)");
    check({0xFD,0x21,0x80,0x80}, 4, CTRL_NONE, 0,   "ld iy,$8080");
    check({0xDD,0x35,0x14},       3, CTRL_NONE, 0,  "dec (ix+20)");
    check({0xDD,0x09},            2, CTRL_NONE, 0,  "add ix,bc");

    // --- DD/FD (ix+d)/(iy+d) LD/ALU/push-pop forms. The emitter DELEGATES these
    // to the runtime exec_prefix (recomp_prefix_ix/iy), so the gate's job is the
    // LENGTH that keeps the CFG aligned (a wrong length misaligns every following
    // instruction). Falsifiable: the generic-handler bug (re-decode at addr+2,
    // no displacement) made these 2 or wrong-length; these vectors pin them down. ---
    check({0xDD,0x7E,0x92},       3, CTRL_NONE, 0,  "ld a,(ix+$92)");
    check({0xDD,0x46,0x05},       3, CTRL_NONE, 0,  "ld b,(ix+5)");
    check({0xDD,0x77,0x00},       3, CTRL_NONE, 0,  "ld (ix+0),a");
    check({0xDD,0x66,0x00},       3, CTRL_NONE, 0,  "ld h,(ix+0)");
    check({0xDD,0x86,0x10},       3, CTRL_NONE, 0,  "add a,(ix+$10)");
    check({0xDD,0xB6,0x20},       3, CTRL_NONE, 0,  "or a,(ix+$20)");
    check({0xDD,0xE1},            2, CTRL_NONE, 0,  "pop ix");
    check({0xDD,0xE5},            2, CTRL_NONE, 0,  "push ix");
    check({0xDD,0x26,0x05},       3, CTRL_NONE, 0,  "ld ixh,$05");
    check({0xDD,0x34,0x14},       3, CTRL_NONE, 0,  "inc (ix+$14)");
    check({0xDD,0x36,0x14,0xAB},  4, CTRL_NONE, 0,  "ld (ix+$14),$AB");
    check({0xFD,0x7E,0x92},       3, CTRL_NONE, 0,  "ld a,(iy+$92)");
    check({0xFD,0x70,0x01},       3, CTRL_NONE, 0,  "ld (iy+1),b");
    check({0xDD,0x44},            2, CTRL_NONE, 0,  "ld b,ixh (no disp)");

    // --- plain 8-bit ---
    check({0x7E},             1, CTRL_NONE, 0,      "ld a,(hl)");
    check({0x77},             1, CTRL_NONE, 0,      "ld (hl),a");

    // --- push/pop register pairs. NOTE: the rr field encodes bc/de/hl/AF —
    // the Z80 has NO push/pop sp (0xF5/0xF1 are push/pop AF; the core implements
    // them as AF = push16(AF)/pop16()). A decoder mapping field 3 to SP mis-emits
    // `push sp`/`pop sp` and diverges at runtime (caught by test_z80_emit and by
    // the frame-80 work-RAM divergence in the full-game parity run). ---
    {
        struct { std::vector<u8> b; const char *txt; } pp[] = {
            {{0xC5}, "push bc"}, {{0xD5}, "push de"}, {{0xE5}, "push hl"}, {{0xF5}, "push af"},
            {{0xC1}, "pop bc"},  {{0xD1}, "pop de"},  {{0xE1}, "pop hl"},  {{0xF1}, "pop af"},
        };
        for (auto &v : pp) {
            std::vector<u8> img = v.b; img.resize(8, 0xC9);
            Insn in; decode(img.data(), img.data(), 0, in);
            expect(in.disasm == v.txt, std::string("push/pop disasm: got '") + in.disasm + "' want '" + v.txt + "'");
        }
        // and the contrast: field 3 IS sp for ld/inc/dec/add-hl (only push/pop use AF)
        check({0x31,0x00,0xC0},   3, CTRL_NONE, 0,  "ld sp,$C000");
        check({0x33},             1, CTRL_NONE, 0,  "inc sp");
        check({0x39},             1, CTRL_NONE, 0,  "add hl,sp");
    }

    // --- ED BC-pair block (the formerly "confused" ED 0x40-0x4F region). The game
    // executes ED 43 (ld (nn),bc) at frame 642 of the full-game parity run; before
    // this fix it mis-decoded as an IX/IY form (wrong immediate offset too) and
    // trapped. These mirror the verified DE/HL/SP siblings (ED 53/5B etc.). The
    // 16-bit immediate sits at offset 2-3 (ED + op2 prefix), read from the data
    // view; in this flat test image op==da so the bytes are the immediate. ---
    {
        struct { std::vector<u8> b; int len; const char *txt; } ed[] = {
            {{0xED,0x42},          2, "sbc hl,bc"},
            {{0xED,0x43,0x34,0x12},4, "ld ($1234),bc"},
            {{0xED,0x4A},          2, "adc hl,bc"},
            {{0xED,0x4B,0x34,0x12},4, "ld bc,($1234)"},
            // contrast: the DE sibling was already correct
            {{0xED,0x53,0x34,0x12},4, "ld ($1234),de"},
            {{0xED,0x5B,0x34,0x12},4, "ld de,($1234)"},
        };
        for (auto &v : ed) {
            std::vector<u8> img = v.b; img.resize(8, 0xC9);
            Insn in; int len = decode(img.data(), img.data(), 0, in);
            expect(len == v.len, std::string("ED len: got ") + std::to_string(len) + " want " + std::to_string(v.len) + " (" + v.txt + ")");
            expect(in.disasm == v.txt, std::string("ED disasm: got '") + in.disasm + "' want '" + v.txt + "'");
        }
    }

    if (g_fail) {
        printf("test_z80_decode: FAIL — %d/%d checks failed\n", g_fail, g_check);
        return 1;
    }
    printf("test_z80_decode: PASS — %d/%d decode checks (length + control-flow + target)\n",
           g_check - g_fail, g_check);
    return 0;
}