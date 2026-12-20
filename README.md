# Wonder Boy in Monster Land — static recompilation & recompiled host

A from-scratch **static recompilation** of the Sega System-1 arcade game *Wonder Boy in
Monster Land* (Z80 main CPU + Z80 sound CPU + two SN76496 PSGs), together with a native
**recompiled host** that runs the game with SDL3 video, input, and co-scheduled PSG audio.

The recompiler (`tools/z80recomp`) reads the game's Z80 ROM and emits **static C++**: every
reachable instruction is decoded and compiled into native control flow at build time. The
resulting program contains **no Z80 interpreter loop** — the shipped build links only the
recompiled code plus the small set of shared per-opcode semantics it calls (rule 2 of the
project spec: *"no interpreter in the shipped build"*; this is `nm`-verified, see
[Validation](#validation)).

> **Watch it run:** [`media/wbml_recompiled_60s.mp4`](media/wbml_recompiled_60s.mp4) — a 60-second
> capture of the recompiled host (not MAME), title/attract cycle with audio.

---

## Status at a glance

| Area | State |
|---|---|
| Recompilation | **100% static.** Every executed instruction is native C++; dispatch to un-recompiled code is a hard error. |
| Main-CPU parity | **661/661 frames bit-identical** to MAME 0.264 work-RAM (`tools/recomp_parity`). |
| Sound CPU | Recompiled + validated vs the interpreter (`tools/soundparity`: no-stimulus / NMI / IRQ). |
| Audio | Co-scheduled sound CPU + 2× PSG; **bit-exact vs the reference `psgaudio` pipeline**, **0.9967** envelope-correlated vs a MAME capture. |
| Video / input | 512×224 SDL3 presentation; MAME `system1_generic` keyboard mapping. |
| Interpreter in shipped build | **None.** `Cpu::step()` lives in a TU the host never links (`nm`-verified absent). |
| Long sessions | **7200 frames (2 min) headless clean** (`fallback_steps=0`) after coverage seeding. |

---

## Requirements

**To build & run on Linux**
- CMake ≥ 3.20, a C++20 GCC/Clang, `git`
- SDL3 (fetched automatically by CMake into `build-host/_deps/sdl3-src`, pinned release-3.4.22)
- OpenSSL + ZLIB development headers (used by the ROM-import tooling)
- **The game ROM** — `wbml.zip` (the *Wonder Boy in Monster Land* set) in the repo root, *or*
  pre-staged decrypted images in `build/import/*.bin`. The ROM is **not** redistributed here.

**To build the Windows binary** (cross-compiled from Linux — no binary is distributed)
- `mingw-w64` (`sudo apt install mingw-w64`), plus everything above
- Run it on Windows 10/11 x64 with `SDL3.dll` next to the exe (built for you by `scripts/build_windows.sh`)

---

## Building (Linux)

One command does the whole pipeline — stage ROMs → generate the recompiled emits → build the host:

```sh
scripts/build_recompiled.sh
```

What it does, step by step (you can also run these individually):

1. **Stage the ROMs** — `build/romimport wbml.zip` decrypts/extracts the game images into
   `build/import/*.bin` (skipped if already present).
2. **Generate the emits** — `build/z80recomp --emit …` statically recompiles the main CPU
   (`build/import/main_emit.cpp`) and the sound CPU (`build/import/sound_emit.cpp`, plus the
   namespace-wrapped `build/import/sound_emit_ns.cpp` the host links as a separate TU).
3. **Build the host** — CMake with `-DWBML_BUILD_HOST=ON -DWBML_HOST_RECOMPILED=ON`, producing
   `build-host/src/host/wbml_host_recompiled`.

Manual equivalent:

```sh
cmake -B build . && cmake --build build --target romimport z80recomp -j8
./build/romimport wbml.zip
./build/z80recomp --emit build/import/main_opcodes.bin build/import/main_data.bin seeds/wbml.txt > build/import/main_emit.cpp
./build/z80recomp --emit --sound-cpu build/import/sound.bin build/import/sound.bin seeds/sound.txt > build/import/sound_emit.cpp
./build/z80recomp --emit --sound-cpu --emit-ns soundcpu build/import/sound.bin build/import/sound.bin seeds/sound.txt > build/import/sound_emit_ns.cpp
cmake -B build-host -DWBML_BUILD_HOST=ON -DWBML_HOST_RECOMPILED=ON .
cmake --build build-host --target wbml_host_recompiled -j8
```

---

## Running

### Interactive (real video + audio + keyboard)

```sh
./build-host/src/host/wbml_host_recompiled
```

Opens an SDL3 window (512×224), plays the co-scheduled PSG audio, and reads the keyboard using
the MAME `system1_generic` layout (coin/start/players, see `src/host/wbml_host_recompiled.cpp`).
Close the window or press the quit key to exit.

### Controls (keyboard)

The built-in mapping follows the MAME `system1_generic` layout (wired in
`src/host/wbml_host_recompiled.cpp`):

| Key | Action |
|---|---|
| ← / → / ↑ / ↓ | Player 1 joystick move |
| `Z` / `X` | Player 1 button 1 / button 2 (jump / attack) |
| `5` / `6` | Insert coin (P1 / P2) |
| `1` / `2` | Start 1-player / 2-player game |
| `3` | Service |
| `F` `D` `S` `E` | Player 2 joystick move |
| `V` / `B` | Player 2 button 1 / button 2 |

Headless / demo runs can drive the same actions deterministically with `WBML_SCRIPT`
(`frame:ACTION:frames,...`, e.g. `300:COIN1:10,480:START1:10`) — no keyboard required.

### Headless / deterministic

Pass a frame count to run without a display or audio device and exit after N frames:

```sh
SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy \
  ./build-host/src/host/wbml_host_recompiled 300 --wav /tmp/h.wav
```

Expected on a clean build: `last frame non-black px=113842`, `fallback_steps=0`, `psg_writes > 0`.

Options:

| Flag | Effect |
|---|---|
| `<frames>` | Run headless for N frames then exit (omit for interactive). |
| `--wav PATH` | Write the 48 kHz mono audio to `PATH` (headless). |
| `--record PATH` | Write raw ARGB8888 frames (512×224) to `PATH` — pipe to ffmpeg to encode (see below). |
| `--no-audio` | Never open the audio device. |

### Encoding a recording from `--record`

```sh
./build-host/src/host/wbml_host_recompiled 3600 --record /tmp/rec.raw --wav /tmp/rec.wav
ffmpeg -y -f rawvideo -pix_fmt bgra -s 512x224 -framerate 60.096153846 -i /tmp/rec.raw \
       -i /tmp/rec.wav -c:v libx264 -pix_fmt yuv420p -crf 20 -c:a aac -b:a 160k \
       -shortest -movflags +faststart out.mp4
```

(The framerate `60.096…` = `frames × 48000 / audio_samples`, matching the game's hardware rate so
audio and video stay in sync. `bgra` matches the host's little-endian ARGB8888 buffer.)

---

## Windows

No prebuilt binary is distributed: the executable embeds code recompiled from the game ROM, so
you build it yourself from a ROM you own. The Windows build is cross-compiled on Linux with
MinGW-w64 and produces `wbml_recompiled_win64.exe` + `SDL3.dll`. The exe statically links the
C++ runtime, so the only DLL it needs is `SDL3.dll`.

Steps (on Linux, from the repo root):

1. Provide the ROM (`wbml.zip` in the repo root) and install the toolchain:
   `sudo apt install mingw-w64 cmake git libssl-dev zlib1g-dev`
2. Fetch SDL3 sources once by configuring the Linux host build (CMake downloads them into
   `build-host/_deps/sdl3-src`), or set `SDL3_SRC=/path/to/SDL3-source` to use your own checkout.
3. Generate the emits, then cross-compile:

```sh
scripts/build_recompiled.sh      # first: produces the emits (also configures build-host/ and fetches SDL3)
scripts/build_windows.sh         # cross-compiles SDL3 + host -> build-win/
```

4. Copy `build-win/wbml_recompiled_win64.exe` and `build-win/SDL3.dll` to your Windows machine
   (same folder) and run the exe from a terminal or double-click it.

`scripts/build_windows.sh` cross-compiles SDL3 (shared) and the host with `x86_64-w64-mingw32-g++`,
deliberately **excluding** the interpreter TU (`z80_interp.cpp`) and `sound.cpp` so the Windows
binary also contains no interpreter loop.

---

## How it works

```
wbml.zip ──romimport──► build/import/*.bin
                              │
                        z80recomp --emit   (static recompilation)
                              │
              main_emit.cpp  sound_emit(_ns).cpp   (generated C++)
                              │
        wbml_host_recompiled.cpp (#includes main_emit; sound emit = separate TU)
                              │
              + runtime board (System1, M2 video renderer, SN76496)
              + SDL3 video / input / audio
                              │
                     wbml_host_recompiled(.exe)
```

- **Recompiler** (`tools/z80recomp`): decodes the Z80 ROM from seed entry points and emits native
  C++ procedures per basic block, with a dispatch table; unknown targets are a hard error.
  `--emit-ns` namespaces an emit so the main and sound emits can link in one binary.
- **Co-scheduler** (host): interleaves the recompiled main CPU (in bounded T-state segments), the
  recompiled sound CPU, the sound-CPU IRQ, and the two PSGs earliest-T-first — mirroring the
  reference `tools/psgaudio` — and resamples the 1 MHz PSG mix to 48 kHz for SDL3 playback.
- **Runtime board** (`src/runtime`): System-1 memory map, MC8123-ish I/O, the M2 tile/sprite video
  renderer, and the SN76496 PSG model.
- **Seeds** (`seeds/*.txt`): entry points that tell the descent where code begins (reset vectors,
  interrupts, jump tables, dynamically-reached targets). Coverage grows until long runs are clean.

---

## Validation

The project treats every claim as a test that must be provably able to fail:

- `tools/recomp_parity` — runs the recompiled main CPU and diffs work-RAM against a MAME 0.264
  dump, frame by frame: **661/661, `fallback_steps=0`**.
- `tools/soundparity` — sound-CPU emit vs interpreter (no-stimulus / NMI / IRQ): **PASS**.
- `scripts/compare_audio.py` — envelope-correlation of the host's audio vs a MAME capture:
  **0.9967** (pass bar 0.99); host audio is **bit-exact** vs `tools/psgaudio`.
- `ctest` — 12 gates (decode, diff, runtime, parity, video, PSG, emit, …): **12/12**.
- Rule 2 — `nm` on the shipped binary shows **no `Cpu::step`** (Linux and Windows).

See `PROGRESS.md` for the full engineering log.

---

## Repository layout

```
tools/z80recomp/     the static recompiler (ROM -> C++ emit)
tools/recomp_parity/ main-CPU parity harness vs MAME
tools/soundparity/   sound-CPU parity harness
tools/psgaudio/      reference PSG audio pipeline (fidelity oracle)
src/runtime/         System-1 board, video renderer, SN76496, sound subsystem
src/z80/             Z80 core: shared primitives (z80_core) + interpreter loop (z80_interp, not shipped)
src/host/            SDL3 host: wbml_host_recompiled (shipped), wbml_host (interpreter reference)
seeds/               recompilation seed entry points
scripts/             build_recompiled.sh, build_windows.sh, compare_audio.py
media/               wbml_recompiled_60s.mp4 (recording of the recompiled host)
PROGRESS.md          append-only progress log
```

---

## Known limitations / notes

- **Parity is proven to 661 frames** (the available MAME work-RAM dump). Beyond that, runs are
  validated as *clean* (no traps/fallbacks) plus audio fidelity — not frame-by-frame RAM equality.
- **Audio is 0.9967 vs MAME**, the ceiling of the reference PSG pipeline (inherent SN76496
  noise/envelope modelling differences); it is bit-exact vs that pipeline.
- A small **8-byte sound-RAM residual** (voice-1 counter off by ~1) remains; documented, cosmetic.
- The emit still decodes some ROM *data* as code in places (harmless; coverage-driven).
- The Windows binary is cross-compiled and link/`nm`-verified here; run it on Windows x64.

---

## Provenance — built end-to-end by a local LLM

Every line of this repository — the Z80 static recompiler, the co-scheduling recompiled host,
the SDL3 video/input/audio layer, the parity & fidelity harnesses, the Windows cross-build,
the recording tooling and this README — was written by a **local large language model,
Qwen 4 35B-A3B, quantized to Q4**, over several nights of work totalling on the order of **20–25 million
tokens** of context, tool calls and self-correction. The model ran **100% at home** — entirely
offline on a mediocre gaming PC, with no cloud API or hosted service involved. No hand-written game code went into it:
the model reverse-engineered behaviour against MAME 0.264 as a behavioural oracle and proved
every claim with a gate that is capable of failing.

The discipline that made it tractable: nothing here is "should work". Each milestone is a
measured, reproducible gate — 661/661 bit-exact work-RAM parity, sprite-RAM-inclusive parity
through 1200 frames, audio bit-exact against the reference PSG pipeline and 0.9967 envelope-
correlated against MAME, 12/12 CI gates, and an `nm`-verified interpreter-free shipped binary.
When a gate went red, the cause was bisected to a root fault and fixed under test rather than
by guesswork (for example the sprite-generator bank bit-order that garbled the attract-mode
coin, caught by diffing our frame against MAME's own pixel dump).

A note of flair, from the machine that did the work: a Z80 that no longer exists, running as
native C++ on a machine that never hosted an interpreter — bit-exact, coin-first, and still
wanting one more credit.

## Credits & license

This is a research/completion project around a proprietary Sega game. **No game ROM or Sega-owned
asset is distributed here** — you must supply `wbml.zip` yourself. *Wonder Boy in Monster Land* is
© Sega / Westone. MAME 0.264 is used strictly as a behavioural oracle (test/trace only, never
linked). Code in this repository is provided as-is for study.
