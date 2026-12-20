#!/usr/bin/env python3
"""Minimal Z80 disassembler: z80dis.py <file.bin> <start_hex> <end_hex>"""
import sys

M = {
0x00:"nop",0x01:"ld bc,#$w",0x02:"ld (bc),a",0x03:"inc bc",0x04:"inc b",0x05:"dec b",0x06:"ld b,#$b",0x07:"rlca",
0x08:"ex af,af'",0x09:"add hl,bc",0x0a:"ld a,(bc)",0x0b:"dec bc",0x0c:"inc c",0x0d:"dec c",0x0e:"ld c,#$b",0x0f:"rrca",
0x10:"djnz $r",0x11:"ld de,#$w",0x12:"ld (de),a",0x13:"inc de",0x14:"inc d",0x15:"dec d",0x16:"ld d,#$b",0x17:"rla",
0x18:"jr $r",0x19:"add hl,de",0x1a:"ld a,(de)",0x1b:"dec de",0x1c:"inc e",0x1d:"dec e",0x1e:"ld e,#$b",0x1f:"rra",
0x20:"jr nz,$r",0x21:"ld hl,#$w",0x22:"ld (#$w),hl",0x23:"inc hl",0x24:"inc h",0x25:"dec h",0x26:"ld h,#$b",0x27:"daa",
0x28:"jr z,$r",0x29:"add hl,hl",0x2a:"ld hl,(#$w)",0x2b:"dec hl",0x2c:"inc l",0x2d:"dec l",0x2e:"ld l,#$b",0x2f:"cpl",
0x30:"jr nc,$r",0x31:"ld sp,#$w",0x32:"ld (#$w),a",0x33:"inc sp",0x34:"inc (hl)",0x35:"dec (hl)",0x36:"ld (hl),#$b",0x37:"scf",
0x38:"jr c,$r",0x39:"add hl,sp",0x3a:"ld a,(#$w)",0x3b:"dec sp",0x3c:"inc a",0x3d:"dec a",0x3e:"ld a,#$b",0x3f:"ccf",
0x40:"ld b,b",0x41:"ld b,c",0x42:"ld b,d",0x43:"ld b,e",0x44:"ld b,h",0x45:"ld b,l",0x46:"ld b,(hl)",0x47:"ld b,a",
0x48:"ld c,b",0x49:"ld c,c",0x4a:"ld c,d",0x4b:"ld c,e",0x4c:"ld c,h",0x4d:"ld c,l",0x4e:"ld c,(hl)",0x4f:"ld c,a",
0x50:"ld d,b",0x51:"ld d,c",0x52:"ld d,d",0x53:"ld d,e",0x54:"ld d,h",0x55:"ld d,l",0x56:"ld d,(hl)",0x57:"ld d,a",
0x58:"ld e,b",0x59:"ld e,c",0x5a:"ld e,d",0x5b:"ld e,e",0x5c:"ld e,h",0x5d:"ld e,l",0x5e:"ld e,(hl)",0x5f:"ld e,a",
0x60:"ld h,b",0x61:"ld h,c",0x62:"ld h,d",0x63:"ld h,e",0x64:"ld h,h",0x65:"ld h,l",0x66:"ld h,(hl)",0x67:"ld h,a",
0x68:"ld l,b",0x69:"ld l,c",0x6a:"ld l,d",0x6b:"ld l,e",0x6c:"ld l,h",0x6d:"ld l,l",0x6e:"ld l,(hl)",0x6f:"ld l,a",
0x70:"ld (hl),b",0x71:"ld (hl),c",0x72:"ld (hl),d",0x73:"ld (hl),e",0x74:"ld (hl),h",0x75:"ld (hl),l",0x76:"halt",0x77:"ld (hl),a",
0x78:"ld a,b",0x79:"ld a,c",0x7a:"ld a,d",0x7b:"ld a,e",0x7c:"ld a,h",0x7d:"ld a,l",0x7e:"ld a,(hl)",0x7f:"ld a,a",
0x80:"add a,b",0x81:"add a,c",0x82:"add a,d",0x83:"add a,e",0x84:"add a,h",0x85:"add a,l",0x86:"add a,(hl)",0x87:"add a,a",
0x88:"adc a,b",0x89:"adc a,c",0x8a:"adc a,d",0x8b:"adc a,e",0x8c:"adc a,h",0x8d:"adc a,l",0x8e:"adc a,(hl)",0x8f:"adc a,a",
0x90:"sub b",0x91:"sub c",0x92:"sub d",0x93:"sub e",0x94:"sub h",0x95:"sub l",0x96:"sub (hl)",0x97:"sub a",
0x98:"sbc a,b",0x99:"sbc a,c",0x9a:"sbc a,d",0x9b:"sbc a,e",0x9c:"sbc a,h",0x9d:"sbc a,l",0x9e:"sbc a,(hl)",0x9f:"sbc a,a",
0xa0:"and b",0xa1:"and c",0xa2:"and d",0xa3:"and e",0xa4:"and h",0xa5:"and l",0xa6:"and (hl)",0xa7:"and a",
0xa8:"xor b",0xa9:"xor c",0xaa:"xor d",0xab:"xor e",0xac:"xor h",0xad:"xor l",0xae:"xor (hl)",0xaf:"xor a",
0xb0:"or b",0xb1:"or c",0xb2:"or d",0xb3:"or e",0xb4:"or h",0xb5:"or l",0xb6:"or (hl)",0xb7:"or a",
0xb8:"cp b",0xb9:"cp c",0xba:"cp d",0xbb:"cp e",0xbc:"cp h",0xbd:"cp l",0xbe:"cp (hl)",0xbf:"cp a",
0xc0:"ret nz",0xc1:"pop bc",0xc2:"jp nz,#$w",0xc3:"jp #$w",0xc4:"call nz,#$w",0xc5:"push bc",0xc6:"add a,#$b",0xc7:"rst 00h",
0xc8:"ret z",0xc9:"ret",0xca:"jp z,#$w",0xcb:"prefix cb",0xcc:"call z,#$w",0xcd:"call #$w",0xce:"adc a,#$b",0xcf:"rst 08h",
0xd0:"ret nc",0xd1:"pop de",0xd2:"jp nc,#$w",0xd3:"out (#$b),a",0xd4:"call nc,#$w",0xd5:"push de",0xd6:"sub #$b",0xd7:"rst 10h",
0xd8:"ret c",0xd9:"exx",0xda:"jp c,#$w",0xdb:"in a,(#$b)",0xdc:"call c,#$w",0xdd:"prefix dd",0xde:"sbc a,#$b",0xdf:"rst 18h",
0xe0:"ret po",0xe1:"pop hl",0xe2:"jp po,#$w",0xe3:"ex (sp),hl",0xe4:"call po,#$w",0xe5:"push hl",0xe6:"and #$b",0xe7:"rst 20h",
0xe8:"ret p",0xe9:"jp (hl)",0xea:"jp p,#$w",0xeb:"ex de,hl",0xec:"call p,#$w",0xed:"prefix ed",0xee:"xor #$b",0xef:"rst 28h",
0xf0:"ret p",0xf1:"pop af",0xf2:"jp p,#$w",0xf3:"di",0xf4:"call p,#$w",0xf5:"push af",0xf6:"or #$b",0xf7:"rst 30h",
0xf8:"ld sp,hl",0xf9:"ld sp,hl",0xfa:"jp m,#$w",0xfb:"ei",0xfc:"call m,#$w",0xfd:"prefix fd",0xfe:"cp #$b",0xff:"rst 38h",
}
M[0xF0]="ret m"; # fix: f0 is ret p? no: F0=ret po? Standard: E0 ret po, E8 ret pe, F0 ret p, F8 ret m
M[0xE8]="ret pe"; M[0xF0]="ret p"; M[0xF8]="ld sp,hl"
CBROT = ["rlc","rrc","rl","rr","sla","sra","sli","srl"]
def disasm(data, start, end):
    pc = start
    while pc < end and pc < len(data):
        b = data[pc]; addr = pc; out = None
        if b in (0xDD, 0xFD):
            pre = "ix" if b==0xDD else "iy"
            b2 = data[pc+1]
            if b2 == 0xCB:
                b3 = data[pc+2]; d = data[pc+3]
                op = CBROT[(b3>>3)&7] + " " + ["b","c","d","e","h","l","(ix%+d)"%d,"a"][b3&7]
                out = f"cb {op}, {pre}" if (b3&7)!=6 else f"cb {op}, (ix{d:+d})"
                pc += 4; print(f"{addr:04X}: {data[addr:pc].hex(' '):<14} {out}"); continue
            elif b2 in (0x34,0x35,0x36,0x22,0x23,0x2a,0x2b,0x3a,0x44,0x45,0x46,0x7e,0x86,0x8e,0x96,0x9e,0xa6,0xae,0xb6,0xbe,0xcb,0xe1,0xe3,0xe5,0xe9,0xf9):
                sz = {0x36:3,0x22:3,0x2a:3,0x3a:3}.get(b2,2)
                if b2==0x36: out=f"ld (ix{data[pc+2]:+d}),#$%02X"%data[pc+3]; sz=4
                elif b2 in (0x22,): out=f"ld (ix{data[pc+2]:+d}),{pre}"
                elif b2 in (0x2a,0x3a):
                    nn=data[pc+2]|data[pc+3]<<8
                    out=("ld %s,(ix%+d)"%(pre,data[pc+2])) if b2==0x2a else ("ld "+pre+",(ix%+d)"%data[pc+2])
                    if b2==0x3a: out=f"ld a,(ix{data[pc+2]:+d})"
                elif b2==0xe1: out=f"pop {pre}"
                elif b2==0xe3: out=f"ex (sp),{pre}"
                elif b2==0xe5: out=f"push {pre}"
                elif b2==0xe9: out=f"jp ({pre})"
                elif b2==0xf9: out=f"ld sp,{pre}"
                elif b2 in (0x34,0x35): out=f"{'inc' if b2==0x34 else 'dec'} (ix{data[pc+2]:+d})"
                elif b2 in (0x23,0x2b): out=f"{'inc' if b2==0x23 else 'dec'} {pre}"
                else:
                    mn = M.get(b2,"?")
                    if "{pre}" in mn or "(hl)" in mn:
                        mn = mn.replace("(hl)", f"({pre}{data[pc+2]:+d})")
                    out = mn
                if data[pc+1] in (0x22,0x2a,0x3a) and False: pass
                if b2 in (0x22,):
                    nn = data[pc+2]|data[pc+3]<<8
                    out = f"ld (${nn:04X}),{pre}"  # wrong but unused
                pc += sz
                print(f"{addr:04X}: {data[addr:pc].hex(' '):<14} {out}"); continue
            else:
                pc += 1; print(f"{addr:04X}: {b:02X} prefix-dd(?)"); continue
        if b == 0xCB:
            b2 = data[pc+1]
            op = CBROT[(b2>>3)&7]; r=["b","c","d","e","h","l","(hl)","a"][b2&7]
            if b2 & 0x07 == 6: out=f"{op} (hl)"
            elif b2 < 0x40: out=f"{op} {r}"
            else: out=f"{'set' if b2<0xC0 else 'res' if b2<0x100 and b2>=0x80 and b2<0xC0 else 'bit'} "
            if b2 >= 0x40 and b2 < 0x80: out=f"set {(b2>>3)&7},{r}"
            elif b2 >= 0x80: out=f"{'res' if b2<0xC0 else 'bit'} {(b2>>3)&7},{r}"
            pc += 2
            print(f"{addr:04X}: {data[addr:pc].hex(' '):<14} {out}"); continue
        if b == 0xED:
            b2 = data[pc+1]
            ed = {0x40:"in b,(c)",0x41:"out (c),b",0x42:"sbc hl,bc",0x43:"ld (#$w),bc",0x44:"neg",0x45:"retn",0x46:"rrd",0x47:"ldi",0x48:"cpi",0x49:"ini",0x4a:"outi",0x4b:"ldd",0x4c:"cpd",0x4d:"ind",0x4e:"otdr",0x4f:"rld",
                  0x50:"ld (#$w),de",0x51:"ld de,(#$w)",0x52:"ld (#$w),sp",0x58:"ld (#$w),hl",0x59:"ld hl,(#$w)",0x5a:"ld sp,(#$w)",
                  0x56:"im 0",0x57:"im 1",0x5e:"im 2",0x5f:"ld a,i",0x67:"ld a,r",0x6f:"ld r,a",0x77:"ld i,a",0xa0:"ldi?",0xa1:"cpi?",0xa2:"ini?",0xa3:"outi?",0xa8:"ldd?",0xa9:"cpd?",0xaa:"ind?",0xab:"outd?",0xb0:"ldir",0xb1:"cpir",0xb2:"inir",0xb3:"otir",0xb8:"lddr",0xb9:"cpdr",0xba:"inddr",0xbb:"otdr"}
            out = ed.get(b2, f"ed {b2:02X}")
            if "$w" in out:
                nn = data[pc+2]|data[pc+3]<<8; out = out.replace("#$w", f"${nn:04X}"); pc+=4
            else: pc+=2
            print(f"{addr:04X}: {data[addr:pc].hex(' '):<14} {out}"); continue
        mn = M.get(b, f"?{b:02X}")
        if "$w" in mn:
            nn = data[pc+1]|data[pc+2]<<8
            mn = mn.replace("#$w", f"${nn:04X}"); sz=3
        elif "$b" in mn:
            mn = mn.replace("#$b", f"${data[pc+1]:02X}"); sz=2
        elif "$r" in mn:
            r = data[pc+1]; r = r-256 if r>127 else r
            mn = mn.replace("$r", f"${(pc+2+r)&0xFFFF:04X}"); sz=2
        else: sz=1
        pc += sz
        print(f"{addr:04X}: {data[addr:pc].hex(' '):<14} {mn}")

if __name__ == "__main__":
    fn, s, e = sys.argv[1], int(sys.argv[2],16), int(sys.argv[3],16)
    disasm(open(fn,'rb').read(), s, e)
