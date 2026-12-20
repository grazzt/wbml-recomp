// System 1/2 video renderer (M2).
//
// Reproduces MAME's system1_state::screen_update_system2 + video_update_common +
// draw_sprites bit-for-bit. VERIFIED against MAME 0.264 WBML_PIXDUMP ground truth
// (frame 660): fg / bg / spr / final all match 114688/114688 pixels.
//
// Pipeline (all offsets/scales confirmed empirically, see PROGRESS.md "M2 video"):
//   - Tilemap: 8 pages of 32x32 tiles, 2 bytes/tile in VRAM (0x4000). Per tile:
//       td      = v[2i] | v[2i+1]<<8
//       code    = ((td>>4)&0x800) | (td&0x7ff)     // 12-bit graphics code
//       color   = (td>>5) & 0xff                   // 8-bit colour/priority
//     Tile index is row-major: ti = ty*32 + tx.
//   - Graphics (tiles.bin, 0x18000): 8x8, 3bpp, 3 planar sub-regions at byte
//     offsets 0 / 0x8000 / 0x10000. Tile C plane p = 8 bytes @ p*0x8000 + C*8;
//     pixel(x,y) bit = byte[y] bit (7-x) (MSB-first). pen = p0<<2 | p1<<1 | p2.
//   - Tilemap pixel packing: px = (color << 3) | pen  (11-bit: 3 pen + 6 colour
//     + 2 priority = colour bits 6-7).
//   - Foreground = page 0 (fixed). Background = 4 pages glued 64x64, each page
//     selected by VRAM[0x740/0x742/0x744/0x746] & 7.
//   - Sampling (screen 512x224): fg at [y&0xff][(x/2)&0xff] (2x horiz scale);
//     bg at bgy=(y+yscroll)&0x1ff, bgx=((x-xscroll)/2)&0x1ff (C trunc-div),
//     page=(bgy>>8)*2+(bgx>>8), pixel [bgy&0xff][bgx&0xff].
//   - Scroll (sys2 non-flip): xscroll=((VRAM[0x7c0]|VRAM[0x7c1]<<8)&0x1ff)-512+10,
//     yscroll=VRAM[0x7ba], sprxoffset=14, uniform rowscroll.
//   - Sprites: 32 x 0x10-byte records in sprite RAM; data byte = 2 nibbles
//     (4-bit colour, 0=transparent, 0xF=terminator), each nibble = 2 pixels;
//     sprpix = colour | (spritenum<<4).
//   - Composition: lookup_index = (spr&0xf)==0 | ((fg&7)==0)<<1 | ((fg>>9)&3)<<2 |
//     ((bg&7)==0)<<4 | ((bg>>9)&3)<<5; lval = lookup_proms[li]; lval&3 selects the
//     source: 0=sprite (0x000|spr&0x1ff), 1=fg (0x200|fg&0x1ff), 2=bg (0x400|bg&0x1ff).
#pragma once

#include <cstdint>
#include <vector>

namespace runtime {

// Raw video inputs (so the renderer can be driven either from System1 state or
// from a MAME ground-truth dump in tests).
struct VideoInputs {
    const uint8_t *vram        = nullptr;  // 0x4000  (8 pages x 0x800)
    const uint8_t *palette     = nullptr;  // 0x800   (palette RAM 0xD800-0xDFFF)
    const uint8_t *spriteram   = nullptr;  // 0x800   (sprite RAM 0xD000-0xD7FF)
    const uint8_t *tiles       = nullptr;  // 0x18000 (8x8 3bpp character ROM)
    const uint8_t *lookup_proms= nullptr;  // 0x100   (priority/transparent PROM)
    const uint8_t *color_proms = nullptr;  // 0x300   (3x 256x4 palette PROMs)
    const uint8_t *sprites     = nullptr;  // 0x20000 (sprite generator ROM)
};

class VideoRenderer {
public:
    static constexpr int W = 512;
    static constexpr int H = 224;

    // Render one frame from raw inputs. Fills fg_/bg_/spr_/final_ (each W*H,
    // row-major y then x) and rgb_ (W*H, 0x00RRGGBB) when color_proms/palette given.
    void render(const VideoInputs &in);

    const uint16_t *fg()    const { return fg_.data(); }
    const uint16_t *bg()    const { return bg_.data(); }
    const uint16_t *spr()   const { return spr_.data(); }
    const uint16_t *finalpx() const { return final_.data(); }
    const uint32_t *rgb()   const { return rgb_.data(); }

private:
    std::vector<uint16_t> fg_, bg_, spr_, final_;
    std::vector<uint32_t> rgb_;
};

} // namespace runtime