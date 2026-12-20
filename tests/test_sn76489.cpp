// SN76489A PSG unit test — verifies the recomp replication against the chip's
// documented behaviour + MAME's sn76496 algorithm (the values below are derived
// from the SN76489A spec / MAME's volume table, not from the code under test, so
// a transcription bug in sn76489.cpp fails this gate).
//
// Falsifiable: breaking the volume table, the sega freq-0 -> 0x400 rule, the noise
// LFSR reset, or the clock divider changes these results and the test exits 1.
#include <cstdio>
#include <cstdint>
#include "runtime/sn76489.h"

static int g_fail = 0;
static int g_checks = 0;

static void check(bool cond, const char *what) {
    g_checks++;
    if (!cond) { g_fail++; printf("FAIL: %s\n", what); }
}
static void check_eq(int got, int want, const char *what) {
    g_checks++;
    if (got != want) { g_fail++; printf("FAIL: %s (got %d / 0x%X, want %d / 0x%X)\n", what, got, got, want, want); }
}

// Select PSG register r with the low 4 data bits (D7=1 write).
static inline uint8_t sel(int r, int low4) { return (uint8_t)(0x80 | (r << 4) | (low4 & 0x0f)); }

int main() {
    using runtime::Sn76489a;

    // --- 1. reset state -------------------------------------------------------
    {
        Sn76489a p; p.reset();
        check_eq((int)p.rng(), 0x10000, "reset RNG = FEEDBACK_MASK");
        check_eq(p.last_register(), 3, "sega reset selects register 3");
        for (int i = 0; i < 8; i++) check_eq(p.registers()[i], 0, "reset register cleared");
        for (int i = 0; i < 4; i++) {
            check_eq(p.volume()[i], 0, "reset volume muted (0 gain)");
            check_eq(p.period()[i], 0, "reset period 0");
        }
        check_eq(p.current_clock(), 7, "reset clock divider preloaded (CLOCK_DIVIDER-1)");
    }

    // --- 2. volume table (D7=1 volume write to register 1 -> channel 0) -------
    {
        Sn76489a p; p.reset();
        p.write(sel(1, 0));   check_eq(p.volume()[0], 8191,  "vol 0 -> MAX_OUTPUT/4 (8191)");
        p.write(sel(1, 15));  check_eq(p.volume()[0], 0,     "vol 15 -> mute (0)");
        p.write(sel(1, 1));   check_eq(p.volume()[0], 6506,  "vol 1 -> 8191/1.2589 (6506)");
        // monotonic attenuation across the 15 audible steps
        int prev = 1 << 30; bool mono = true;
        for (int v = 0; v <= 14; v++) {
            p.write(sel(1, v));
            int cur = p.volume()[0];
            if (cur >= prev) mono = false;
            prev = cur;
        }
        check(mono, "volume table strictly attenuating for vol 0..14");
        p.write(sel(1, 15)); check_eq(p.volume()[0], 0, "vol 15 mute after attenuation sweep");
    }

    // --- 3. tone frequency -> period (10-bit, two writes) ---------------------
    {
        Sn76489a p; p.reset();
        // channel 0 = register 0. freq 0x200: low4=0x0 (write 0x80), high6=0x20 (write 0x20)
        p.write(sel(0, 0x0));
        p.write(0x20);                       // D7=0 -> high 6 bits << 4
        check_eq(p.registers()[0], 0x200, "tone reg 0 = 10-bit freq 0x200");
        check_eq(p.period()[0], 0x200, "tone ch0 period = freq");

        // sega rule: zero tone frequency yields period 0x400 (not 0)
        p.write(sel(0, 0x0));
        p.write(0x00);
        check_eq(p.registers()[0], 0x0, "tone reg 0 cleared");
        check_eq(p.period()[0], 0x400, "sega: zero tone freq -> period 0x400");
    }

    // --- 4. noise register -> period[3] + LFSR reset --------------------------
    {
        Sn76489a p; p.reset();
        // advance the LFSR so RNG != FEEDBACK_MASK, then a reg-6 write must reset it
        for (int i = 0; i < 64; i++) p.sample_tick();
        // write register 6 with mode bits n&3 == 1 -> period[3] = 1 << (5+1) = 64
        p.write(sel(6, 1));
        check_eq((int)p.rng(), 0x10000, "reg-6 write resets noise LFSR to FEEDBACK_MASK");
        check_eq(p.period()[3], 64, "noise mode 1 -> period[3] = 1<<(5+1) = 64");
        // mode n&3 == 2 -> 1 << 7 = 128
        p.write(sel(6, 2));
        check_eq(p.period()[3], 128, "noise mode 2 -> period[3] = 1<<(5+2) = 128");
    }

    // --- 5. sample output: enabled channel contributes its volume -------------
    {
        Sn76489a p; p.reset();
        p.write(sel(1, 0));                  // channel 0 volume = 8191, others muted
        int sum = 0;
        for (int i = 0; i < 7; i++) sum = p.sample_tick();   // clock divider draining
        check_eq(sum, 0, "no output while clock divider drains");
        sum = p.sample_tick();               // 8th tick: tone counter fires, output[0]=1
        check_eq(sum, 8191, "channel 0 enabled -> output sums its volume");
    }

    printf("%s: %d checks, %d failures\n", g_fail ? "SN76489 FAIL" : "SN76489 PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
