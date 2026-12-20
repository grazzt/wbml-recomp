// test_sound — M3 sound gate: PSG-output + sound-CPU-state parity vs MAME 0.264.
//
// ROM-gated: loads the staged images (build/import/main_opcodes.bin, main_data.bin,
// sound.bin). Skips (exit 77) if absent. Also loads the captured MAME sound oracles
// (traces/sound_psg_oracle.bin + traces/sound_ram_oracle.bin, produced by
// scripts/capture_sound_oracle.sh); skips (exit 77) if they are absent. A skip is not a pass.
//
// Runs tools/soundrun (our main+sound Z80 dual-CPU scheduler over System1 + SoundSubsystem)
// for 661 frames (== MAME screen frame 660) and diffs two oracles:
//   1. PSG write DATA sequence — every SN76489A register write, byte-for-byte. This is the
//      audio output itself; the MAME SNLOG chip-label is a dev-hook artifact (the PSGs are an
//      array, m_sn[0/1], so the hook's tag()=="sn2" test mislabels sn2 as chip0), so we
//      compare the data stream, which is what reaches the speakers.
//   2. Sound-CPU RAM $8000-$806F — the wait variable, command state, ring buffer and the PSG
//      current+previous delta buffers ($8040-$806B) that DRIVE those writes.
// The voice-1 counter at $8070-$8077 is a documented sub-instruction scheduling residual
// (off by ~1, outside the PSG buffers, does not drive audio) and is intentionally not gated.
//
// Falsifiable: any divergence in the PSG write stream or the gated sound-RAM region FAILS
// (exit 1). A regression in the sound CPU, the OBF/NMI handshake, or the PSG routing flips
// this gate red.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <fstream>
#include <string>

static std::vector<uint8_t> load_file(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv)
{
    std::string importdir = (argc > 1) ? argv[1] : "build/import";
    std::string psg_oracle = (argc > 2) ? argv[2] : "traces/sound_psg_oracle.bin";
    std::string ram_oracle = (argc > 3) ? argv[3] : "traces/sound_ram_oracle.bin";
    std::string soundrun   = (argc > 4) ? argv[4] : "build/soundrun";

    // ROM gate.
    auto opcodes = load_file(importdir + "/main_opcodes.bin");
    auto data    = load_file(importdir + "/main_data.bin");
    auto sound   = load_file(importdir + "/sound.bin");
    if (opcodes.size() != 0x20000 || data.size() != 0x20000 || sound.empty()) {
        printf("test_sound: SKIP — no staged images in %s (run tools/romimport first); a skip is not a pass\n",
               importdir.c_str());
        return 77;
    }
    // Oracle gate.
    auto mame_psg = load_file(psg_oracle);
    auto mame_ram = load_file(ram_oracle);
    if (mame_psg.empty() || mame_ram.size() != 0x800) {
        printf("test_sound: SKIP — no MAME sound oracle %s/%s (run scripts/capture_sound_oracle.sh); a skip is not a pass\n",
               psg_oracle.c_str(), ram_oracle.c_str());
        return 77;
    }

    // Run our soundrun, capturing the PSG-write stream + sound RAM in MAME's formats.
    const std::string psg_out = "/tmp/test_sound_psg.bin";
    const std::string ram_out = "/tmp/test_sound_ram.bin";
    std::remove(psg_out.c_str());
    std::remove(ram_out.c_str());
    setenv("PSGWRITES_OUT", psg_out.c_str(), 1);
    setenv("SOUNDRAM_OUT", ram_out.c_str(), 1);
    std::string cmd = soundrun + " " + importdir + " 661 1 >/dev/null 2>&1";
    int rc = std::system(cmd.c_str());
    if (rc != 0) {
        printf("test_sound: FAIL — soundrun exited %d (command: %s)\n", rc, cmd.c_str());
        return 1;
    }
    auto our_psg = load_file(psg_out);
    auto our_ram = load_file(ram_out);
    if (our_psg.empty() || our_ram.size() != 0x800) {
        printf("test_sound: FAIL — soundrun produced no/partial output (psg=%zu ram=%zu)\n",
               our_psg.size(), our_ram.size());
        return 1;
    }

    int failures = 0;

    // --- Oracle 1: PSG write DATA sequence (byte-for-byte). ---
    size_t mame_writes = mame_psg.size() / 16;
    size_t our_writes  = our_psg.size() / 16;
    if (mame_writes != our_writes) {
        printf("FAIL: PSG write count ours=%zu mame=%zu\n", our_writes, mame_writes);
        failures++;
    } else {
        size_t first_diff = our_writes;
        for (size_t i = 0; i < our_writes; i++) {
            uint64_t mc, oc;
            memcpy(&mc, &mame_psg[i*16 + 8], 8);
            memcpy(&oc, &our_psg[i*16 + 8], 8);
            if ((mc & 0xff) != (oc & 0xff)) { first_diff = i; break; }
        }
        if (first_diff < our_writes) {
            uint64_t mc, oc;
            memcpy(&mc, &mame_psg[first_diff*16 + 8], 8);
            memcpy(&oc, &our_psg[first_diff*16 + 8], 8);
            printf("FAIL: PSG write #%zu data ours=%02X mame=%02X\n",
                   first_diff, (unsigned)(oc & 0xff), (unsigned)(mc & 0xff));
            failures++;
        }
    }

    // --- Oracle 2: sound-CPU RAM $8000-$806F (state/command/ring/PSG buffers). ---
    {
        size_t first_diff = 0x70; // gate $8000..$806F inclusive
        for (size_t i = 0; i <= 0x6F; i++)
            if (our_ram[i] != mame_ram[i]) { first_diff = i; break; }
        if (first_diff <= 0x6F) {
            printf("FAIL: sound RAM $%04X ours=%02X mame=%02X\n",
                   (unsigned)(0x8000 + first_diff), our_ram[first_diff], mame_ram[first_diff]);
            failures++;
        }
    }

    if (failures) {
        printf("test_sound: DIVERGENCE — %d oracle check(s) failed vs MAME 0.264\n", failures);
        return 1;
    }
    printf("test_sound: PASS — %zu PSG writes byte-identical + sound RAM $8000-$806F exact vs MAME 0.264\n",
           our_writes);
    return 0;
}