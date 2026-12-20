// M2 video renderer verification against MAME 0.264 WBML_PIXDUMP ground truth.
//
// Loads the MAME video-memory dumps (VRAM / palette RAM / sprite RAM) + the frame-660
// PIXDUMP, runs our C++ renderer on MAME's VRAM, and compares fg / bg / spr / final
// per pixel. This verifies the renderer against MAME *independently* of the recomp's
// own VRAM parity (the renderer is fed MAME's exact video memory).
//
// SKIPs (exit 77) when the MAME dumps / PIXDUMP / staged images are absent — they are
// game-derived and not committed. A skip is not a pass.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "runtime/video.h"

static std::vector<uint8_t> load(const char *p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    f.seekg(0);
    std::vector<uint8_t> v((size_t)n);
    f.read((char *)v.data(), n);
    return v;
}

int main(int argc, char **argv) {
    std::string imp = argc > 1 ? argv[1] : "build/import";
    auto vram    = load("/tmp/vram_dump.bin");
    auto pal     = load("/tmp/pal_dump.bin");
    auto spr     = load("/tmp/spr_dump.bin");
    auto pix     = load("/tmp/pixdump_f660.bin");
    auto tiles   = load((imp + "/tiles.bin").c_str());
    auto lookup  = load((imp + "/lookup_proms.bin").c_str());
    auto color   = load((imp + "/color_proms.bin").c_str());
    auto sprites = load((imp + "/sprites.bin").c_str());
    auto rgbm    = load("/tmp/rgb_dump.bin");

    constexpr int W = 512, H = 224, NPX = W * H;
    if (vram.size() < 0x4000 || pal.size() < 0x800 || spr.size() < 0x800 ||
        tiles.size() < 0x18000 || lookup.size() < 0x100 || color.size() < 0x300 ||
        sprites.size() < 0x20000 || pix.size() < (size_t)NPX * 12 ||
        rgbm.size() < (size_t)NPX * 3) {
        fprintf(stderr,
                "test_video: SKIP - MAME dumps / PIXDUMP / staged images absent "
                "(run MAME with WBML_PIXDUMP=1 and romimport; a skip is not a pass)\n");
        return 77;
    }

    runtime::VideoInputs in;
    in.vram         = vram.data();
    in.palette      = pal.data();
    in.spriteram    = spr.data();
    in.tiles        = tiles.data();
    in.lookup_proms = lookup.data();
    in.color_proms  = color.data();
    in.sprites      = sprites.data();

    runtime::VideoRenderer r;
    r.render(in);

    long m_fg = 0, m_bg = 0, m_sp = 0, m_fin = 0, m_rgb = 0;
    int shown = 0;
    for (int i = 0; i < NPX; ++i) {
        uint16_t mfg, mbg, msp, mfin;
        memcpy(&mfg,  pix.data() + (size_t)i * 12 + 0,  2);
        memcpy(&mbg,  pix.data() + (size_t)i * 12 + 2,  2);
        memcpy(&msp,  pix.data() + (size_t)i * 12 + 4,  2);
        memcpy(&mfin, pix.data() + (size_t)i * 12 + 10, 2);
        uint32_t mrgb = ((uint32_t)rgbm[i*3] << 16) | ((uint32_t)rgbm[i*3+1] << 8) | rgbm[i*3+2];
        bool ok_fg = r.fg()[i] == mfg, ok_bg = r.bg()[i] == mbg,
             ok_sp = r.spr()[i] == msp, ok_fin = r.finalpx()[i] == mfin,
             ok_rgb = r.rgb()[i] == mrgb;
        m_fg += ok_fg; m_bg += ok_bg; m_sp += ok_sp; m_fin += ok_fin; m_rgb += ok_rgb;
        if (shown < 8 && !(ok_fg && ok_bg && ok_sp && ok_fin)) {
            int x = i % W, y = i / W;
            printf("  px(%d,%d): fg %04x/%04x bg %04x/%04x spr %04x/%04x fin %04x/%04x\n",
                   x, y, r.fg()[i], mfg, r.bg()[i], mbg, r.spr()[i], msp, r.finalpx()[i], mfin);
            shown++;
        }
    }
    printf("test_video: fg %ld/%d  bg %ld/%d  spr %ld/%d  final %ld/%d  rgb %ld/%d\n",
           m_fg, NPX, m_bg, NPX, m_sp, NPX, m_fin, NPX, m_rgb, NPX);
    if (m_fg == NPX && m_bg == NPX && m_sp == NPX && m_fin == NPX && m_rgb == NPX) {
        printf("test_video: PASS - renderer bit-identical to MAME 0.264 PIXDUMP + RGB (frame 660)\n");
        return 0;
    }
    printf("test_video: FAIL - renderer diverges from MAME PIXDUMP\n");
    return 1;
}