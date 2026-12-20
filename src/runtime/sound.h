// System 1 sound subsystem (M3): sound CPU (Z80) + 2x SN76489A + sound latch.
//
// Mirrors MAME's system1_state sound hardware for wbml:
//   - Sound CPU: plain Z80 @ SOUND_CLOCK/2 = 4 MHz (no System-1 VRAM quirk — it never
//     touches VRAM). Program space (sound_map):
//       0x0000-0x7fff  ROM   (sound.bin, epr-11037.126)
//       0x8000-0x87ff  RAM   (mirror 0x1800)
//       0xa000         -> SN76489A[0] write   (mirror 0x1fff)
//       0xc000         -> SN76489A[1] write   (mirror 0x1fff)
//       0xe000         <- sound_data_r        (mirror 0x1fff): latch read + PPI PC6 ack
//   - Sound latch (generic_latch_8): main CPU writes it via PPI PA (soundport_w); the
//     sound CPU reads it at 0xe000. MAME's sound_data_r also toggles the 8255 PC6 ack
//     (pc6_w(0);pc6_w(1)) — surfaced here via on_latch_read_ack for System1 to apply.
//   - Sound control (PPI PC, sound_control_w): bit 7 drives the sound CPU NMI
//     (0 -> ASSERT, 1 -> CLEAR); bit 0 is mute; remaining bits -> videoram_bank.
//   - soundirq: MAME fires the sound CPU's IRQ (line 0, HOLD) on screen scanlines
//     32..64 ("32V, 96V, ... auto-acknowledged"). Timing is handled by the integrator.
#pragma once

#include <cstdint>
#include <vector>
#include <functional>
#include "../z80/z80_core.h"
#include "sn76489.h"

namespace runtime {

class SoundSubsystem {
public:
    static constexpr uint32_t SOUND_ROM_SIZE = 0x8000;
    static constexpr uint32_t SOUND_RAM_SIZE = 0x800;

    // Load the sound program ROM (sound.bin, 0x8000) and wire the sound-CPU bus.
    void init(const uint8_t *rom);
    void reset();

    // Main-CPU side (driven by System1's PPI):
    uint8_t soundport_write(uint8_t data);   // PPI PA write -> latch (returns latched value)
    void    sound_control(uint8_t data);      // PPI PC write -> NMI (bit7) [+ mute/videoram handled by System1]
    uint8_t soundport_value() const { return soundlatch_; }

    // Sound-CPU side:
    void    sn_write(int chip, uint8_t data); // sound CPU write to 0xa000/0xc000
    uint8_t sound_data_read();                // sound CPU read of 0xe000 (latch; fires ack callback)

    // Step the sound CPU one instruction. Returns false if it cannot step.
    void step();

    // Set when the sound CPU reads the latch (MAME toggles 8255 PC6 here). System1
    // uses this to reproduce the mode-2 PA handshake the main CPU observes.
    std::function<void()> on_latch_read_ack;

    // Set to observe every PSG register write (chip 0=sn1 @0xa000, 1=sn2 @0xc000,
    // data). Used by soundrun to compare the write sequence against MAME's WBML_SNLOG.
    std::function<void(int, uint8_t)> on_psg_write;

    // --- verification / audio accessors ---
    z80::Cpu&        cpu()          { return *sound_cpu_; }
    Sn76489a&        sn(int i)      { return sn_[i]; }
    const std::vector<uint8_t>& sound_ram() const { return sound_ram_; }
    bool nmi_asserted() const { return nmi_asserted_; }
    // MAME sound_control_w: machine().sound().system_mute((data ^ m_mute_xor) & 1) with
    // m_mute_xor = 0x01 (inverted bit0). Modeled here so a future audio-output comparison
    // can gate on it; it does not affect PSG register state or the write stream.
    bool muted() const { return muted_; }

private:
    uint8_t sound_read(uint16_t a);
    void    sound_write(uint16_t a, uint8_t v);
    uint8_t sound_opcode_read(uint16_t a);

    z80::Cpu   *sound_cpu_ = nullptr;
    z80::Bus    sound_bus_;
    std::vector<uint8_t> sound_rom_;   // 0x8000
    std::vector<uint8_t> sound_ram_;   // 0x800
    Sn76489a    sn_[2];
    uint8_t     soundlatch_ = 0;
    bool        nmi_asserted_ = false;
    bool        muted_ = false;
};

} // namespace runtime