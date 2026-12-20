// System 1/2 video renderer — see video.h for the full pipeline description.
// Logic verified bit-for-bit against MAME 0.264 WBML_PIXDUMP ground truth
// (frame 660): fg / bg / spr / final each match 114688/114688 pixels.
#include "video.h"

namespace runtime {
namespace {

// 3bpp planar graphics: pen = plane0<<2 | plane1<<1 | plane2. Planes live in
// sub-regions at byte offsets 0 / 0x8000 / 0x10000 of tiles.bin; tile `code`
// occupies 8 bytes per plane; pixel(x,y) = byte[y] bit (7-x), MSB-first.
inline int gfx_pen(const uint8_t *tiles, uint32_t code, int x, int y) {
    int pen = 0;
    for (int plane = 0; plane < 3; ++plane) {
        size_t base = (size_t)plane * 0x8000 + (size_t)code * 8 + y;
        pen |= ((tiles[base] >> (7 - x)) & 1) << (2 - plane);
    }
    return pen;
}

// Build one 32x32-tile page (256x256 pixels) into dst as (color<<3)|pen.
void build_page(const uint8_t *vram, const uint8_t *tiles, int page, uint16_t *dst) {
    const size_t base = (size_t)page * 0x800;
    for (int ti = 0; ti < 1024; ++ti) {
        uint32_t td    = (uint32_t)(vram[base + ti * 2] | (vram[base + ti * 2 + 1] << 8));
        uint32_t code  = ((td >> 4) & 0x800) | (td & 0x7ff);
        uint32_t color = (td >> 5) & 0xff;
        int ty = ti / 32, tx = ti % 32;
        for (int py = 0; py < 8; ++py)
            for (int px = 0; px < 8; ++px)
                dst[(ty * 8 + py) * 256 + (tx * 8 + px)] =
                    (uint16_t)((color << 3) | gfx_pen(tiles, code, px, py));
    }
}

// Sprite layer into a 256-row x W-col buffer. Mirrors MAME draw_sprites.
void draw_sprites(const VideoInputs &in, uint16_t *sprmap) {
    const int gfxbanks = 0x20000 / 0x8000;   // sprites.bin 0x20000 -> 4 banks
    const int sprxoffs = 14;
    for (int sn = 0; sn < 32; ++sn) {
        const uint8_t *sd = &in.spriteram[sn * 0x10];
        if (sd[0] == 0xff) break;             // terminator disables remaining sprites
        uint16_t srcaddr = (uint16_t)(sd[6] | (sd[7] << 8));
        uint16_t stride  = (uint16_t)(sd[4] | (sd[5] << 8));
        int bank    = (((sd[3] & 0x80) >> 7) | ((sd[3] & 0x40) >> 5) | ((sd[3] & 0x20) >> 3)) % gfxbanks;
        int xstart  = ((sd[2] | (sd[3] << 8)) & 0x1ff) + sprxoffs;
        int top     = sd[0] + 1;
        int bottom  = sd[1] + 1;
        uint16_t palbase = (uint16_t)(sn * 0x10);
        const uint8_t *gbase = &in.sprites[(size_t)bank * 0x8000];

        for (int y = top; y < bottom; ++y) {
            srcaddr = (uint16_t)(srcaddr + stride);   // advance before clip check
            if (y < 0 || y >= 256) continue;
            int addrdelta = (srcaddr & 0x8000) ? -1 : 1;
            int x = xstart;
            uint16_t curaddr = srcaddr;
            for (int guard = 0; guard < 2000; ++guard) {
                uint8_t data = gbase[curaddr & 0x7fff];
                int c1, c2;
                if (!(curaddr & 0x8000)) { c1 = data >> 4; c2 = data & 0x0f; }
                else                     { c1 = data & 0x0f; c2 = data >> 4; }
                if (c1 == 0x0f) break;
                if (c1 != 0)
                    for (int i = 0; i < 2; ++i) {
                        int e = x + i;
                        if (e >= 0 && e < VideoRenderer::W) sprmap[y * VideoRenderer::W + e] = (uint16_t)(c1 | palbase);
                    }
                if (c2 == 0x0f) break;
                if (c2 != 0)
                    for (int i = 0; i < 2; ++i) {
                        int e = x + 2 + i;
                        if (e >= 0 && e < VideoRenderer::W) sprmap[y * VideoRenderer::W + e] = (uint16_t)(c2 | palbase);
                    }
                x += 4;
                curaddr = (uint16_t)(curaddr + addrdelta);
            }
        }
    }
}

} // namespace

void VideoRenderer::render(const VideoInputs &in) {
    fg_.assign((size_t)W * H, 0);
    bg_.assign((size_t)W * H, 0);
    spr_.assign((size_t)W * H, 0);
    final_.assign((size_t)W * H, 0);

    // 8 tilemap pages, each 256x256.
    std::vector<uint16_t> pages((size_t)8 * 256 * 256);
    for (int p = 0; p < 8; ++p)
        build_page(in.vram, in.tiles, p, &pages[(size_t)p * 256 * 256]);

    const uint16_t *fgmap = &pages[0];                       // foreground = page 0
    int bgpage[4] = { in.vram[0x740] & 7, in.vram[0x742] & 7,
                      in.vram[0x744] & 7, in.vram[0x746] & 7 };
    int xscroll = ((int)(in.vram[0x7c0] | (in.vram[0x7c1] << 8)) & 0x1ff) - 512 + 10;
    int yscroll = in.vram[0x7ba];

    // sprite layer (256 rows x W)
    std::vector<uint16_t> sprmap((size_t)256 * W, 0);
    draw_sprites(in, sprmap.data());

    for (int y = 0; y < H; ++y) {
        int bgy  = (y + yscroll) & 0x1ff;
        int pair = (bgy >> 8) * 2;
        int brow = bgy & 0xff;
        for (int x = 0; x < W; ++x) {
            uint16_t fg = fgmap[(y & 0xff) * 256 + ((x / 2) & 0xff)];
            int bgx = (x - xscroll) / 2;                     // C++ truncates toward 0 (== MAME)
            bgx &= 0x1ff;
            int bgp = pair + (bgx >> 8);
            uint16_t bg = pages[(size_t)bgpage[bgp] * 256 * 256 + brow * 256 + (bgx & 0xff)];
            uint16_t sp = sprmap[(size_t)(y & 0xff) * W + x];

            fg_[(size_t)y * W + x] = fg;
            bg_[(size_t)y * W + x] = bg;
            spr_[(size_t)y * W + x] = sp;

            int li = ((sp & 0xf) == 0) | (((fg & 7) == 0) << 1) |
                     (((fg >> 9) & 3) << 2) | (((bg & 7) == 0) << 4) |
                     (((bg >> 9) & 3) << 5);
            uint8_t lval = in.lookup_proms[li];
            int sel = lval & 3;
            uint16_t fin = sel == 0 ? (uint16_t)(0x000 | (sp & 0x1ff))
                           : sel == 1 ? (uint16_t)(0x200 | (fg & 0x1ff))
                                      : (uint16_t)(0x400 | (bg & 0x1ff));
            final_[(size_t)y * W + x] = fin;
        }
    }

    // Palette/RGB (System 2): the 11-bit final pixel indexes palette RAM, whose
    // byte is an indirect index into 3x 256x4 PROMs (resistor-weighted intensity).
    //   RGB = indirect_color[ palette_ram[final_pixel] ]
    //   intensity(v) = 0x0e*b0 + 0x1f*b1 + 0x43*b2 + 0x8f*b3   (v bits 0-3)
    if (in.palette && in.color_proms) {
        rgb_.assign((size_t)W * H, 0);
        auto intensity = [](uint8_t val) -> uint32_t {
            return 0x0e*(val&1) + 0x1f*((val>>1)&1) + 0x43*((val>>2)&1) + 0x8f*((val>>3)&1);
        };
        for (int i = 0; i < W * H; ++i) {
            int v = in.palette[final_[i]];
            rgb_[i] = (intensity(in.color_proms[v]) << 16) |
                      (intensity(in.color_proms[v + 256]) << 8) |
                      intensity(in.color_proms[v + 512]);
        }
    }
}

} // namespace runtime