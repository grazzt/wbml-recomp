// Host-layer smoke test (PROMPT D2 — the shipped build's platform layer).
//
// Validates the SDL3 build integration end to end: initialise SDL3 video, create
// a window, and (best-effort) a renderer + streaming texture + one presented
// frame. Headless hosts run under SDL's dummy video driver (SDL_VIDEO_DRIVER=
// dummy); the renderer step degrades gracefully when no GPU/render driver is
// available, so this passes on a headless CI box and on a desktop alike.
//
// This is the foundation the real host layer (game loop, video presentation of
// the M2 renderer, SN76496 audio, input) is built on.
#include <SDL3/SDL.h>
#include <cstdio>

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "smoke: SDL_Init(VIDEO) failed: %s\n", SDL_GetError());
        return 1;
    }
    {
        // SDL3 enumerates video drivers by index (no "current driver" getter as
        // in SDL2); list them so the log shows what SDL picked from.
        int ndrv = SDL_GetNumVideoDrivers();
        std::printf("smoke: %d video drivers:", ndrv);
        for (int i = 0; i < ndrv; ++i) std::printf(" %s", SDL_GetVideoDriver(i));
        std::printf("\n");
    }

    SDL_Window* win = SDL_CreateWindow("wbml host smoke", 320, 240, SDL_WINDOW_HIDDEN);
    if (!win) {
        std::fprintf(stderr, "smoke: CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    std::printf("smoke: window created (320x240)\n");

    // Best-effort renderer: needs a render driver, which may be unavailable
    // headless. Degrade gracefully rather than fail the smoke test.
    SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
    if (!ren) {
        std::printf("smoke: renderer unavailable (expected headless): %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        std::printf("smoke: PASS (SDL3 init + window OK)\n");
        return 0;
    }

    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING, 320, 240);
    if (tex) {
        void* pixels = nullptr;
        int pitch = 0;
        if (SDL_LockTexture(tex, nullptr, &pixels, &pitch) && pixels) {
            unsigned char* row = static_cast<unsigned char*>(pixels);
            for (int y = 0; y < 240; ++y) {
                unsigned char* px = row + static_cast<size_t>(y) * pitch;
                for (int x = 0; x < 320; ++x) {
                    px[0] = static_cast<unsigned char>(x);  // R ramp
                    px[1] = static_cast<unsigned char>(y);  // G ramp
                    px[2] = 0x80;                           // B
                    px[3] = 0xFF;                           // A
                    px += 4;
                }
            }
            SDL_UnlockTexture(tex);
        }
        SDL_RenderTexture(ren, tex, nullptr, nullptr);
        SDL_RenderPresent(ren);
        SDL_DestroyTexture(tex);
        std::printf("smoke: presented one test-pattern frame\n");
    }

    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    std::printf("smoke: PASS\n");
    return 0;
}