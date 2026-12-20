// System 1 board runtime core — the machine model the recompiled/interpreted
// main CPU runs against. M1 stage 1 (PROMPT-recompd §7).
//
// Models the wbml (sys2xb) board's memory map exactly as MAME's system1.cpp:
//   - program ROM (MC-8123 decrypted: separate opcode + data views, banked)
//   - work RAM, sprite RAM, palette RAM, video RAM (8 pages, banked window)
//   - mixer/sprite collision RAM, sound latch, 8255 PPI I/O, DIP/input ports
//   - program bank latch from the PPI port-B "videomode" write (bits 3-2)
//
// The Z80 core's Bus (data/opcode/io reads+writes) is wired to this model via
// make_bus(). Device behaviour that must match MAME bit-for-bit (collision
// summary, sound-latch handshake, input) is stubbed/minimal here and refined
// against MAME traces in later M1 stages.
#pragma once

#include <cstdint>
#include <vector>
#include <functional>
#include "../z80/z80_core.h"

namespace runtime {

class System1 {
public:
    System1();

    // Load the staged import images (from tools/romimport). prog_data / prog_opcodes
    // are the 0x20000 MC-8123-decrypted maincpu region (data view / opcode view).
    void load_program(const std::vector<uint8_t> &prog_data,
                      const std::vector<uint8_t> &prog_opcodes);

    // Load the staged video PROM images (M2). tiles = 8x8 3bpp character ROM
    // ("tiles" region, 0x18000); lookup_proms = 0x100 priority/transparent PROM;
    // color_proms = 3x 256x4 palette PROMs (0x300); sprites = sprite generator ROM.
    void load_video(const std::vector<uint8_t> &tiles,
                    const std::vector<uint8_t> &lookup_proms,
                    const std::vector<uint8_t> &color_proms,
                    const std::vector<uint8_t> &sprites);

    // Power-on reset (registers are the Z80 core's job; this resets board state).
    void reset();

    // --- address-space access (wired into the Z80 Bus) ---
    uint8_t data_read(uint16_t a);
    void    data_write(uint16_t a, uint8_t v);
    uint8_t opcode_read(uint16_t a);
    uint8_t io_read(uint16_t a);
    void    io_write(uint16_t a, uint8_t v);
    uint8_t irq_vector();   // vector byte presented on IRQ acknowledge

    // Build a z80::Bus bound to this board.
    z80::Bus make_bus();

    // --- board state (for tests / later device modelling) ---
    int  prog_bank = 0;        // program ROM bank (videomode bits 3-2)
    int  videoram_bank = 0;    // video RAM window bank (sound-control byte)
    uint8_t sound_latch = 0;   // last byte written to the sound latch (PPI PA)
    uint8_t videomode = 0;     // PPI PB
    uint8_t sound_control = 0; // PPI PC
    // M3 sound routing: the board forwards the PPI PA (sound latch) and PC (sound
    // control / NMI) writes to the sound subsystem via these callbacks. A machine
    // sets them to drive SoundSubsystem; left null the board behaves exactly as in
    // M1/M2 (sound_latch / sound_control fields still updated), so existing gates
    // are unaffected.
    std::function<void(uint8_t)> on_soundport_write;
    std::function<void(uint8_t)> on_sound_control;
    // 8255 PPI (I/O 0x14-0x17). Control register + output latches; reads return
    // the mode-correct port value (output latch or input pin) like MAME's i8255.
    uint8_t ppi_control = 0;          // control word (mode-set by the game)
    uint8_t ppi_output[3] = {0,0,0};  // output latches PA/PB/PC
    // Group A mode-2 (PA strobe) status — MAME i8255 semantics:
    int  ppi_ibf_a = 0;      // PA input-buffer-full (set_mode sets 1 when PA is output)
    int  ppi_obf_a = 1;      // PA output-buffer-full (set_mode/pc6-ack set 1; PA-write clears)
    int  ppi_inte1 = 0;      // PA interrupt enable 1
    int  ppi_inte2 = 0;      // PA interrupt enable 2
    int  ppi_intr_a = 0;     // PA interrupt request
    uint8_t ppi_input_a = 0; // PA input latch (mode 2)

    // input state (default: no buttons, DIPs as configured)
    uint8_t input_p1 = 0xFF, input_p2 = 0xFF, input_system = 0xFF;
    uint8_t dip_swa = 0xFE, dip_swb = 0xFF;  // MAME wbml: SWA DIPs default 0xFE; SWB (no DIPs) reads 0xFF

    // raw region access for tests
    const std::vector<uint8_t>& work_ram() const { return work_ram_; }
    const std::vector<uint8_t>& sprite_ram() const { return sprite_ram_; }
    const std::vector<uint8_t>& palette_ram() const { return palette_ram_; }
    const std::vector<uint8_t>& videoram() const { return videoram_; }
    // video PROM images (M2 renderer inputs)
    const std::vector<uint8_t>& tiles() const { return tiles_; }
    const std::vector<uint8_t>& lookup_proms() const { return lookup_proms_; }
    const std::vector<uint8_t>& color_proms() const { return color_proms_; }
    const std::vector<uint8_t>& sprites() const { return sprites_; }

private:
    std::vector<uint8_t> prog_data_;     // 0x20000 data-decrypted
    std::vector<uint8_t> prog_opcodes_;  // 0x20000 opcode-decrypted
    std::vector<uint8_t> work_ram_;      // 0x1000  (0xC000-0xCFFF)
    std::vector<uint8_t> sprite_ram_;    // 0x800   (0xD000-0xD7FF)
    std::vector<uint8_t> palette_ram_;   // 0x800   (0xD800-0xDFFF)
    std::vector<uint8_t> videoram_;      // 0x4000  (8 pages x 0x800)
    std::vector<uint8_t> mixer_collide_; // 0x40    (0xF000-0xF3FF)
    std::vector<uint8_t> sprite_collide_;// 0x400   (0xF800-0xFBFF)
    // video PROM images (M2)
    std::vector<uint8_t> tiles_;         // 0x18000 8x8 3bpp character ROM
    std::vector<uint8_t> lookup_proms_;  // 0x100   priority/transparent lookup
    std::vector<uint8_t> color_proms_;   // 0x300   3x 256x4 palette PROMs
    std::vector<uint8_t> sprites_;       // sprite generator ROM

    // program ROM access: region offset from a CPU address in 0x0000-0xBFFF
    uint32_t prog_region_addr(uint16_t a) const;
    // 8255 PPI. port: 0=PA,1=PB,2=PC,3=control. Mode/direction from ppi_control.
    uint8_t ppi_read(int port);
    void    ppi_write(int port, uint8_t data);
    int     ppi_port_mode(int port) const;   // 0=output, 1=input (PA/PB only)
};

} // namespace runtime
