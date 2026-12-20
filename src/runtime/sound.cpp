// System 1 sound subsystem — see sound.h. Sound-CPU memory map mirrors MAME's
// system1_state::sound_map; SN76489A + latch behaviour mirrors soundport_w /
// sound_data_r / sound_control_w. Logic replicated from MAME 0.264 system1.cpp.
#include "sound.h"
#include <algorithm>

namespace runtime {

void SoundSubsystem::init(const uint8_t *rom) {
    sound_rom_.assign(rom, rom + SOUND_ROM_SIZE);
    sound_ram_.assign(SOUND_RAM_SIZE, 0);

    sound_bus_.data_read   = [this](uint16_t a){ return sound_read(a); };
    sound_bus_.data_write  = [this](uint16_t a, uint8_t v){ sound_write(a, v); };
    sound_bus_.opcode_read = [this](uint16_t a){ return sound_read(a); };
    sound_bus_.io_read     = [](uint16_t){ return 0xff; };   // sound CPU uses no I/O ports
    sound_bus_.io_write    = [](uint16_t, uint8_t){};
    sound_bus_.irq_vector  = [](){ return 0xff; };            // refined once the sound IRQ mode is confirmed

    sound_cpu_ = new z80::Cpu(&sound_bus_);
}

void SoundSubsystem::reset() {
    sound_cpu_->reset();
    sound_cpu_->m_sys1_quirk = false;          // plain Z80 @ 4 MHz — never touches VRAM
    for (int i = 0; i < 2; i++) sn_[i].reset();
    std::fill(sound_ram_.begin(), sound_ram_.end(), 0);
    soundlatch_ = 0;
    nmi_asserted_ = false;
    sound_cpu_->set_nmi(z80::CLEAR_LINE);
    sound_cpu_->set_irq(z80::CLEAR_LINE);
}

uint8_t SoundSubsystem::sound_read(uint16_t a) {
    if (a < 0x8000) return sound_rom_[a];                 // 0x0000-0x7fff ROM
    if (a >= 0xe000) return sound_data_read();             // 0xe000-0xffff latch (mirror 0x1fff)
    if ((a & 0x6000) == 0) return sound_ram_[a & 0x7ff];   // 0x8000-0x9fff RAM (mirror 0x1800)
    return 0xff;                                           // 0xa000-0xdfff SN (write-only)
}

void SoundSubsystem::sound_write(uint16_t a, uint8_t v) {
    if ((a & 0x8000) && (a & 0x6000) == 0) { sound_ram_[a & 0x7ff] = v; return; }  // 0x8000-0x9fff
    if ((a & 0xe000) == 0xa000) { sn_write(0, v); return; }                         // 0xa000-0xbfff -> SN1
    if ((a & 0xe000) == 0xc000) { sn_write(1, v); return; }                         // 0xc000-0xdfff -> SN2
    // 0x0000-0x7fff (ROM) and 0xe000+ (latch) are not writable
}

uint8_t SoundSubsystem::sound_data_read() {
    if (on_latch_read_ack) on_latch_read_ack();   // MAME: m_ppi8255->pc6_w(0); pc6_w(1)
    return soundlatch_;
}

void SoundSubsystem::sn_write(int chip, uint8_t data) {
    if (on_psg_write) on_psg_write(chip, data);
    sn_[chip].write(data);
}

uint8_t SoundSubsystem::soundport_write(uint8_t data) {
    soundlatch_ = data;                            // MAME: m_soundlatch->write(data) (+ perfect_quantum in integrator)
    return soundlatch_;
}

void SoundSubsystem::sound_control(uint8_t data) {
    // bit 7 drives the sound CPU NMI (0 -> assert, 1 -> clear). bit 0 is the global mute,
    // inverted via MAME's m_mute_xor = 0x01: system_mute((data ^ 0x01) & 1). videoram_bank
    // (the remaining bits) is handled by System1.
    nmi_asserted_ = !(data & 0x80);
    sound_cpu_->set_nmi(nmi_asserted_ ? z80::ASSERT_LINE : z80::CLEAR_LINE);
    muted_ = (data ^ 0x01) & 1;
}

void SoundSubsystem::step() {
    sound_cpu_->step();
}

} // namespace runtime