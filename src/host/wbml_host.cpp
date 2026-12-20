// wbml_host — the shipped build's host layer + app (PROMPT D2).
//
// Runs the real WBML program on the System 1 runtime board and presents the
// M2 renderer's video through SDL3. Chunk 2 = game loop (vblank IRQ on the
// T-state frame clock) + video presentation. The CPU currently runs on the
// reference interpreter exactly as m1run/vramdump do — this is the host-layer
// VALIDATION build; the shipped build swaps in the statically recompiled code
// (M-recomp) and drops the interpreter (PROMPT rule 2). Audio + input land in
// the next chunk.
//
// Usage: wbml_host [frames]
//   frames > 0 : run that many vblank frames then exit (headless validation)
//   frames <= 0: run until the window is closed (the real app)
#include "runtime/system1.h"
#include "runtime/video.h"
#include "z80/z80_core.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <fstream>
#include <vector>

static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                 std::istreambuf_iterator<char>());
}

// --- input: SDL keyboard -> System 1 input bytes (MAME system1_generic layout) ---
// Active-low: a pressed control clears its bit (0xFF = nothing pressed). The main CPU
// reads these at I/O 0x00-0x13 (System1::read). P2 is the cocktail (2P) mirror of P1.
enum GameAction {
    GA_P1_LEFT, GA_P1_RIGHT, GA_P1_UP, GA_P1_DOWN, GA_P1_BTN1, GA_P1_BTN2,
    GA_P2_LEFT, GA_P2_RIGHT, GA_P2_UP, GA_P2_DOWN, GA_P2_BTN1, GA_P2_BTN2,
    GA_COIN1, GA_COIN2, GA_START1, GA_START2, GA_SERVICE, GA_COUNT
};

static void compute_input(uint32_t actions, uint8_t &p1, uint8_t &p2, uint8_t &system)
{
    p1 = 0xFF; p2 = 0xFF; system = 0xFF;
    auto clr = [](uint8_t &b, uint8_t m){ b = (uint8_t)(b & ~m); };
    if (actions & (1u<<GA_P1_LEFT))  clr(p1, 0x80);
    if (actions & (1u<<GA_P1_RIGHT)) clr(p1, 0x40);
    if (actions & (1u<<GA_P1_UP))    clr(p1, 0x20);
    if (actions & (1u<<GA_P1_DOWN))  clr(p1, 0x10);
    if (actions & (1u<<GA_P1_BTN1))  clr(p1, 0x04);
    if (actions & (1u<<GA_P1_BTN2))  clr(p1, 0x02);
    if (actions & (1u<<GA_P2_LEFT))  clr(p2, 0x80);
    if (actions & (1u<<GA_P2_RIGHT)) clr(p2, 0x40);
    if (actions & (1u<<GA_P2_UP))    clr(p2, 0x20);
    if (actions & (1u<<GA_P2_DOWN))  clr(p2, 0x10);
    if (actions & (1u<<GA_P2_BTN1))  clr(p2, 0x04);
    if (actions & (1u<<GA_P2_BTN2))  clr(p2, 0x02);
    if (actions & (1u<<GA_COIN1))    clr(system, 0x01);
    if (actions & (1u<<GA_COIN2))    clr(system, 0x02);
    if (actions & (1u<<GA_SERVICE))  clr(system, 0x04);
    if (actions & (1u<<GA_START1))   clr(system, 0x10);
    if (actions & (1u<<GA_START2))   clr(system, 0x20);
}

static uint32_t key_to_action(SDL_Scancode sc)
{
    switch (sc) {
    case SDL_SCANCODE_LEFT:  return 1u<<GA_P1_LEFT;
    case SDL_SCANCODE_RIGHT: return 1u<<GA_P1_RIGHT;
    case SDL_SCANCODE_UP:    return 1u<<GA_P1_UP;
    case SDL_SCANCODE_DOWN:  return 1u<<GA_P1_DOWN;
    case SDL_SCANCODE_Z:     return 1u<<GA_P1_BTN1;
    case SDL_SCANCODE_X:     return 1u<<GA_P1_BTN2;
    case SDL_SCANCODE_F:     return 1u<<GA_P2_LEFT;
    case SDL_SCANCODE_D:     return 1u<<GA_P2_RIGHT;
    case SDL_SCANCODE_S:     return 1u<<GA_P2_UP;
    case SDL_SCANCODE_E:     return 1u<<GA_P2_DOWN;
    case SDL_SCANCODE_V:     return 1u<<GA_P2_BTN1;
    case SDL_SCANCODE_B:     return 1u<<GA_P2_BTN2;
    case SDL_SCANCODE_5:     return 1u<<GA_COIN1;
    case SDL_SCANCODE_6:     return 1u<<GA_COIN2;
    case SDL_SCANCODE_1:     return 1u<<GA_START1;
    case SDL_SCANCODE_2:     return 1u<<GA_START2;
    case SDL_SCANCODE_3:     return 1u<<GA_SERVICE;
    default: return 0;
    }
}

// Headless verification of the MAME system1_generic active-low bit layout.
static int input_selftest()
{
    struct Case { uint32_t actions; uint8_t p1, p2, system; const char *name; };
    Case cases[] = {
        { 0,                                 0xFF,          0xFF,          0xFF,          "idle" },
        { 1u<<GA_P1_UP,                      0xFF & ~0x20,  0xFF,          0xFF,          "P1 up" },
        { (1u<<GA_P1_LEFT)|(1u<<GA_P1_BTN1), 0xFF & ~0x84,  0xFF,          0xFF,          "P1 left+btn1" },
        { (1u<<GA_P1_RIGHT)|(1u<<GA_P1_DOWN)|(1u<<GA_P1_BTN2), 0xFF & ~0x52, 0xFF, 0xFF,  "P1 right+down+btn2" },
        { 1u<<GA_START1,                     0xFF,          0xFF,          0xFF & ~0x10,  "start1" },
        { 1u<<GA_COIN1,                      0xFF,          0xFF,          0xFF & ~0x01,  "coin1" },
        { 1u<<GA_SERVICE,                    0xFF,          0xFF,          0xFF & ~0x04,  "service" },
        { 1u<<GA_P2_UP,                      0xFF,          0xFF & ~0x20,  0xFF,          "P2 up" },
    };
    int fail = 0;
    for (const auto &c : cases) {
        uint8_t p1, p2, system;
        compute_input(c.actions, p1, p2, system);
        if (p1 != c.p1 || p2 != c.p2 || system != c.system) {
            std::printf("INPUT SELFTEST FAIL [%s]: got p1=%02X p2=%02X sys=%02X want %02X %02X %02X\n",
                        c.name, p1, p2, system, c.p1, c.p2, c.system);
            fail++;
        }
    }
    if (!fail)
        std::printf("INPUT SELFTEST PASS (%zu cases vs MAME system1_generic active-low layout)\n",
                    sizeof(cases)/sizeof(cases[0]));
    return fail ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (getenv("WBML_INPUT_SELFTEST")) return input_selftest();
    const int frames = argc > 1 ? std::atoi(argv[1]) : 0;  // >0 = headless run
    const uint64_t frame_period = 66560;                   // T-states / vblank (measured)

    // --- staged decrypt images (produced by romimport) ---
    auto opcodes = load_file("build/import/main_opcodes.bin");
    auto data    = load_file("build/import/main_data.bin");
    auto tiles   = load_file("build/import/tiles.bin");
    auto sprites = load_file("build/import/sprites.bin");
    auto cproms  = load_file("build/import/color_proms.bin");
    auto lproms  = load_file("build/import/lookup_proms.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        std::fprintf(stderr,
            "wbml_host: SKIP - no staged images in build/import (run romimport); "
            "a skip is not a pass\n");
        return 77;
    }

    // --- SDL3 video ---
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "wbml_host: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* win = SDL_CreateWindow("Wonder Boy in Monster Land (recomp)", 512, 224, 0);
    if (!win) {
        std::fprintf(stderr, "wbml_host: CreateWindow: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
    if (!ren) {
        std::fprintf(stderr, "wbml_host: CreateRenderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING,
                                         runtime::VideoRenderer::W, runtime::VideoRenderer::H);

    // --- board + CPU (interpreter for now; the shipped build uses the emit) ---
    runtime::System1 s1;
    s1.load_program(data, opcodes);
    s1.load_video(tiles, lproms, cproms, sprites);
    s1.reset();
    z80::Bus bus = s1.make_bus();
    z80::Cpu cpu(&bus);
    cpu.reset();
    cpu.m_sys1_quirk = true;   // System 1 LS161 adjust_cycles quirk

    runtime::VideoRenderer vr;
    std::vector<uint32_t> argb(static_cast<size_t>(runtime::VideoRenderer::W) *
                               runtime::VideoRenderer::H);
    uint64_t next_irq = frame_period;
    int frame = 0;
    bool running = true;
    size_t last_nonblack = 0;   // content metric for the validation run
    uint32_t actions = 0;       // pressed game actions (input)

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = false;
            else if (ev.type == SDL_EVENT_KEY_DOWN) {
                if (!ev.key.repeat) { uint32_t a = key_to_action(ev.key.scancode); if (a) actions |= a; }
            } else if (ev.type == SDL_EVENT_KEY_UP) {
                uint32_t a = key_to_action(ev.key.scancode); if (a) actions &= ~a;
            }
        }
        compute_input(actions, s1.input_p1, s1.input_p2, s1.input_system);

        if (cpu.m_tstates >= next_irq) {
            cpu.set_irq(z80::ASSERT_LINE);   // vblank IRQ at the frame boundary
            next_irq += frame_period;
            ++frame;

            if (tex) {
                runtime::VideoInputs in;
                in.vram         = s1.videoram().data();
                in.palette      = s1.palette_ram().data();
                in.spriteram    = s1.sprite_ram().data();
                in.tiles        = s1.tiles().data();
                in.lookup_proms = s1.lookup_proms().data();
                in.color_proms  = s1.color_proms().data();
                in.sprites      = s1.sprites().data();
                vr.render(in);
                // renderer rgb() is 0x00RRGGBB; SDL wants ARGB8888 (0xAARRGGBB)
                const uint32_t* rgb = vr.rgb();
                size_t nonblack = 0;
                for (size_t i = 0; i < argb.size(); ++i) {
                    if (rgb[i]) ++nonblack;
                    argb[i] = 0xFF000000u | (rgb[i] & 0xFFFFFFu);
                }
                last_nonblack = nonblack;
                SDL_UpdateTexture(tex, nullptr, argb.data(),
                                  runtime::VideoRenderer::W * static_cast<int>(sizeof(uint32_t)));
                SDL_RenderClear(ren);
                SDL_RenderTexture(ren, tex, nullptr, nullptr);
                SDL_RenderPresent(ren);
            }

            if (frames > 0 && frame >= frames) running = false;
        }
        cpu.step();
    }

    std::printf("wbml_host: ran %d frames, final PC=%04X tstates=%llu, last frame non-black px=%zu\n",
                frame, cpu.PC.w, (unsigned long long)cpu.m_tstates, last_nonblack);

    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}