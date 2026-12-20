// System 1 board runtime core — implementation. See system1.h.
// Memory map per MAME system1.cpp: system1_map (program/data), banked_decrypted
// _opcodes_map (opcode fetches), system1_ppi_io_map (I/O). Banking per
// machine_start + bank0c_custom_w.

#include "system1.h"
#include <cstring>
#include <cstdio>

namespace runtime {

System1::System1()
    : prog_data_(0x20000, 0x00), prog_opcodes_(0x20000, 0x00),
      work_ram_(0x1000, 0x00), sprite_ram_(0x800, 0x00), palette_ram_(0x800, 0x00),
      videoram_(0x4000, 0x00), mixer_collide_(0x40, 0x00), sprite_collide_(0x400, 0x00)
{
}

void System1::load_program(const std::vector<uint8_t> &prog_data,
                           const std::vector<uint8_t> &prog_opcodes)
{
    prog_data_ = prog_data;
    prog_opcodes_ = prog_opcodes;
}

void System1::load_video(const std::vector<uint8_t> &tiles,
                         const std::vector<uint8_t> &lookup_proms,
                         const std::vector<uint8_t> &color_proms,
                         const std::vector<uint8_t> &sprites)
{
    tiles_ = tiles;
    lookup_proms_ = lookup_proms;
    color_proms_ = color_proms;
    sprites_ = sprites;
}

void System1::reset()
{
    std::fill(work_ram_.begin(), work_ram_.end(), 0);
    std::fill(sprite_ram_.begin(), sprite_ram_.end(), 0);
    std::fill(palette_ram_.begin(), palette_ram_.end(), 0);
    std::fill(videoram_.begin(), videoram_.end(), 0);
    std::fill(mixer_collide_.begin(), mixer_collide_.end(), 0);
    std::fill(sprite_collide_.begin(), sprite_collide_.end(), 0);
    prog_bank = 0;
    videoram_bank = 0;
    sound_latch = 0;
    videomode = 0;
    sound_control = 0;
}

// CPU address in 0x0000-0xBFFF -> maincpu region offset.
// 0x0000-0x7FFF = fixed bank0; 0x8000-0xBFFF = banked (4 x 0x4000 at region+0x10000).
uint32_t System1::prog_region_addr(uint16_t a) const
{
    if (a < 0x8000) return a;
    return 0x10000u + (uint32_t)prog_bank * 0x4000u + (uint32_t)(a - 0x8000);
}

uint8_t System1::data_read(uint16_t a)
{
    if (a < 0xC000) return prog_data_[prog_region_addr(a)];
    if (a < 0xD000) return work_ram_[a - 0xC000];
    if (a < 0xD800) return sprite_ram_[a - 0xD000];
    if (a < 0xE000) return palette_ram_[a - 0xD800];
    if (a < 0xF000) {
        // video RAM window: offset |= 0x1000 * ((videoram_bank>>1) % 4)
        uint32_t off = (a - 0xE000) | (0x1000u * ((uint32_t)(videoram_bank >> 1) & 3u));
        return videoram_[off & 0x3FFF];
    }
    // collision space (mixer 0xF000-, sprite 0xF800-): reads return the summary
    // (minimal for now; refined against MAME traces in later M1 stages)
    if (a < 0xF400) return mixer_collide_[(a - 0xF000) & 0x3F];
    if (a < 0xF800) return 0x00;             // mixer collision reset (write-only) region
    if (a < 0xFC00) return sprite_collide_[(a - 0xF800) & 0x3FF];
    return 0x00;                              // sprite collision reset / unmapped
}

void System1::data_write(uint16_t a, uint8_t v)
{
    if (a < 0xC000) { prog_data_[prog_region_addr(a)] = v; return; }  // ROM write (ignored by HW, harmless here)
    if (a < 0xD000) { work_ram_[a - 0xC000] = v; return; }
    if (a < 0xD800) { sprite_ram_[a - 0xD000] = v; return; }
    if (a < 0xE000) { palette_ram_[a - 0xD800] = v; return; }
    if (a < 0xF000) {
        uint32_t off = (a - 0xE000) | (0x1000u * ((uint32_t)(videoram_bank >> 1) & 3u));
        videoram_[off & 0x3FFF] = v;
        return;
    }
    // collision reset writes (0xF400-0xF7FF mixer, 0xFC00+ sprite) — minimal
}

uint8_t System1::opcode_read(uint16_t a)
{
    if (a < 0xC000) return prog_opcodes_[prog_region_addr(a)];
    if (a < 0xD000) return work_ram_[a - 0xC000];
    if (a < 0xD800) return sprite_ram_[a - 0xD000];
    if (a < 0xE000) return palette_ram_[a - 0xD800];
    return 0x00;   // 0xE000+ unmapped in the opcode space
}

uint8_t System1::io_read(uint16_t a)
{
    a &= 0x1f;
    if (a < 0x04) return input_p1;
    if (a < 0x08) return input_p2;
    if (a < 0x0c) return input_system;
    if (a < 0x10) return (a & 0x01) ? dip_swb : dip_swa;  // MAME: 0x0C/0x0E->SWA, 0x0D/0x0F->SWB (bit0 select)
    if (a < 0x14) return dip_swb;       // 0x10-0x13 SWB (DIP1)
    return ppi_read(a - 0x14);          // 0x14-0x17: 8255 PPI (PA/PB/PC/control)
}

void System1::io_write(uint16_t a, uint8_t v)
{
    a &= 0x1f;
    if (a >= 0x14 && a <= 0x17) { ppi_write(a - 0x14, v); return; }  // 8255 PPI
    // input/DIP ports are read-only
}

// 8255 PPI direction for PA(0)/PB(1): control bit 0x10 (PA) / 0x02 (PB); 1=input.
// Mirrors MAME i8255_device::port_mode (MODE_OUTPUT=0, MODE_INPUT=1).
int System1::ppi_port_mode(int port) const
{
    if (port == 0) return (ppi_control & 0x10) ? 1 : 0;
    if (port == 1) return (ppi_control & 0x02) ? 1 : 0;
    return 0;
}

uint8_t System1::ppi_read(int port)
{
    const int ga_mode = (ppi_control & 0x60) >> 5;   // group A: 0=mode0, 1=mode1, 2/3=mode2
    const bool gb_mode1 = (ppi_control & 0x04) != 0; // group B mode 1
    switch (port)
    {
    case 0: // PA
        if (ga_mode == 0)
            return ppi_port_mode(0) == 0 ? ppi_output[0] : 0x00;  // out: latch; in: pin(0)
        if (ga_mode == 2) {
            uint8_t d = ppi_input_a;                              // read_mode2: input latch
            ppi_ibf_a = 0; ppi_intr_a = 0; ppi_input_a = 0;        // clear IBF/INTR/input
            return d;
        }
        return ppi_output[0]; // mode 1 (unused by wbml)
    case 1: // PB
        if (!gb_mode1)
            return ppi_port_mode(1) == 0 ? ppi_output[1] : 0x00;
        return ppi_output[1];
    case 2: // PC — upper (group A) / lower (group B) halves
    {
        uint8_t data = 0, mask = 0;
        int b_mask = 0x0f;
        if (ga_mode == 0) {
            if ((ppi_control & 0x08) == 0) data |= ppi_output[2] & 0xf0;  // upper out
            else mask |= 0xf0;                                            // upper in
        } else if (ga_mode == 2) {
            b_mask = 0x07;                                                // MODE_2: PA status bits
            data |= ppi_intr_a ? 0x08 : 0x00;
            data |= ppi_inte2 ? 0x10 : 0x00;
            data |= ppi_ibf_a ? 0x20 : 0x00;
            data |= ppi_inte1 ? 0x40 : 0x00;
            data |= ppi_obf_a ? 0x80 : 0x00;
        }
        if (!gb_mode1) {
            if ((ppi_control & 0x01) == 0) data |= ppi_output[2] & b_mask;  // lower out
            else mask |= b_mask;                                            // lower in
        }
        if (mask) data |= 0x00;  // input pins not wired on this board -> 0
        return data;
    }
    default: // control register read-back
        return ppi_control;
    }
}

void System1::ppi_write(int port, uint8_t data)
{
    const int ga_mode = (ppi_control & 0x60) >> 5;
    const bool gb_mode1 = (ppi_control & 0x04) != 0;
    switch (port)
    {
    case 0: // PA -> soundport_w
        if (ga_mode == 0) {
            if (ppi_port_mode(0) == 0) { ppi_output[0] = data; sound_latch = data; if (on_soundport_write) on_soundport_write(data); }
        } else if (ga_mode == 2) {
            ppi_output[0] = data; sound_latch = data;   // write_mode2: latch + out_pa_cb
            if (on_soundport_write) on_soundport_write(data);
            // MAME write_mode2: set_obf(PORT_A,0) then set_intr(PORT_A,0). OBF=0 here is
            // what pulses the sound NMI (port-C status bit7) until the sound CPU reads the
            // latch and its pc6 ack restores OBF=1 (wired via on_latch_read_ack). The main
            // CPU's vblank port-C READ still sees OBF=1 because the ack lands first.
            // MAME write_mode2 clears OBF here; the sound CPU's latch-read ack (pc6) then
            // restores it to 1. When NO sound subsystem is attached (e.g. the M1 parity gate)
            // there is no ack, so keep the M1 approximation — OBF=1, its steady state at every
            // port-C read. Clearing it un-acked would flip the vblank port-C read's OBF bit and
            // diverge work-RAM parity. With the sound subsystem present, model the real handshake.
            if (on_soundport_write) ppi_obf_a = 0;
            ppi_intr_a = 0;
        }
        break;
    case 1: // PB -> videomode_w (program bank latch)
        if (!gb_mode1 && ppi_port_mode(1) == 0) {
            ppi_output[1] = data; videomode = data; prog_bank = (data & 0x0C) >> 2;
        }
        break;
    case 2: // PC -> output_pc / sound_control_w (video RAM window)
        ppi_output[2] = data; sound_control = data; videoram_bank = data;
        if (on_sound_control)
        {
            // MAME i8255 output_pc() in group-A MODE_2 hands out_pc_callback (which
            // drives sound_control_w) the port-A STATUS composite
            //   INTR<<3 | IBF<<5 | OBF<<7 | (written & 0x07),
            // NOT the raw byte the CPU wrote. sound_control_w reads bit7 (OBF) as the
            // sound-CPU NMI, so passing the raw 0x01 (bit7=0) held the NMI asserted
            // forever; MAME's OBF=1/IBF=1 composite toggles it. Low 3 bits (the
            // videoram-bank field) are identical either way.
            uint8_t pc_val = (uint8_t)((ppi_intr_a ? 0x08 : 0) | (ppi_ibf_a ? 0x20 : 0)
                                     | (ppi_obf_a ? 0x80 : 0) | (data & 0x07));
            on_sound_control(pc_val);
        }
        break;
    default: // control: mode-set (0x80) or BSR (port-C bit set/reset)
        if (data & 0x80) {
            // MAME set_mode (force flags are ams40489-only -> false here):
            ppi_control = data;
            ppi_output[0] = 0; ppi_ibf_a = 0; ppi_obf_a = 1; ppi_inte1 = 0; ppi_inte2 = 0;
            if (ppi_port_mode(0) == 0) { sound_latch = 0; ppi_ibf_a = 1; } // PA out: cb(0), IBF=1
            else sound_latch = 0x00;                                       // tri_pa=0x00
            ppi_output[1] = 0;
            if (ppi_port_mode(1) == 0) { videomode = 0; prog_bank = 0; }   // PB out: cb(0)
            else { videomode = 0x40; prog_bank = (0x40 & 0x0C) >> 2; }     // tri_pb=0x40
            ppi_output[2] = 0; sound_control = 0; videoram_bank = 0;       // clear PC latch
        }
        // BSR (port C bit set/reset) unused by wbml — ignore
        break;
    }
}

uint8_t System1::irq_vector()
{
    // IM2 vector low byte comes from the data bus during IRQ ack. WBML's main CPU
    // uses IM2 with the vector driven by hardware; exact source refined in the
    // interrupt stage. Return 0xFF (open bus) for now.
    return 0xFF;
}

z80::Bus System1::make_bus()
{
    z80::Bus b;
    b.data_read   = [this](uint16_t a){ return data_read(a); };
    b.data_write  = [this](uint16_t a, uint8_t v){ data_write(a, v); };
    b.opcode_read = [this](uint16_t a){ return opcode_read(a); };
    b.io_read     = [this](uint16_t a){ return io_read(a); };
    b.io_write    = [this](uint16_t a, uint8_t v){ io_write(a, v); };
    b.irq_vector  = [this](){ return irq_vector(); };
    // System 1 VRAM FIXST halt: the main Z80 clock is stopped on every VRAM
    // access until the next FIXST edge (every 16 CPU cycles, offset 8). MAME
    // models it in videoram_r/videoram_w via adjust_icount; we reproduce the
    // exact wait = 16 - ((total_cycles - 8) % 16) here. See system1_v.cpp.
    b.mem_wait = [](uint16_t a, uint64_t t) -> uint64_t {
        if (a >= 0xE000 && a < 0xF000) {
            const uint64_t per = 16, off = 8;
            return per - ((t - off) % per);
        }
        return 0;
    };
    return b;
}

} // namespace runtime
