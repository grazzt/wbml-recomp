#!/usr/bin/env python3
"""Dual-view Z80 disassembler for System 1 MC-8123 ROMs.

Usage: z80dis2.py <opcodes.bin> <data.bin> <start_hex> <end_hex>

Instruction bytes are fetched from the opcode view; immediate/operand bytes
(and displacement bytes) from the data view — matching MAME's split
address_map (data) / address_map_opcodes (fetch) routing.
"""
import sys

# opcode -> (mnemonic, operand spec)  spec: None | 'w' | 'b' | 'r' | 'd'
BASE = {}
def _m(t):
    for i, s in enumerate(t):
        BASE[0x00 + i * 8 + 0] = s[0] if len(s) > 0 else None
# build tables compactly
regs8 = "bcdehl"
regs16 = ["bc", "de", "hl", "sp"]

for r in range(8):
    BASE[0x40 + r] = f"ld {['b','c','d','e','h','l','(hl)','a'][r]},A"  # placeholder, overwritten below

names_r = ["b", "c", "d", "e", "h", "l", "(hl)", "a"]
for src in range(8):
    for dst in range(8):
        if src == 6 and dst != 7:
            mn = f"ld {names_r[dst]},({names_r[src][1:-1]})" if False else None
# simpler: hard-code the ld matrix
LD = [
 "ld b,b","ld b,c","ld b,d","ld b,e","ld b,h","ld b,l","ld b,(hl)","ld b,a",
 "ld c,b","ld c,c","ld c,d","ld c,e","ld c,h","ld c,l","ld c,(hl)","ld c,a",
 "ld d,b","ld d,c","ld d,d","ld d,e","ld d,h","ld d,l","ld d,(hl)","ld d,a",
 "ld e,b","ld e,c","ld e,d","ld e,e","ld e,h","ld e,l","ld e,(hl)","ld e,a",
 "ld h,b","ld h,c","ld h,d","ld h,e","ld h,h","ld h,l","ld h,(hl)","ld h,a",
 "ld l,b","ld l,c","ld l,d","ld l,e","ld l,h","ld l,l","ld l,(hl)","ld l,a",
 "ld (hl),b","ld (hl),c","ld (hl),d","ld (hl),e","ld (hl),h","ld (hl),l","halt","ld (hl),a",
 "ld a,b","ld a,c","ld a,d","ld a,e","ld a,h","ld a,l","ld a,(hl)","ld a,a",
]
for i, s in enumerate(LD):
    BASE[0x40 + i] = (s, None)

ALU = ["add","adc","sub","sbc","and","xor","or","cp"]
for op_i, opname in enumerate(ALU):
    for r in range(8):
        BASE[0x80 + op_i * 8 + r] = (f"{opname} a,{names_r[r]}", None)

CTRL = {
 0x00:("nop",None),0x01:("ld bc,#$w","w"),0x02:("ld (bc),a",None),0x03:("inc bc",None),
 0x04:("inc b",None),0x05:("dec b",None),0x06:("ld b,#$b","b"),0x07:("rlca",None),
 0x08:("ex af,af'",None),0x09:("add hl,bc",None),0x0a:("ld a,(bc)",None),0x0b:("dec bc",None),
 0x0c:("inc c",None),0x0d:("dec c",None),0x0e:("ld c,#$b","b"),0x0f:("rrca",None),
 0x10:("djnz $r","r"),0x11:("ld de,#$w","w"),0x12:("ld (de),a",None),0x13:("inc de",None),
 0x14:("inc d",None),0x15:("dec d",None),0x16:("ld d,#$b","b"),0x17:("rla",None),
 0x18:("jr $r","r"),0x19:("add hl,de",None),0x1a:("ld a,(de)",None),0x1b:("dec de",None),
 0x1c:("inc e",None),0x1d:("dec e",None),0x1e:("ld e,#$b","b"),0x1f:("rra",None),
 0x20:("jr nz,$r","r"),0x21:("ld hl,#$w","w"),0x22:("ld (#$w),hl","w"),0x23:("inc hl",None),
 0x24:("inc h",None),0x25:("dec h",None),0x26:("ld h,#$b","b"),0x27:("daa",None),
 0x28:("jr z,$r","r"),0x29:("add hl,hl",None),0x2a:("ld hl,(#$w)","w"),0x2b:("dec hl",None),
 0x2c:("inc l",None),0x2d:("dec l",None),0x2e:("ld l,#$b","b"),0x2f:("cpl",None),
 0x30:("jr nc,$r","r"),0x31:("ld sp,#$w","w"),0x32:("ld (#$w),a","w"),0x33:("inc sp",None),
 0x34:("inc (hl)",None),0x35:("dec (hl)",None),0x36:("ld (hl),#$b","b"),0x37:("scf",None),
 0x38:("jr c,$r","r"),0x39:("add hl,sp",None),0x3a:("ld a,(#$w)","w"),0x3b:("dec sp",None),
 0x3c:("inc a",None),0x3d:("dec a",None),0x3e:("ld a,#$b","b"),0x3f:("ccf",None),
 0xc0:("ret nz",None),0xc1:("pop bc",None),0xc2:("jp nz,#$w","w"),0xc3:("jp #$w","w"),
 0xc4:("call nz,#$w","w"),0xc5:("push bc",None),0xc6:("add a,#$b","b"),0xc7:("rst 00h",None),
 0xc8:("ret z",None),0xc9:("ret",None),0xca:("jp z,#$w","w"),0xcb:("cb",None),
 0xcc:("call z,#$w","w"),0xcd:("call #$w","w"),0xce:("adc a,#$b","b"),0xcf:("rst 08h",None),
 0xd0:("ret nc",None),0xd1:("pop de",None),0xd2:("jp nc,#$w","w"),0xd3:("out (#$b),a","b"),
 0xd4:("call nc,#$w","w"),0xd5:("push de",None),0xd6:("sub #$b","b"),0xd7:("rst 10h",None),
 0xd8:("ret c",None),0xd9:("exx",None),0xda:("jp c,#$w","w"),0xdb:("in a,(#$b)","b"),
 0xdc:("call c,#$w","w"),0xdd:("dd",None),0xde:("sbc a,#$b","b"),0xdf:("rst 18h",None),
 0xe0:("ret po",None),0xe1:("pop hl",None),0xe2:("jp po,#$w","w"),0xe3:("ex (sp),hl",None),
 0xe4:("call po,#$w","w"),0xe5:("push hl",None),0xe6:("and #$b","b"),0xe7:("rst 20h",None),
 0xe8:("ret pe",None),0xe9:("jp (hl)",None),0xea:("jp pe,#$w","w"),0xeb:("ex de,hl",None),
 0xec:("call pe,#$w","w"),0xed:("ed",None),0xee:("xor #$b","b"),0xef:("rst 28h",None),
 0xf0:("ret p",None),0xf1:("pop af",None),0xf2:("jp p,#$w","w"),0xf3:("di",None),
 0xf4:("call p,#$w","w"),0xf5:("push af",None),0xf6:("or #$b","b"),0xf7:("rst 30h",None),
 0xf8:("ld sp,hl",None),0xf9:("ld sp,hl",None),0xfa:("jp m,#$w","w"),0xfb:("ei",None),
 0xfc:("call m,#$w","w"),0xfd:("fd",None),0xfe:("cp #$b","b"),0xff:("rst 38h",None),
}
BASE.update(CTRL)

CB_ROT = ["rlc","rrc","rl","rr","sla","sra","sli","srl"]
ED = {
 0x40:"in b,(c)",0x41:"out (c),b",0x42:"sbc hl,bc",0x43:"ld (#$w),bc",0x44:"neg",0x45:"retn",
 0x46:"rrd",0x47:"ldi",0x48:"cpi",0x49:"ini",0x4a:"outi",0x4b:"ldd",0x4c:"cpd",0x4d:"ind",
 0x4e:"otdr",0x4f:"rld",0x50:"ld (#$w),de",0x51:"ld de,(#$w)",0x52:"ld (#$w),sp",
 0x56:"im 0",0x57:"im 1",0x58:"ld (#$w),hl",0x59:"ld hl,(#$w)",0x5a:"ld sp,(#$w)",
 0x5e:"im 2",0x5f:"ld a,i",0x67:"ld a,r",0x6f:"ld r,a",0x77:"ld i,a",
 0xa0:"ldi",0xa1:"cpi",0xa2:"ini",0xa3:"outi",0xa8:"ldd",0xa9:"cpd",0xaa:"ind",0xab:"outd",
 0xb0:"ldir",0xb1:"cpir",0xb2:"inir",0xb3:"otir",0xb8:"lddr",0xb9:"cpdr",0xba:"indd" if False else "ind",0xbb:"otdr",
}
ED_W = {0x43,0x50,0x52,0x58,0x59,0x5a}

def disasm(op, da, start, end):
    pc = start
    while pc < end:
        addr = pc
        b = op[pc]
        raw = lambda n: bytes(op[addr+i] for i in range(n))
        draw = lambda n: bytes(da[addr+i] for i in range(n))
        if b in (0xDD, 0xFD):
            pre = "ix" if b == 0xDD else "iy"
            b2 = da[pc+1] if False else op[pc+1]
            if b2 == 0xCB:
                # DD CB <disp> <cb-op>: displacement FIRST (pc+2), CB opcode SECOND (pc+3)
                # — confirmed by the MAME-verified core's exec_prefix (ea(); arg_read()).
                d = da[pc+2]; b3 = op[pc+3]
                rot = CB_ROT[(b3 >> 3) & 7]; r = names_r[b3 & 7]
                operand = f"({pre}{d:+d})" if (b3 & 7) == 6 else r
                if b3 < 0x40:
                    out = f"{rot} {operand}"
                else:
                    grp = ["bit", "res", "set"][(b3 >> 6) - 1]
                    out = f"{grp} {(b3>>3)&7},{operand}"
                pc += 4
                print(f"{addr:04X}: {raw(4).hex(' '):<12} {out}")
                continue
            # indexed with displacement
            d = da[pc+2]
            nn = da[pc+2] | da[pc+3] << 8
            if b2 == 0x36:
                out = f"ld ({pre}{d:+d}),#${da[pc+3]:02X}"; sz = 4
            elif b2 == 0x21:
                out = f"ld {pre},#${nn:04X}"; sz = 4
            elif b2 == 0x22:
                out = f"ld (${nn:04X}),{pre}"; sz = 4
            elif b2 == 0x2a:
                out = f"ld {pre},(${nn:04X})"; sz = 4
            elif b2 == 0x3a:
                out = f"ld a,(${nn:04X})"; sz = 4
            elif b2 in (0x34, 0x35):
                out = f"{'inc' if b2==0x34 else 'dec'} ({pre}{d:+d})"; sz = 3
            elif b2 in (0x23, 0x2b):
                out = f"{'inc' if b2==0x23 else 'dec'} {pre}"; sz = 2
            elif b2 == 0xe1:
                out = f"pop {pre}"; sz = 2
            elif b2 == 0xe3:
                out = f"ex (sp),{pre}"; sz = 2
            elif b2 == 0xe5:
                out = f"push {pre}"; sz = 2
            elif b2 == 0xe9:
                out = f"jp ({pre})"; sz = 2
            elif b2 == 0xf9:
                out = f"ld sp,{pre}"; sz = 2
            elif b2 == 0x09 or b2 == 0x19 or b2 == 0x29 or b2 == 0x39:
                out = f"add {pre},{['bc','de','hl','sp'][b2-9]}"; sz = 2
            else:
                mn, spec = BASE.get(b2, (f"?{b2:02X}", None))
                if spec is None and "(hl)" in mn:
                    mn = mn.replace("(hl)", f"({pre}{d:+d})")
                    sz = 3
                elif spec == "b" and "(hl)" not in mn:
                    mn = mn.replace("#$b", f"#{da[pc+1]:02X}"); sz = 2
                else:
                    sz = 2 if mn != "nop" else 1
                out = mn
            pc += sz
            print(f"{addr:04X}: {raw(sz).hex(' '):<12} {out}")
            continue
        if b == 0xCB:
            b2 = op[pc+1]
            rot = CB_ROT[(b2 >> 3) & 7]; r = names_r[b2 & 7]
            operand = "(hl)" if (b2 & 7) == 6 else r
            if b2 < 0x40:
                out = f"{rot} {operand}"
            else:
                grp = ["bit", "res", "set"][(b2 >> 6) - 1]
                out = f"{grp} {(b2>>3)&7},{operand}"
            pc += 2
            print(f"{addr:04X}: {raw(2).hex(' '):<12} {out}")
            continue
        if b == 0xED:
            b2 = op[pc+1]
            out = ED.get(b2, f"ed {b2:02X}")
            if b2 in ED_W:
                nn = da[pc+2] | da[pc+3] << 8
                out = out.replace("#$w", f"${nn:04X}")
                pc += 4
            else:
                pc += 2
            print(f"{addr:04X}: {raw(4 if b2 in ED_W else 2).hex(' '):<12} {out}")
            continue
        if isinstance(b, tuple):
            pass
        entry = BASE.get(b)
        if entry is None:
            pc += 1
            print(f"{addr:04X}: {raw(1).hex(' '):<12} ?{b:02X}")
            continue
        mn, spec = entry
        if spec is None:
            sz = 1
        elif spec == "w":
            nn = da[pc+1] | da[pc+2] << 8
            mn = mn.replace("#$w", f"${nn:04X}"); sz = 3
        elif spec == "b":
            mn = mn.replace("#$b", f"${da[pc+1]:02X}"); sz = 2
        elif spec == "r":
            r = da[pc+1]; r = r - 256 if r > 127 else r
            mn = mn.replace("$r", f"${(pc+2+r)&0xFFFF:04X}"); sz = 2
        pc += sz
        print(f"{addr:04X}: {raw(sz).hex(' '):<12} {mn}")

if __name__ == "__main__":
    op = open(sys.argv[1], 'rb').read()
    da = open(sys.argv[2], 'rb').read()
    disasm(op, da, int(sys.argv[3], 16), int(sys.argv[4], 16))
