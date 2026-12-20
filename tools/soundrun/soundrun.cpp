// soundrun — run the main Z80 (System1) and the sound Z80 + 2x SN76489A together
// under a simple time-stepped scheduler, then dump the sound-CPU / PSG state.
//
// Both CPUs are 4 MHz (master/5 and sound/2), so in real time their T-state
// counters advance together; the main CPU's VRAM wait-states mean it is halted
// while the sound CPU keeps executing. We keep the two m_tstates balanced, which
// reproduces that concurrency: whenever the main CPU advances (including wait
// states) the sound CPU is stepped until it catches up.
//
// This is a structural/functional harness for M3: it proves the sound CPU boots
// and executes sound.bin and reports its state + PSG register writes. Cycle-exact
// parity against MAME's scheduler is a later refinement.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <vector>
#include <functional>
#include <map>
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

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <romdir> [frames] [soundirq]\n", argv[0]);
        return 2;
    }
    std::string romdir = argv[1];
    int frames = (argc > 2) ? atoi(argv[2]) : 1;
    int use_soundirq = (argc > 3) ? atoi(argv[3]) : 0;

    auto opcodes = load_rom(romdir + "/main_opcodes.bin");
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

    // Route the board's PPI PA/PC writes into the sound subsystem.
    int latch_writes = 0, ctrl_writes = 0, ctrl_nmi_assert = 0; uint8_t last_latch = 0;
    std::vector<uint8_t> ctrl_vals;
    std::vector<uint16_t> ctrl_pcs;
    std::vector<uint8_t> latch_vals;
    std::vector<std::pair<int,uint8_t>> psg_writes;
    // PSG write log in MAME WBML_SNLOG's exact format (2x u64 = {seq, chip<<8|data})
    // so the recomp's PSG output can be diffed byte-for-byte against MAME's.
    FILE *psg_out = getenv("PSGWRITES_OUT") ? fopen(getenv("PSGWRITES_OUT"), "wb") : nullptr;
    uint64_t psg_seq = 0;
    snd.on_psg_write = [&](int chip, uint8_t d){
        psg_writes.push_back({chip,d});
        if (psg_out) { uint64_t rec[2] = { psg_seq++, (uint64_t)((chip<<8)|d) }; fwrite(rec, sizeof(uint64_t), 2, psg_out); }
    };
    sys.on_soundport_write = [&](uint8_t d) { snd.soundport_write(d); latch_writes++; last_latch = d; latch_vals.push_back(d); };
    sys.on_sound_control   = [&](uint8_t d) { snd.sound_control(d); ctrl_writes++; if (!(d & 0x80)) ctrl_nmi_assert++; ctrl_vals.push_back(d); ctrl_pcs.push_back(maincpu.PC.w); };
    // MAME sound_data_r does pc6_w(0);pc6_w(1) -> the port-A ack restores OBF=1 after the
    // PA write cleared it. Mirror that so the next port-C write sees OBF=1 (NMI cleared).
    snd.on_latch_read_ack = [&]{ sys.ppi_obf_a = 1; };

    const uint64_t FRAME_PERIOD = 66560; // 4 MHz main CPU, 260*64us frame
    // soundirq: MAME configure_scanline(first_vpos=32, increment=64) fires at vpos
    // 32, 96, 160, 224 (4x/frame). Each scanline = 64us = 256 main-CPU T-states.
    const uint64_t SOUNDIRQ_TS[4] = { 32*256, 96*256, 160*256, 224*256 };

    std::map<uint16_t, uint64_t> pc_hist;   // sound-CPU PC sampling histogram
    uint64_t irq_steps = 0, nmi_steps = 0;  // steps spent in the IRQ / NMI handlers

    for (int frame = 0; frame < frames; ++frame)
    {
        uint64_t frame_base  = (uint64_t)frame * FRAME_PERIOD;
        uint64_t next_vblank = frame_base + FRAME_PERIOD;
        int soundirq_idx = 0;

        // MAME-style earliest-T interleaving of {main CPU, sound CPU, soundirq
        // timer}. The old loop stepped the main CPU then burst-ran the sound CPU
        // to "catch up", and compared the soundirq against an absolute threshold
        // that was never reset per frame — so from frame 1 onward all four
        // soundirqs fired at the frame boundary instead of at vpos 32/96/160/224.
        // Now every actor is due at a known T and the earliest one runs first.
        while (maincpu.m_tstates < next_vblank || snd.cpu().m_tstates < next_vblank)
        {
            uint64_t next_soundirq = (use_soundirq && soundirq_idx < 4)
                ? (frame_base + SOUNDIRQ_TS[soundirq_idx]) : (uint64_t)-1;
            uint64_t next_main  = maincpu.m_tstates;
            uint64_t next_sound = snd.cpu().m_tstates;
            uint64_t next_cpu   = (next_sound <= next_main) ? next_sound : next_main;

            if (next_soundirq <= next_cpu)
            {
                snd.cpu().set_irq(1 /*ASSERT_LINE*/);
                soundirq_idx++;
                continue;
            }

            if (next_sound <= next_main)
            {
                snd.step();
                uint16_t spc = snd.cpu().PC.w;
                pc_hist[spc]++;
                if (spc >= 0x0038 && spc <= 0x0047) irq_steps++;
                else if (spc >= 0x0066 && spc <= 0x007E) nmi_steps++;
            }
            else
            {
                maincpu.step();
            }
        }
        // vblank: main CPU IRQ 1
        maincpu.set_irq(1);
        // deassert the sound IRQ (auto-acknowledged by its handler)
        snd.cpu().set_irq(0);
    }

    printf("  sound CPU handler activity: IRQ-handler steps=%llu  NMI-handler steps=%llu\n",
           (unsigned long long)irq_steps, (unsigned long long)nmi_steps);
    printf("  sound CPU top PCs (sampling histogram):\n");
    {
        std::vector<std::pair<uint16_t, uint64_t>> sorted(pc_hist.begin(), pc_hist.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b){ return a.second > b.second; });
        uint64_t total = 0; for (const auto &p : sorted) total += p.second;
        for (size_t i = 0; i < sorted.size() && i < 15; ++i)
            printf("    0x%04X : %8llu (%.1f%%)\n", sorted[i].first, (unsigned long long)sorted[i].second,
                   100.0 * (double)sorted[i].second / (double)(total ? total : 1));
    }

    auto &c = snd.cpu();
    printf("sound CPU state after %d frame(s):\n", frames);
    printf("  PC =%04X  AF=%04X BC=%04X DE=%04X HL=%04X\n",
           c.PC.w, c.AF.w, c.BC.w, c.DE.w, c.HL.w);
    printf("  IX=%04X IY=%04X SP=%04X  I=%02X R=%02X IM=%d IFF1=%d IFF2=%d halted=%d\n",
           c.IX.w, c.IY.w, c.SP.w, c.I, c.R, c.IM, c.IFF1, c.IFF2, c.halted);
    printf("  sound T-states = %llu (main = %llu)\n",
           (unsigned long long)c.m_tstates, (unsigned long long)maincpu.m_tstates);

    printf("  sound RAM 0x8000..0x803F:");
    for (int i = 0; i < 64; ++i) printf(" %02X", snd.sound_ram()[i]);
    printf("\n");

    for (int i = 0; i < 2; ++i) {
        auto &sn = snd.sn(i);
        printf("  SN%d: reg[0..7] =", i);
        for (int r = 0; r < 8; ++r) printf(" %02X", sn.registers()[r]);
        printf("\n       RNG=%05X p0=%04d p1=%04d p2=%04d p3=%04d vol0=%d out0=%d\n",
               sn.rng(), sn.period()[0], sn.period()[1], sn.period()[2], sn.period()[3],
               sn.volume()[0], sn.chan_output()[0]);
    }
    printf("  main CPU -> sound: latch(PA) writes=%d last=%02X, control(PC) writes=%d (NMI-assert bit7=0: %d)\n",
           latch_writes, last_latch, ctrl_writes, ctrl_nmi_assert);
    printf("  all latch(PA) values (%zu):", latch_vals.size());
    for (auto v : latch_vals) printf(" %02X", v);
    printf("\n");
    printf("  first 40 control(PC) values@pc:");
    for (size_t i = 0; i < ctrl_vals.size() && i < 40; ++i) printf(" %02X@%04X", ctrl_vals[i], ctrl_pcs[i]);
    printf("\n");
    printf("  PSG writes=%zu (first 40):", psg_writes.size());
    for (size_t i = 0; i < psg_writes.size() && i < 40; ++i) printf(" sn%d:%02X", psg_writes[i].first+1, psg_writes[i].second);
    printf("\n");
    if (const char *sd = getenv("SOUNDRAM_OUT")) {
        if (FILE *f = fopen(sd, "wb")) { fwrite(snd.sound_ram().data(), 1, snd.sound_ram().size(), f); fclose(f); }
    }
    return 0;
}
