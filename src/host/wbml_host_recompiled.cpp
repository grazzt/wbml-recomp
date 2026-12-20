// wbml_host_recompiled — the shipped-build core: run the STATICALLY RECOMPILED main ROM
// (the z80recomp emit) AND the recompiled sound CPU on the System 1 runtime board,
// present the M2 renderer's video through SDL3, and play the co-scheduled PSG audio.
// Both CPUs run as recompiled native C++ (the interpreter loop is never called —
// PROMPT rule 2): the main emit is #include'd into this TU; the sound emit is a
// separate TU (src/host/sound_emit_ns.cpp) wrapped in `namespace soundcpu` by
// `z80recomp --emit-ns soundcpu`, so the two emits' runtime globals never collide.
//
// Audio architecture (HANDOFF facts 36/38 — "audio in the recompiled host"):
//   - Co-scheduling mirrors tools/psgaudio exactly: earliest-T interleaving of
//     {main CPU, sound CPU, soundirq timer}, ties to the sound CPU, soundirq first.
//     The main CPU runs in bounded segments via the emit's co-scheduling T-state
//     stop (g_sound_stop_t); the sound CPU likewise (its own namespaced copy).
//     Segment bounds reproduce psgaudio's instruction-level ordering:
//       * main runs while mainT < sndT, bounded by sndT;
//       * sound runs while sndT <= mainT (ties to sound), bounded by mainT+1 and
//         by the next PSG base unit (next_psg_t) so PSG-write timing stays exact;
//       * soundirq asserts at frame-relative T 8192/24576/40960/57344 and the
//         line is cleared at frame end (as psgaudio).
//   - PSG sample generation: per 4-sound-CPU-T base unit (= 1 us at the 1 MHz
//     sn[0] stream) sn[0].sample_tick() once, sn[1].sample_tick() twice, mixed at
//     MAME's 0.50 gain each (fact 36). PSG writes are logged with their T-state
//     and applied to the chips at base-unit granularity (write T <= b before
//     ticking b) — the same instruction-boundary semantics psgaudio has by
//     construction (it regenerates after every step).
//   - The 1 MHz mix is resampled to 48 kHz (linear, ratio 125:6 — identical math
//     to psgaudio) into an SDL3 audio ring buffer; the producer paces on ring
//     headroom so playback clock-drives the emulator. Headless runs (frames > 0)
//     skip the audio device entirely and can dump the WAV (--wav PATH) for the
//     fidelity comparison (scripts/compare_audio.py vs the MAME reference).
//
// Generate the emits first (needs build/import/*.bin staged by romimport):
//   ./build/z80recomp --emit build/import/main_opcodes.bin build/import/main_data.bin seeds/wbml.txt > build/import/main_emit.cpp
//   ./build/z80recomp --emit --sound-cpu build/import/sound.bin build/import/sound.bin seeds/sound.txt > build/import/sound_emit.cpp
//   ./build/z80recomp --emit --sound-cpu --emit-ns soundcpu build/import/sound.bin build/import/sound.bin seeds/sound.txt > build/import/sound_emit_ns.cpp
// Build: scripts/build_recompiled.sh  (or cmake -DWBML_BUILD_HOST=ON -DWBML_HOST_RECOMPILED=ON)
//   Run headless:  SDL_VIDEO_DRIVER=dummy ./build-host/src/host/wbml_host_recompiled 300 --wav /tmp/h.wav
//   Run interactive (video + audio):  ./build-host/src/host/wbml_host_recompiled
//
// Usage: wbml_host_recompiled [frames] [--wav PATH] [--no-audio]
//   frames > 0 : run that many vblank frames then exit (headless; no audio device,
//                no pacing — deterministic). --wav writes the 48 kHz mono WAV.
//   frames <= 0: run until the window is closed (the real app; SDL3 audio + pacing).
#include "runtime/system1.h"
#include "runtime/video.h"
#include "runtime/sn76489.h"
#include "z80/z80_core.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <vector>

#ifndef MAIN_EMIT
#define MAIN_EMIT "build/import/main_emit.cpp"
#endif
// the emitted recompiled main ROM (same translation unit)
#include MAIN_EMIT

// --- the recompiled SOUND CPU emit (separate TU: src/host/sound_emit_ns.cpp,
// generated with `z80recomp --emit --sound-cpu --emit-ns soundcpu`). Its whole
// runtime — dispatch, T-state stop, resume context, platform hooks — lives in
// namespace soundcpu, so it coexists with the main emit's globals in one binary.
namespace soundcpu {
void recomp_trap(unsigned addr);
void recomp_hard_error(unsigned bank, unsigned addr);
void recomp_dispatch(z80::Cpu &cpu);
void recomp_set_resume_ctx(std::jmp_buf *ctx);
void recomp_set_sound_stop_t(unsigned long long t);
int  recomp_sound_stop_hit();
void recomp_set_psg_hook(void (*fn)(z80::Cpu &cpu));
}

using namespace z80;

// --- input: SDL keyboard -> System 1 input bytes (MAME system1_generic active-low layout;
// same mapping wbml_host uses — a pressed control clears its bit, 0xFF = idle) ---
enum GameAction {
    GA_P1_LEFT, GA_P1_RIGHT, GA_P1_UP, GA_P1_DOWN, GA_P1_BTN1, GA_P1_BTN2,
    GA_P2_LEFT, GA_P2_RIGHT, GA_P2_UP, GA_P2_DOWN, GA_P2_BTN1, GA_P2_BTN2,
    GA_COIN1, GA_COIN2, GA_START1, GA_START2, GA_SERVICE, GA_COUNT
};

inline void compute_input(uint32_t actions, uint8_t &p1, uint8_t &p2, uint8_t &system)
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

inline uint32_t key_to_action(SDL_Scancode sc)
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

// --- driver-side recomp runtime glue (the emit declares these; we define them) ---
static uint32_t g_actions = 0;   // pressed game actions

// Scripted input for headless demo/test runs: WBML_SCRIPT="frame:ACTION:frames,..."
// presses ACTION for `frames` game-frames starting at `frame` (~60 frames/s). Lets a
// run script coin/start/etc. deterministically without a keyboard (e.g. coin at 5s,
// start at 8s, then free play). ACTION names: LEFT RIGHT UP DOWN BTN1 BTN2 COIN1
// COIN2 START1 START2 SERVICE.
struct ScriptEv { long frame; uint32_t action; long dur; };
static std::vector<ScriptEv> g_script;
static uint32_t action_bit(const std::string &n) {
    if (n == "LEFT")   return 1u<<GA_P1_LEFT;   if (n == "RIGHT")  return 1u<<GA_P1_RIGHT;
    if (n == "UP")     return 1u<<GA_P1_UP;     if (n == "DOWN")   return 1u<<GA_P1_DOWN;
    if (n == "BTN1")   return 1u<<GA_P1_BTN1;   if (n == "BTN2")   return 1u<<GA_P1_BTN2;
    if (n == "COIN1")  return 1u<<GA_COIN1;     if (n == "COIN2")  return 1u<<GA_COIN2;
    if (n == "START1") return 1u<<GA_START1;    if (n == "START2") return 1u<<GA_START2;
    if (n == "SERVICE")return 1u<<GA_SERVICE;
    return 0;
}
static void load_script() {
    const char *s = getenv("WBML_SCRIPT");
    if (!s) return;
    std::string spec(s);
    size_t i = 0;
    while (i < spec.size()) {
        size_t c = spec.find(',', i); if (c == std::string::npos) c = spec.size();
        std::string tok = spec.substr(i, c - i); i = c + 1;
        size_t c1 = tok.find(':'); if (c1 == std::string::npos) continue;
        size_t c2 = tok.find(':', c1 + 1); if (c2 == std::string::npos) c2 = tok.size();
        long fr = atol(tok.substr(0, c1).c_str());
        std::string act = tok.substr(c1 + 1, c2 - c1 - 1);
        long dur = atol(tok.substr(c2 + 1).c_str());
        uint32_t bit = action_bit(act);
        if (bit && dur > 0) g_script.push_back({fr, bit, dur});
    }
}
static std::jmp_buf g_stop;      // main-CPU abort (frames done / quit / trap)
static std::jmp_buf g_resume;    // main-CPU redirect (handler tail-jump / transfer)
static std::jmp_buf g_sstop;     // sound-CPU abort (trap / hard error)
static std::jmp_buf g_sresume;   // sound-CPU redirect (interrupt delivery / stop yield)
static int g_stop_reason = 0;          // 1 = frames done / quit, 2 = trap
static runtime::System1 *g_s1 = nullptr;
static Cpu *g_cpu = nullptr;
static Cpu *g_scpu = nullptr;
static int g_target_frames = 0;
static runtime::System1 *g_bank_s1 = nullptr;
static unsigned bank_fn() { return g_bank_s1 ? (unsigned)g_bank_s1->prog_bank : 0; }

void recomp_trace(unsigned) {}
void recomp_trap(unsigned addr)
{
    std::fprintf(stderr, "TRAP at %04X (PC=%04X SP=%04X T=%llu)\n", addr, g_cpu->PC.w,
                 g_cpu->SP.w, (unsigned long long)g_cpu->m_tstates);
    g_stop_reason = 2; longjmp(g_stop, 1);
}
// PROMPT rule 2: a dispatch to an address with no recompiled code is a hard error
// naming (bank, addr). Never reached in a full run (every target is seeded).
void recomp_hard_error(unsigned bank, unsigned addr)
{
    std::fprintf(stderr, "FATAL: dispatch to unrecompiled code (bank=%u, addr=0x%04X); "
                         "add %u:%04X to seeds/wbml.txt and recompile. "
                         "[cpuPC=%04X T=%llu SP=%04X]\n", bank, addr, bank, addr,
                 g_cpu->PC.w, (unsigned long long)g_cpu->m_tstates, g_cpu->SP.w);
    g_stop_reason = 2; longjmp(g_stop, 1);
}

// Sound-CPU platform hooks (namespace soundcpu — the sound emit's own copies).
namespace soundcpu {
void recomp_trap(unsigned addr)
{
    std::fprintf(stderr, "SOUND TRAP at %04X (PC=%04X SP=%04X T=%llu)\n", addr,
                 g_scpu->PC.w, g_scpu->SP.w, (unsigned long long)g_scpu->m_tstates);
    g_stop_reason = 2; longjmp(g_sstop, 1);
}
void recomp_hard_error(unsigned bank, unsigned addr)
{
    std::fprintf(stderr, "SOUND FATAL: dispatch to unrecompiled code (bank=%u, addr=0x%04X); "
                         "add 0:%04X to seeds/sound.txt and recompile.\n", bank, addr, addr);
    g_stop_reason = 2; longjmp(g_sstop, 1);
}
}

// --- SDL3 video state (the frame hook renders from these) ---
static SDL_Renderer *g_ren = nullptr;
static SDL_Texture  *g_tex = nullptr;
static runtime::VideoRenderer *g_vr = nullptr;
static std::vector<uint32_t> *g_argb = nullptr;
static FILE *g_record = nullptr;           // --record PATH: dump raw ARGB8888 frames
static size_t g_last_nonblack = 0;
static int    g_frame_done = 0;

static void render_video()
{
    runtime::VideoInputs in;
    in.vram         = g_s1->videoram().data();
    in.palette      = g_s1->palette_ram().data();
    in.spriteram    = g_s1->sprite_ram().data();
    in.tiles        = g_s1->tiles().data();
    in.lookup_proms = g_s1->lookup_proms().data();
    in.color_proms  = g_s1->color_proms().data();
    in.sprites      = g_s1->sprites().data();
    g_vr->render(in);
    const uint32_t* rgb = g_vr->rgb();
    size_t nonblack = 0;
    for (size_t i = 0; i < g_argb->size(); ++i) {
        if (rgb[i]) ++nonblack;
        (*g_argb)[i] = 0xFF000000u | (rgb[i] & 0xFFFFFFu);   // rgb() is 0x00RRGGBB; SDL wants ARGB8888
    }
    g_last_nonblack = nonblack;
    if (g_record) std::fwrite(g_argb->data(), 4, g_argb->size(), g_record);   // --record: raw ARGB8888 frame
    SDL_UpdateTexture(g_tex, nullptr, g_argb->data(),
                      runtime::VideoRenderer::W * static_cast<int>(sizeof(uint32_t)));
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_tex, nullptr, nullptr);
    SDL_RenderPresent(g_ren);
}

// Called by the recomp runtime at each vblank boundary, BEFORE the IRQ handler runs
// (recomp_boundary -> frame_hook, then IRQ delivery), so the video reflects the
// end-of-frame state — matching the interpreter host's presentation point.
static void frame_hook(unsigned long frame_idx, unsigned long long)
{
    // dev: dump sprite RAM (0x800) at a target frame (WBML_SPRAM_FRAME / WBML_SPRAM_OUT)
    static long spram_frame = getenv("WBML_SPRAM_FRAME") ? atol(getenv("WBML_SPRAM_FRAME")) : -1;
    if (spram_frame >= 0 && (long)frame_idx == spram_frame && g_s1) {
        const char *o = getenv("WBML_SPRAM_OUT");
        if (o) { FILE *f = fopen(o, "wb"); if (f) { fwrite(g_s1->sprite_ram().data(), 1, g_s1->sprite_ram().size(), f); fclose(f); } }
    }
    SDL_Event ev;
    bool quit = false;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_EVENT_QUIT) quit = true;
        else if (ev.type == SDL_EVENT_KEY_DOWN) { if (!ev.key.repeat) { uint32_t a = key_to_action(ev.key.scancode); if (a) g_actions |= a; } }
        else if (ev.type == SDL_EVENT_KEY_UP)   { uint32_t a = key_to_action(ev.key.scancode); if (a) g_actions &= ~a; }
    }
    for (const auto &e : g_script) {
        if ((long)frame_idx >= e.frame && (long)frame_idx < e.frame + e.dur) g_actions |= e.action;
        else g_actions &= ~e.action;
    }
    compute_input(g_actions, g_s1->input_p1, g_s1->input_p2, g_s1->input_system);
    if (g_tex) render_video();
    g_frame_done = static_cast<int>(frame_idx) + 1;
    if (quit) { g_stop_reason = 1; longjmp(g_stop, 1); }
    if (g_target_frames > 0 && g_frame_done >= g_target_frames) { g_stop_reason = 1; longjmp(g_stop, 1); }
}

static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                 std::istreambuf_iterator<char>());
}

// ---------------------------------------------------------------------------
// Audio: PSG sample generation + resampler + ring buffer + SDL3 playback
// ---------------------------------------------------------------------------

// PSG writes are logged (not applied immediately) and applied to the chips at
// base-unit granularity — see generate_psg(). psgaudio achieves the same
// ordering by construction (it regenerates the mix after every sound-CPU step).
struct PsgWrite { unsigned long long t; int chip; uint8_t val; };

static std::vector<PsgWrite> g_psg_log;
static size_t g_psg_apply = 0;        // log prefix already applied to the chips
static size_t g_psg_writes = 0;       // total PSG writes (metric)
static std::vector<int32_t> g_mix;    // 1 MHz mix samples
static unsigned long long g_next_psg_t = 0;   // sound-CPU T of the next base unit
static runtime::Sn76489a g_sn[2];

// 48 kHz output ring buffer (producer: emulator thread; consumer: SDL audio cb).
struct Ring {
    std::vector<int16_t> buf;
    size_t cap = 0, head = 0, count = 0;
    std::mutex mx;
    std::condition_variable cv;
    void init(size_t n) { cap = n; buf.assign(n, 0); }
    void push(const int16_t *d, size_t n) {           // paces on headroom; drops if starving
        std::unique_lock<std::mutex> lk(mx);
        for (size_t i = 0; i < n; i++) {
            buf[head] = d[i];
            head = (head + 1) % cap;
            if (count < cap) count++;
        }
        cv.notify_all();
    }
    size_t pop(int16_t *d, size_t n) {
        std::unique_lock<std::mutex> lk(mx);
        size_t got = 0;
        while (got < n && count > 0) {
            d[got++] = buf[(head + cap - count) % cap];
            count--;
        }
        return got;
    }
    size_t filled() { std::unique_lock<std::mutex> lk(mx); return count; }
    void wait_room(size_t n, int ms) {
        std::unique_lock<std::mutex> lk(mx);
        cv.wait_for(lk, std::chrono::milliseconds(ms), [&]{ return cap - count >= n; });
    }
};
static Ring g_ring;
static SDL_AudioStream *g_audio = nullptr;
static unsigned g_underruns = 0;
static unsigned g_audio_cbs = 0;

static const int    AUDIO_RATE   = 48000;
static const double MIX_RATE     = 1000000.0;
static const size_t FRAME_SAMPLES = (size_t)(66560 / 4 * AUDIO_RATE / 1000000) + 2;  // ~799
static const size_t RING_CAP      = AUDIO_RATE / 4;    // 0.25 s
static const size_t PREROLL       = AUDIO_RATE / 10;   // open the device at 0.1 s buffered

static void SDLCALL audio_cb(void *, SDL_AudioStream *stream, int additional, int)
{
    // SDL3 stream fill callback: supply `additional` bytes (silence on underrun).
    int done = 0;
    int16_t tmp[1024];
    while (done < additional) {
        int want = std::min(additional - done, (int)sizeof(tmp));
        size_t got = g_ring.pop(tmp, (size_t)want / 2);
        if (got * 2 < (size_t)want) {
            std::memset((uint8_t *)tmp + got * 2, 0, (size_t)want - got * 2);
            g_underruns++;
        }
        SDL_PutAudioStreamData(stream, tmp, want);
        done += want;
    }
    g_audio_cbs++;
}

// Incremental resampler (linear 1 MHz -> 48 kHz — identical math to psgaudio:
// pos advances by MIX_RATE/AUDIO_RATE per output sample, i1 clamped at the end).
static double g_res_pos = 0.0;
static size_t g_mix_off = 0;          // compaction offset into g_mix
static std::vector<int16_t> g_out_all;   // full 48 kHz output (headless --wav mode)
static bool g_collect_all = false;

static void emit_out_sample(double v)
{
    double rv = llround(v);
    if (rv >  32767) rv =  32767;
    if (rv < -32768) rv = -32768;
    int16_t s = (int16_t)rv;
    if (g_collect_all) g_out_all.push_back(s);
    else               g_ring.push(&s, 1);
}

static void resample_produce()
{
    const double step = MIX_RATE / AUDIO_RATE;
    // Leave one sample of lookahead while live (the frontier sample needs mix[i+1]);
    // the final drain (resample_drain) handles the clamped tail exactly like psgaudio.
    while (g_res_pos + 1.0 < (double)(g_mix.size() - g_mix_off)) {
        size_t i0 = (size_t)g_res_pos + g_mix_off;
        double frac = g_res_pos - std::floor(g_res_pos);
        double v = g_mix[i0] * (1.0 - frac) + g_mix[i0 + 1] * frac;
        emit_out_sample(v);
        g_res_pos += step;
    }
    // Compact the consumed prefix so an unbounded interactive run doesn't grow forever.
    if (g_mix_off > 1u << 20) {
        g_mix.erase(g_mix.begin(), g_mix.begin() + (long)g_mix_off);
        g_res_pos -= (double)g_mix_off;
        g_mix_off = 0;
    }
}

static void resample_drain()   // tail: produce the clamped remainder (psgaudio-exact)
{
    const double step = MIX_RATE / AUDIO_RATE;
    while (g_res_pos < (double)(g_mix.size() - g_mix_off)) {
        size_t i0 = (size_t)g_res_pos + g_mix_off;
        size_t i1 = (i0 + 1 < g_mix.size()) ? i0 + 1 : i0;
        double frac = g_res_pos - std::floor(g_res_pos);
        double v = g_mix[i0] * (1.0 - frac) + g_mix[i1] * frac;
        emit_out_sample(v);
        g_res_pos += step;
    }
}

static void generate_psg()
{
    // Apply every pending PSG write before ticking. psgaudio applies writes as
    // they execute and DEFERS tick generation to instruction boundaries (it
    // regenerates after every interpreter step), so a write is visible to every
    // base unit generated after its instruction — including base units between
    // the instruction start and the write point. The per-instruction hook
    // (soundcpu::recomp_set_psg_hook, called at the emit's icheck = the previous
    // instruction's end boundary) reproduces that exactly; the earlier lazy
    // "write T <= base unit" rule lagged writes by up to one base unit, which
    // desynchronized the PSG's internal state (noise-LFSR resets, envelope
    // steps) and shifted the audio ~1 base unit per write.
    while (g_psg_apply < g_psg_log.size()) {
        g_sn[g_psg_log[g_psg_apply].chip].write(g_psg_log[g_psg_apply].val);
        g_psg_apply++;
    }
    while (g_next_psg_t <= g_scpu->m_tstates) {
        int s0 = g_sn[0].sample_tick();   // sn[0]: 1 tick per base unit (1 MHz)
        g_sn[1].sample_tick();            // sn[1]: tick 1 of 2   (2 MHz)
        int s1 = g_sn[1].sample_tick();   // sn[1]: tick 2 of 2
        g_mix.push_back((s0 + s1) / 2);   // MAME gain 0.50 each
        g_next_psg_t += 4;                // 4 sound-CPU T-states per base unit
    }
    // Compact the applied PSG-write prefix.
    if (g_psg_apply > 1u << 16) {
        g_psg_log.erase(g_psg_log.begin(), g_psg_log.begin() + (long)g_psg_apply);
        g_psg_apply = 0;
    }
}

// The per-instruction PSG hook: runs at every sound-CPU instruction boundary
// (the emit's icheck), exactly where psgaudio regenerates (after each step).
static void psg_hook(z80::Cpu &) { generate_psg(); }

// --- bounded-segment runners (the emit's co-scheduling T-state stop) ---

// Run the recompiled MAIN CPU until m_tstates >= bound (or abort/quit).
static void run_main_segment(unsigned long long bound)
{
    recomp_set_sound_stop_t(bound);
    for (;;) {
        if (setjmp(g_stop) == 1) return;              // frames done / quit / trap
        if (setjmp(g_resume) != 0) {
            if (recomp_sound_stop_hit()) return;      // bound reached
            recomp_dispatch(*g_cpu);                  // handler tail-jump: re-dispatch
            continue;
        }
        recomp_dispatch(*g_cpu);
        // native return from dispatch (a RET unwound to the driver): re-dispatch
    }
}

// Run the recompiled SOUND CPU until m_tstates >= bound (or abort).
static void run_sound_segment(unsigned long long bound)
{
    soundcpu::recomp_set_sound_stop_t(bound);
    for (;;) {
        if (setjmp(g_sstop) == 1) return;             // trap / hard error
        if (setjmp(g_sresume) != 0) {
            if (soundcpu::recomp_sound_stop_hit()) return;   // bound reached
            soundcpu::recomp_dispatch(*g_scpu);       // interrupt delivery: re-dispatch
            continue;
        }
        soundcpu::recomp_dispatch(*g_scpu);
    }
}

// --- WAV output (16-bit mono PCM; same layout as psgaudio) ---
static void put_u16(std::vector<uint8_t> &v, uint16_t x) { v.push_back(x & 0xff); v.push_back((x >> 8) & 0xff); }
static void put_u32(std::vector<uint8_t> &v, uint32_t x) { put_u16(v, x & 0xffff); put_u16(v, (x >> 16) & 0xffff); }
static void put_tag(std::vector<uint8_t> &v, const char *t) { for (int i = 0; i < 4; i++) v.push_back((uint8_t)t[i]); }

static bool write_wav(const std::string &path, const std::vector<int16_t> &s, uint32_t rate)
{
    uint32_t data_size = (uint32_t)s.size() * 2;
    std::vector<uint8_t> w;
    w.reserve(44 + data_size);
    put_tag(w, "RIFF"); put_u32(w, 36 + data_size); put_tag(w, "WAVE");
    put_tag(w, "fmt "); put_u32(w, 16);
    put_u16(w, 1); put_u16(w, 1); put_u32(w, rate); put_u32(w, rate * 2);
    put_u16(w, 2); put_u16(w, 16);
    put_tag(w, "data"); put_u32(w, data_size);
    for (auto x : s) put_u16(w, (uint16_t)x);
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fwrite(w.data(), 1, w.size(), f);
    fclose(f);
    return true;
}

int main(int argc, char **argv)
{
    // --- CLI ---
    int frames = 0;                       // > 0 = headless run
    std::string wav_path;                 // --wav PATH: dump the 48 kHz mono WAV
    std::string record_path;              // --record PATH: dump raw ARGB8888 frames (for ffmpeg)
    bool no_audio = false;                // --no-audio: never open the SDL audio device
    for (int i = 1; i < argc; i++) {
        std::string a(argv[i]);
        if (a == "--wav" && i + 1 < argc) wav_path = argv[++i];
        else if (a.rfind("--wav=", 6) == 0) wav_path = a.substr(6);
        else if (a == "--record" && i + 1 < argc) record_path = argv[++i];
        else if (a.rfind("--record=", 9) == 0) record_path = a.substr(9);
        else if (a == "--no-audio") no_audio = true;
        else frames = std::atoi(a.c_str());
    }
    g_target_frames = frames;
    const bool headless = frames > 0;
    g_collect_all = !wav_path.empty();    // --wav collects the full output in memory
    load_script();

    auto opcodes = load_file("build/import/main_opcodes.bin");
    auto data    = load_file("build/import/main_data.bin");
    auto tiles   = load_file("build/import/tiles.bin");
    auto sprites = load_file("build/import/sprites.bin");
    auto cproms  = load_file("build/import/color_proms.bin");
    auto lproms  = load_file("build/import/lookup_proms.bin");
    auto sound   = load_file("build/import/sound.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000) {
        std::fprintf(stderr,
            "wbml_host_recompiled: SKIP - no staged images in build/import (run romimport); "
            "a skip is not a pass\n");
        return 77;
    }
    if (sound.size() != 0x8000) {
        std::fprintf(stderr, "wbml_host_recompiled: SKIP - no staged sound.bin (run romimport)\n");
        return 77;
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "wbml_host_recompiled: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* win = SDL_CreateWindow("Wonder Boy in Monster Land (recompiled)", 512, 224, 0);
    if (!win) { std::fprintf(stderr, "CreateWindow: %s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
    if (!ren) { std::fprintf(stderr, "CreateRenderer: %s\n", SDL_GetError()); SDL_DestroyWindow(win); SDL_Quit(); return 1; }
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                         runtime::VideoRenderer::W, runtime::VideoRenderer::H);
    g_ren = ren; g_tex = tex;

    runtime::VideoRenderer vr; g_vr = &vr;
    std::vector<uint32_t> argb(static_cast<size_t>(runtime::VideoRenderer::W) *
                               runtime::VideoRenderer::H);
    g_argb = &argb;

    if (!record_path.empty()) {
        g_record = std::fopen(record_path.c_str(), "wb");
        if (!g_record) { std::fprintf(stderr, "cannot open --record %s\n", record_path.c_str()); return 1; }
    }

    // --- main CPU (recompiled emit, this TU) ---
    runtime::System1 s1; g_s1 = &s1; g_bank_s1 = &s1;
    s1.load_program(data, opcodes);
    s1.load_video(tiles, lproms, cproms, sprites);
    s1.reset();
    z80::Bus bus = s1.make_bus();
    Cpu cpu(&bus); g_cpu = &cpu;
    cpu.reset();
    cpu.m_sys1_quirk = true;   // System 1 LS161 adjust_cycles quirk

    recomp_set_frame_period(66560);
    recomp_set_frame_hook(frame_hook);
    recomp_set_resume_ctx(&g_resume);
    recomp_set_bank_fn(bank_fn);

    // --- sound CPU (recompiled emit, namespace soundcpu) + PSG devices ---
    // The sound memory map mirrors SoundSubsystem / MAME sound_map: ROM 0x0000-0x7fff
    // (data reads only — the code is recompiled), RAM 0x8000-0x87ff (mirror 0x1800),
    // PSG writes 0xa000/0xc000 (mirror 0x1fff), latch read 0xe000 (mirror 0x1fff).
    // The latch value and the PPI OBF ack are owned by System1 (sound_latch /
    // ppi_obf_a), so the handshake with the main CPU's PPI is the real one.
    std::vector<uint8_t> s_ram(0x800, 0);
    g_sn[0].reset(); g_sn[1].reset();
    z80::Bus sbus;
    sbus.data_read = [&](uint16_t a)->uint8_t {
        if (a < 0x8000) return sound[a];                       // ROM (data view)
        if (a >= 0xe000) { s1.ppi_obf_a = 1; return s1.sound_latch; }  // latch + pc6 ack
        if ((a & 0x6000) == 0) return s_ram[a & 0x7ff];        // RAM
        return 0xff;                                           // SN (write-only)
    };
    sbus.data_write = [&](uint16_t a, uint8_t v){
        if ((a & 0x8000) && (a & 0x6000) == 0) { s_ram[a & 0x7ff] = v; return; }
        if ((a & 0xe000) == 0xa000 || (a & 0xe000) == 0xc000) {
            // Log the write with its T-state; generate_psg() applies it to the chip
            // at base-unit granularity (psgaudio-equivalent ordering).
            g_psg_log.push_back({ g_scpu->m_tstates, (a & 0xe000) == 0xa000 ? 0 : 1, v });
            g_psg_writes++;
            return;
        }
    };
    sbus.opcode_read = sbus.data_read;
    sbus.io_read     = [](uint16_t){ return 0xff; };
    sbus.io_write    = [](uint16_t, uint8_t){};
    sbus.irq_vector  = [](){ return 0xff; };

    Cpu scpu(&sbus); g_scpu = &scpu;
    scpu.reset();
    scpu.m_sys1_quirk = false;         // plain Z80 @ 4 MHz
    scpu.set_nmi(z80::CLEAR_LINE);
    scpu.set_irq(z80::CLEAR_LINE);
    soundcpu::recomp_set_resume_ctx(&g_sresume);
    soundcpu::recomp_set_psg_hook(psg_hook);   // psgaudio-exact tick generation

    // Main-CPU -> sound-CPU wiring (same semantics as psgaudio / SoundSubsystem):
    // PA write -> System1 sets sound_latch + OBF=0 (NMI pulse via the port-C status
    // composite); PC write -> sound_control composite -> bit7 drives the NMI line.
    s1.on_soundport_write = [&](uint8_t) { /* latch + OBF handled by System1 */ };
    s1.on_sound_control   = [&](uint8_t d) {
        scpu.set_nmi((d & 0x80) ? z80::CLEAR_LINE : z80::ASSERT_LINE);
    };

    g_ring.init(RING_CAP);
    g_mix.reserve((size_t)(headless ? frames : 4096) * (66560 / 4) + 16);

    // --- co-scheduled game loop (earliest-T, mirrors tools/psgaudio) ---
    const uint64_t FRAME_PERIOD = 66560;   // 4 MHz main CPU, 260*64us frame
    // soundirq: MAME configure_scanline(first_vpos=32, increment=64) fires at vpos
    // 32, 96, 160, 224 (4x/frame). Each scanline = 64us = 256 main-CPU T-states.
    const uint64_t SOUNDIRQ_TS[4] = { 32*256, 96*256, 160*256, 224*256 };

    bool audio_live = false;         // SDL audio device open + pacing active
    bool audio_dead = no_audio || headless;   // never open (headless / --no-audio)
    unsigned pace_timeouts = 0;
    int  frame_idx = 0;
    uint64_t frame_base = 0;

    while (g_stop_reason == 0) {
        // Pacing: open the audio device at PREROLL buffered samples, then throttle
        // the emulator on ring headroom so the audio clock drives playback. If the
        // device never consumes (e.g. SDL's dummy audio driver), disable pacing
        // after a few timeouts rather than hanging.
        if (!audio_dead && !audio_live) {
            if (g_ring.filled() >= PREROLL || pace_timeouts > 4) {
                SDL_AudioSpec spec{};
                spec.format = SDL_AUDIO_S16;
                spec.channels = 1;
                spec.freq = AUDIO_RATE;
                g_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                                    &spec, audio_cb, nullptr);
                if (g_audio) {
                    audio_live = true;
                    SDL_ResumeAudioStreamDevice(g_audio);
                    std::fprintf(stderr, "audio: device open @%dHz (ring %zu samples)\n",
                                 AUDIO_RATE, RING_CAP);
                } else {
                    std::fprintf(stderr, "audio: SDL_OpenAudioData failed: %s (running silent)\n",
                                 SDL_GetError());
                    audio_dead = true;
                }
            }
        }
        if (audio_live) {
            size_t before = g_ring.filled();
            g_ring.wait_room(2 * FRAME_SAMPLES, 250);
            if (g_ring.filled() == before && g_audio_cbs == 0 && ++pace_timeouts > 8) {
                std::fprintf(stderr, "audio: device not consuming — disabling pacing\n");
                SDL_DestroyAudioStream(g_audio); g_audio = nullptr;
                audio_live = false; audio_dead = true;
            }
        }

        uint64_t vblank_end = frame_base + FRAME_PERIOD;
        int soundirq_idx = 0;
        while ((cpu.m_tstates < vblank_end || scpu.m_tstates < vblank_end) && g_stop_reason == 0)
        {
            uint64_t next_soundirq = (soundirq_idx < 4) ? (frame_base + SOUNDIRQ_TS[soundirq_idx])
                                                        : (uint64_t)-1;
            uint64_t next_main  = cpu.m_tstates;
            uint64_t next_sound = scpu.m_tstates;
            uint64_t next_cpu   = (next_sound <= next_main) ? next_sound : next_main;

            if (next_soundirq <= next_cpu) {
                scpu.set_irq(z80::ASSERT_LINE);
                soundirq_idx++;
                continue;
            }
            if (next_sound <= next_main) {
                // Sound CPU first (ties to sound, as psgaudio). Bound the segment by
                // main's next-instruction point (mainT+1 — an instruction starting
                // exactly at mainT runs, the psgaudio tie rule) AND by the next PSG
                // base unit (keeps PSG-write/sample ordering exact). NOTE: a bound
                // of 0 would DISABLE the emit's stop (g_sound_stop_t==0 = off), so
                // clamp — g_next_psg_t is only legitimately 0 before the first
                // generate_psg() (base unit 0 ticks with the first segment).
                unsigned long long bound = next_main + 1;
                if (g_next_psg_t > 0 && g_next_psg_t < bound) bound = g_next_psg_t;
                run_sound_segment(bound);
                generate_psg();
            } else {
                // Main CPU first: it runs while mainT < sndT, bounded by sndT.
                run_main_segment(next_sound ? next_sound : 1);
                generate_psg();   // no-op unless the sound CPU's T crossed a base unit
            }
        }
        if (g_stop_reason != 0) break;

        // End of frame: the emit delivers the main vblank IRQ internally at the
        // frame boundary (frame hook + IRQ); clear the sound IRQ line as psgaudio
        // does (the soundirq window is frame-relative, auto-acknowledged).
        scpu.set_irq(z80::CLEAR_LINE);

        frame_base = vblank_end;
        frame_idx = g_frame_done;
        if (audio_live) { resample_produce(); }
        if (!headless && (frame_idx % 600) == 0 && frame_idx > 0)
            std::fprintf(stderr, "frame %d  T=%llu  psg_writes=%zu  mix=%zu\n",
                         frame_idx, (unsigned long long)cpu.m_tstates, g_psg_writes, g_mix.size());
        if (headless && g_target_frames > 0 && frame_idx >= g_target_frames) break;
    }

    // --- drain + report ---
    generate_psg();
    resample_drain();

    int32_t peak = 0; double sumsq = 0; size_t nonzero = 0;
    {
        const auto &o = g_out_all;
        for (auto s : o) {
            if (s) nonzero++;
            peak = std::max(peak, std::abs((int)s));
            sumsq += (double)s * s;
        }
    }
    double rms = g_out_all.empty() ? 0 : std::sqrt(sumsq / g_out_all.size());

    std::printf("wbml_host_recompiled: ran %d frames, final PC=%04X tstates=%llu, "
                "last frame non-black px=%zu, fallback_steps=%lu\n",
                g_frame_done, cpu.PC.w, (unsigned long long)cpu.m_tstates,
                g_last_nonblack, recomp_fallback_count());
    std::printf("  sound: soundT=%llu PC=%04X psg_writes=%zu mix=%zu out=%zu peak=%d rms=%.1f "
                "underruns=%u audio=%s\n",
                (unsigned long long)scpu.m_tstates, scpu.PC.w, g_psg_writes, g_mix.size(),
                g_out_all.size(), peak, rms, g_underruns,
                audio_live ? "live" : (audio_dead ? "off" : "open"));

    if (!wav_path.empty()) {
        if (write_wav(wav_path, g_out_all, AUDIO_RATE))
            std::printf("  wrote %s (%zu samples @%dHz)\n", wav_path.c_str(),
                        g_out_all.size(), AUDIO_RATE);
        else { std::fprintf(stderr, "cannot write %s\n", wav_path.c_str()); }
    }
    if (g_record) { std::fclose(g_record); g_record = nullptr;
        std::printf("  wrote %s (raw ARGB8888 %dx%d, %zu frames)\n", record_path.c_str(),
                    runtime::VideoRenderer::W, runtime::VideoRenderer::H, g_frame_done); }
    if (getenv("PSG_LOG")) {   // TEMP (audio-fidelity debug): (sound-CPU T, chip, val)
        FILE *f = fopen(getenv("PSG_LOG"), "w");
        if (f) { for (auto &e : g_psg_log) fprintf(f, "%llu %d %u\n", e.t, e.chip, e.val); fclose(f); }
        else std::fprintf(stderr, "cannot write PSG_LOG %s\n", getenv("PSG_LOG"));
    }
    if (g_psg_writes == 0) {
        std::printf("  WARN: silent output (sound CPU produced no PSG activity)\n");
    }

    if (g_audio) { SDL_DestroyAudioStream(g_audio); }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return (g_stop_reason == 2) ? 1 : 0;
}