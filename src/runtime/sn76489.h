// SN76489A Programmable Sound Generator (wbml's PSG variant).
//
// Replicates MAME's sn76496_base_device configured as sn76489a_device:
//   feedbackmask=0x10000, whitenoise taps 0x04/0x08, negate=false, mono,
//   clockdivider=8, ncr=false, sega=true.
// sega=true effects (vs TI default): initial selected register is 3 (not 0), and a
// zero tone-frequency register yields period 0x400 (not 0).
//
// The chip is clocked from the sound subsystem at the device sample rate (clock/2);
// each sample_tick() applies MAME sound_stream_update's per-sample logic (the /8 clock
// divider, the three tone counters, the 15-bit noise LFSR, and the summed output).
// State accessors exist so the emulation can be compared against MAME bit-for-bit.
#pragma once

#include <cstdint>

namespace runtime {

class Sn76489a {
public:
    void reset();

    // Register write from the sound CPU (8-bit data bus).
    void write(uint8_t data);

    // Advance one sample at the device sample rate; returns the mono output sample.
    int sample_tick();

    // --- verification state accessors (mirror MAME save_item fields) ---
    const int32_t *registers()    const { return m_register; }
    int            last_register() const { return m_last_register; }
    uint32_t       rng()          const { return m_RNG; }
    const int32_t *period()       const { return m_period; }
    const int32_t *count()        const { return m_count; }
    const int32_t *chan_output()  const { return m_output; }
    const int32_t *volume()       const { return m_volume; }
    int32_t        current_clock() const { return m_current_clock; }

private:
    bool in_noise_mode() const { return (m_register[6] & 4) != 0; }

    int32_t  m_vol_table[16];
    int32_t  m_register[8];
    int32_t  m_last_register;
    int32_t  m_volume[4];
    uint32_t m_RNG;
    int32_t  m_current_clock;
    int32_t  m_period[4];
    int32_t  m_count[4];
    int32_t  m_output[4];

    // SN76489A variant constants
    static constexpr int32_t FEEDBACK_MASK  = 0x10000;
    static constexpr int32_t WHITENOISE_TAP1 = 0x04;
    static constexpr int32_t WHITENOISE_TAP2 = 0x08;
    static constexpr int32_t CLOCK_DIVIDER   = 8;
    static constexpr int32_t MAX_OUTPUT      = 0x7fff;
};

} // namespace runtime