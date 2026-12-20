// psgaudio — generate audible audio from the co-scheduled sound CPU + 2x SN76489A.
//
// Time base (all confirmed from MAME system1.cpp / sn76496.cpp for wbml):
//   sound CPU   = SOUND_CLOCK/2 = 4 MHz          (its m_tstates drives the pipeline)
//   sn[0] clock = SOUND_CLOCK/4 = 2 MHz  -> stream rate clock/2 = 1 MHz
//   sn[1] clock = SOUND_CLOCK/2 = 4 MHz  -> stream rate clock/2 = 2 MHz
// So per PSG base unit (4 sound-CPU T-states = 1 us at 1 MHz):
//   sn[0].sample_tick() once, sn[1].sample_tick() twice.
// MAME routes each PSG at gain 0.50 into "mono", so the mix is (sn0 + sn1) / 2.
//   (The PSG output is unipolar — a sum of channel volumes — matching MAME's
//    sound_stream_update; the DC component is inaudible / AC-coupled on playback.)
// The 1 MHz mix is resampled to 48 kHz (linear interpolation, ratio 125:6) and
// written as a 16-bit mono WAV.
//
// Co-scheduling mirrors tools/soundrun: earliest-T interleaving of {main CPU,
// sound CPU, soundirq timer}. The main CPU supplies the sound latch (PPI PA) and
// sound control (PPI PC, NMI/mute); the sound CPU drives the PSG writes.
//
// Build (wired into the top-level CMakeLists):  cmake --build build --target psgaudio
// Run:  ./build/psgaudio build/import 300 build/import/psgaudio.wav
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>

#include "runtime/system1.h"
#include "runtime/sound.h"

static std::vector<uint8_t> load_rom(const std::string &path, size_t want = 0)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) { fprintf(stderr, "cannot open %s\n", path.c_str()); exit(2); }
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (want && buf.size() < want) { fprintf(stderr, "%s too small\n", path.c_str()); exit(2); }
    return buf;
}

static void put_u16(std::vector<uint8_t> &v, uint16_t x) { v.push_back(x & 0xff); v.push_back((x >> 8) & 0xff); }
static void put_u32(std::vector<uint8_t> &v, uint32_t x) { put_u16(v, x & 0xffff); put_u16(v, (x >> 16) & 0xffff); }
static void put_tag(std::vector<uint8_t> &v, const char *t) { for (int i = 0; i < 4; i++) v.push_back((uint8_t)t[i]); }

static bool write_wav(const std::string &path, const std::vector<int16_t> &s, uint32_t rate)
{
    uint32_t data_size = (uint32_t)s.size() * 2;
    std::vector<uint8_t> w;
    w.reserve(44 + data_size);
    put_tag(w, "RIFF"); put_u32(w, 36 + data_size); put_tag(w, "WAVE");
    put_tag(w, "fmt "); put_u32(w, 16);       // fmt chunk size
    put_u16(w, 1);                            // PCM
    put_u16(w, 1);                            // mono
    put_u32(w, rate);                         // sample rate
    put_u32(w, rate * 2);                     // byte rate
    put_u16(w, 2);                            // block align
    put_u16(w, 16);                           // bits per sample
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
    std::string romdir  = (argc > 1) ? argv[1] : "build/import";
    int frames          = (argc > 2) ? atoi(argv[2]) : 300;
    std::string outpath = (argc > 3) ? argv[3] : "build/import/psgaudio.wav";

    // ROM presence gate (SKIP like the other ROM-gated tools; a skip is not a pass).
    std::string op = romdir + "/main_opcodes.bin";
    std::ifstream probe(op, std::ios::binary);
    if (!probe) { fprintf(stderr, "SKIP - no staged ROMs in %s\n", romdir.c_str()); return 77; }

    auto opcodes = load_rom(op);
    auto data    = load_rom(romdir + "/main_data.bin");

    runtime::System1 sys;
    sys.load_program(data, opcodes);
    sys.reset();
    z80::Bus bus = sys.make_bus();
    z80::Cpu maincpu(&bus);
    maincpu.reset();
    maincpu.m_sys1_quirk = true;   // System 1 LS161 adjust_cycles quirk

    runtime::SoundSubsystem snd;
    snd.init(load_rom(romdir + "/sound.bin", 0x8000).data());
    snd.reset();

    size_t psg_writes = 0;
    // TEMP (audio-fidelity debug): PSG write log — (sound-CPU T, chip, val).
    static std::vector<std::pair<unsigned long long, std::pair<int,uint8_t>>> s_psg_log;
    snd.on_psg_write = [&](int chip, uint8_t d) {
        psg_writes++;
        s_psg_log.push_back({ snd.cpu().m_tstates, {chip, d} });
    };
    sys.on_soundport_write = [&](uint8_t d) { snd.soundport_write(d); };
    sys.on_sound_control   = [&](uint8_t d) { snd.sound_control(d); };
    snd.on_latch_read_ack  = [&]{ sys.ppi_obf_a = 1; };

    const uint64_t FRAME_PERIOD = 66560; // 4 MHz main CPU, 260*64us frame
    // soundirq: MAME configure_scanline(first_vpos=32, increment=64) fires at vpos
    // 32, 96, 160, 224 (4x/frame). Each scanline = 64us = 256 main-CPU T-states.
    const uint64_t SOUNDIRQ_TS[4] = { 32*256, 96*256, 160*256, 224*256 };

    // ---- PSG sample generation (1 MHz mix buffer) ----
    std::vector<int32_t> mix;
    mix.reserve((size_t)frames * (FRAME_PERIOD / 4) + 16);
    uint64_t next_psg_t = 0;   // sound-CPU T-state of the next PSG base unit
    auto generate_psg = [&]() {
        while (next_psg_t <= snd.cpu().m_tstates) {
            int s0 = snd.sn(0).sample_tick();   // sn[0]: 1 tick per base unit (1 MHz)
            snd.sn(1).sample_tick();            // sn[1]: tick 1 of 2   (2 MHz)
            int s1 = snd.sn(1).sample_tick();   // sn[1]: tick 2 of 2
            mix.push_back((s0 + s1) / 2);       // MAME gain 0.50 each
            next_psg_t += 4;                    // 4 sound-CPU T-states per base unit
        }
    };

    // ---- earliest-T co-scheduling of {main CPU, sound CPU, soundirq} ----
    for (int frame = 0; frame < frames; ++frame)
    {
        uint64_t frame_base  = (uint64_t)frame * FRAME_PERIOD;
        uint64_t next_vblank = frame_base + FRAME_PERIOD;
        int soundirq_idx = 0;

        while (maincpu.m_tstates < next_vblank || snd.cpu().m_tstates < next_vblank)
        {
            uint64_t next_soundirq = (soundirq_idx < 4) ? (frame_base + SOUNDIRQ_TS[soundirq_idx]) : (uint64_t)-1;
            uint64_t next_main  = maincpu.m_tstates;
            uint64_t next_sound = snd.cpu().m_tstates;
            uint64_t next_cpu   = (next_sound <= next_main) ? next_sound : next_main;

            if (next_soundirq <= next_cpu) {
                snd.cpu().set_irq(1 /*ASSERT_LINE*/);
                soundirq_idx++;
                continue;
            }
            if (next_sound <= next_main) {
                snd.step();
                generate_psg();
            } else {
                maincpu.step();
                generate_psg();   // no-op unless the sound CPU's T crossed a base unit
            }
        }
        maincpu.set_irq(1);       // vblank
        snd.cpu().set_irq(0);     // deassert the sound IRQ (auto-acknowledged)
    }
    generate_psg();   // drain any trailing base units

    // ---- resample 1 MHz -> 48 kHz (linear interpolation, ratio 125:6) ----
    const double IN_RATE = 1000000.0, OUT_RATE = 48000.0;
    std::vector<int16_t> out;
    out.reserve((size_t)(mix.size() * OUT_RATE / IN_RATE) + 16);
    double step = IN_RATE / OUT_RATE;   // input samples per output sample (~20.833)
    double pos = 0.0;
    while (pos < (double)mix.size()) {
        int i0 = (int)pos;
        int i1 = (i0 + 1 < (int)mix.size()) ? i0 + 1 : i0;
        double frac = pos - i0;
        double v = mix[i0] * (1.0 - frac) + mix[i1] * frac;
        double rv = llround(v);
        if (rv >  32767) rv =  32767;
        if (rv < -32768) rv = -32768;
        out.push_back((int16_t)rv);
        pos += step;
    }

    if (!write_wav(outpath, out, (uint32_t)OUT_RATE)) {
        fprintf(stderr, "cannot write %s\n", outpath.c_str());
        return 1;
    }
    if (getenv("PSG_LOG")) {   // TEMP (audio-fidelity debug): (sound-CPU T, chip, val)
        FILE *f = fopen(getenv("PSG_LOG"), "w");
        if (f) { for (auto &e : s_psg_log) fprintf(f, "%llu %d %u\n", e.first, e.second.first, e.second.second); fclose(f); }
        else fprintf(stderr, "cannot write PSG_LOG %s\n", getenv("PSG_LOG"));
    }

    // ---- measured metrics (fidelity is measured, not claimed) ----
    int nonzero = 0; int32_t peak = 0, lo = INT32_MAX, hi = INT32_MIN; double sumsq = 0;
    for (auto s : out) {
        if (s) nonzero++;
        peak = std::max(peak, std::abs((int)s));
        lo = std::min(lo, (int32_t)s); hi = std::max(hi, (int32_t)s);
        sumsq += (double)s * s;
    }
    double rms = out.empty() ? 0 : std::sqrt(sumsq / out.size());
    printf("psgaudio: %d frames, PSG writes=%zu\n", frames, psg_writes);
    printf("  mix=%zu samples @1MHz -> %zu samples @%.0fHz\n", mix.size(), out.size(), OUT_RATE);
    printf("  non-zero=%d  min=%d max=%d peak=%d rms=%.1f\n", nonzero, lo, hi, peak, rms);
    printf("  wrote %s\n", outpath.c_str());
    if (nonzero == 0) { printf("  WARN: silent output (sound CPU produced no audible PSG activity)\n"); return 1; }
    return 0;
}