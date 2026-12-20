#!/usr/bin/env python3
# Decode the 32 on-screen sprites from a sprite-RAM dump + the sprite-generator ROM
# (mirrors src/runtime/video.cpp draw_sprites) and lay them out as a numbered sheet.
import sys
from PIL import Image, ImageDraw

spram_path = sys.argv[1]
sprites_path = sys.argv[2]
out_path = sys.argv[3]
frame_label = sys.argv[4] if len(sys.argv) > 4 else ""

spram = open(spram_path, "rb").read()
sprites = open(sprites_path, "rb").read()

PAL = [(10,10,10),(255,255,255),(255,60,60),(60,255,60),(80,120,255),(255,230,60),
       (60,230,230),(255,90,230),(150,150,150),(140,40,40),(40,140,40),(40,40,140),
       (140,140,40),(40,140,140),(140,40,140),(70,70,70)]

def decode_sprite(sn):
    sd = spram[sn*0x10:(sn+1)*0x10]
    if len(sd) < 0x10:
        return None, sd
    srcaddr = sd[6] | (sd[7] << 8)
    stride  = sd[4] | (sd[5] << 8)
    bank    = ((sd[3] >> 5) & 7) % 4
    top, bottom = sd[0] + 1, sd[1] + 1
    gbase = sprites[bank*0x8000:(bank+1)*0x8000]
    rows = {}
    maxx = 0
    for y in range(top, bottom):
        srcaddr = (srcaddr + stride) & 0xffff
        if y < 0 or y >= 256:
            continue
        addrdelta = -1 if (srcaddr & 0x8000) else 1
        curaddr = srcaddr
        x = 0
        guard = 0
        while guard < 2000:
            guard += 1
            data = gbase[curaddr & 0x7fff]
            if not (curaddr & 0x8000):
                c1, c2 = data >> 4, data & 0x0f
            else:
                c1, c2 = data & 0x0f, data >> 4
            if c1 == 0x0f: break
            if c1 != 0:
                rows.setdefault(y - top, {})[x] = c1
                rows[y - top][x+1] = c1
                maxx = max(maxx, x+1)
            if c2 == 0x0f: break
            if c2 != 0:
                rows.setdefault(y - top, {})[x+2] = c2
                rows[y - top][x+3] = c2
                maxx = max(maxx, x+3)
            x += 4
            curaddr = (curaddr + addrdelta) & 0xffff
    return rows, sd, maxx, bottom - top

SCALE = 5
COLS = 6
CELL_W, CELL_H = 20*SCALE, 20*SCALE
PAD = 6
LABEL_H = 14
rows_per_sheet = (32 + COLS - 1)//COLS
W = COLS*(CELL_W+PAD)+PAD
H = rows_per_sheet*(CELL_H+LABEL_H+PAD)+PAD + 20
img = Image.new("RGB", (W, H), (24,24,28))
d = ImageDraw.Draw(img)
d.text((PAD, 4), f"WBML sprite sheet {frame_label} (frame {frame_label}) - index under each", fill=(255,255,255))

for sn in range(32):
    dec = decode_sprite(sn)
    if dec is None:
        continue
    rows, sd, maxx, height = dec
    terminator = (sd[0] == 0xff)
    cw, ch = max(1, maxx+1), max(1, height)
    cell = Image.new("RGB", (cw*SCALE, ch*SCALE), (40,40,46))
    cd = ImageDraw.Draw(cell)
    if not terminator:
        for ry, cols in rows.items():
            for cx, ci in cols.items():
                x0, y0 = cx*SCALE, ry*SCALE
                cd.rectangle([x0, y0, x0+SCALE-1, y0+SCALE-1], fill=PAL[ci])
    # center in cell
    ox = PAD + (sn % COLS)*(CELL_W+PAD) + (CELL_W - cw*SCALE)//2
    oy = 20 + PAD + (sn // COLS)*(CELL_H+LABEL_H+PAD) + (CELL_H - ch*SCALE)//2
    img.paste(cell, (max(PAD,ox), max(20,oy)))
    lx = PAD + (sn % COLS)*(CELL_W+PAD) + CELL_W//2
    ly = 20 + PAD + (sn // COLS)*(CELL_H+LABEL_H+PAD) + CELL_H + 2
    tag = str(sn) + ("*" if terminator else "")
    d.text((lx-6, ly), tag, fill=(255,220,120) if not terminator else (255,90,90))

img.save(out_path)
print("wrote", out_path, img.size)
