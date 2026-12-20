// SN76489A PSG — replicates MAME sn76496_base_device (sn76489a_device variant) verbatim.
// See sn76489.h for the variant constants. Logic copied from MAME 0.264
// src/devices/sound/sn76496.cpp (device_start / write / sound_stream_update).
#include "sn76489.h"

namespace runtime {

void Sn76489a::reset() {
    for (int i = 0; i < 4; i++) m_volume[i] = 0;
    m_last_register = 3;                       // sega-style PSG: reg 3 selected at reset
    for (int i = 0; i < 8; i += 2) { m_register[i] = 0; m_register[i + 1] = 0x0; }
    for (int i = 0; i < 4; i++) { m_output[i] = 0; m_period[i] = 0; m_count[i] = 0; }
    m_RNG = FEEDBACK_MASK;
    m_output[3] = m_RNG & 1;
    m_current_clock = CLOCK_DIVIDER - 1;

    // Volume table (gain=0): 2 dB steps down from MAX_OUTPUT/4; index 15 = mute.
    double out = MAX_OUTPUT / 4;               // 8191.0
    for (int i = 0; i < 15; i++) {
        if (out > MAX_OUTPUT / 4) m_vol_table[i] = MAX_OUTPUT / 4;
        else                      m_vol_table[i] = (int32_t)out;
        out /= 1.258925412;                    // 10^(2/20)
    }
    m_vol_table[15] = 0;
}

void Sn76489a::write(uint8_t data) {
    int n, r, c;
    if (data & 0x80) {
        r = (data & 0x70) >> 4;
        m_last_register = r;
        // (NCR-style LFSR reset does not apply to the SN76489A)
        m_register[r] = (m_register[r] & 0x3f0) | (data & 0x0f);
    } else {
        r = m_last_register;
    }
    c = r >> 1;
    switch (r) {
        case 0: case 2: case 4:                // tone frequency
            if ((data & 0x80) == 0) m_register[r] = (m_register[r] & 0x0f) | ((data & 0x3f) << 4);
            if (m_register[r] != 0) m_period[c] = m_register[r];   // sega=true
            else                    m_period[c] = 0x400;
            if (r == 4) {
                // noise mirrors tone 2 when noise mode bits == 3
                if ((m_register[6] & 0x03) == 0x03) m_period[3] = m_period[2] << 1;
            }
            break;
        case 1: case 3: case 5: case 7:        // volume
            m_volume[c] = m_vol_table[data & 0x0f];
            if ((data & 0x80) == 0) m_register[r] = (m_register[r] & 0x3f0) | (data & 0x0f);
            break;
        case 6:                                // noise frequency / mode
        {
            if ((data & 0x80) == 0) m_register[r] = (m_register[r] & 0x3f0) | (data & 0x0f);
            n = m_register[6];
            m_period[3] = ((n & 3) == 3) ? (m_period[2] << 1) : (1 << (5 + (n & 3)));
            m_RNG = FEEDBACK_MASK;             // ncr=false: reset LFSR on reg-6 write
            break;
        }
    }
    // (MAME's READY-line timer/handler omitted — it does not affect audio or chip state)
}

int Sn76489a::sample_tick() {
    if (m_current_clock > 0) {
        m_current_clock--;                     // not yet due for a divided-clock tick
    } else {
        m_current_clock = CLOCK_DIVIDER - 1;

        // tone channels 0,1,2: divide-by-period square waves
        for (int i = 0; i < 3; i++) {
            m_count[i]--;
            if (m_count[i] <= 0) { m_output[i] ^= 1; m_count[i] = m_period[i]; }
        }
        // noise channel 3: 15-bit LFSR
        m_count[3]--;
        if (m_count[3] <= 0) {
            bool t1 = (m_RNG & WHITENOISE_TAP1) != 0;
            bool t2 = (m_RNG & WHITENOISE_TAP2) != 0;   // ncr=false => compared against 0
            if (t1 != (t2 && in_noise_mode())) { m_RNG >>= 1; m_RNG |= FEEDBACK_MASK; }
            else                               { m_RNG >>= 1; }
            m_output[3] = m_RNG & 1;
            m_count[3] = m_period[3];
        }
    }

    // mono sum of the enabled channels' volumes (negate=false)
    int out = ((m_output[0] != 0) ? m_volume[0] : 0)
            + ((m_output[1] != 0) ? m_volume[1] : 0)
            + ((m_output[2] != 0) ? m_volume[2] : 0)
            + ((m_output[3] != 0) ? m_volume[3] : 0);
    return out;
}

} // namespace runtime