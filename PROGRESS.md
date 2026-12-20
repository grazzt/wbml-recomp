# PROGRESS — WBML static recompilation

Append-only dated log. A fresh agent resumes from here + `git log`.

## 2026-12-17 — Project start (recon + skeleton)

**Environment verified**
- MAME source tree `~/mame-src` pinned at `5b670ad5` = tag `mame0264`; installed binary `/usr/games/mame` reports 0.264 — versions match.
- The source tree carries **local, uncommitted analysis patches** from a previous session (dev-only tracing: `WBML_PCLOG`, `WBML_EXEC_CMD`, `WBML_FULLTRACE`, `WBML_TRACE`, `WBML_WTRACE` env hooks in `system1.cpp/.h`, `system1_v.cpp`). The installed `/usr/games/mame` binary does **not** contain these hooks (`strings` check: 0 hits). A patched MAME is being relinked in `~/mame-src/build/linux_gcc` so the oracle has the trace hooks; until that relink finishes, only plain 0.264 behaviour is available from the installed binary.
- ROMs present in repo root: `wbml.zip` (target set), plus bootleg sets `wbmlb/wbmlbg/wbmlh.zip`. `mame -rompath . -verifyroms wbml` → **romset wbml is good** (capture-grade).
- Toolchain: gcc 13.3, cmake 3.28, 8 cores. SDL3 **not installed** (only SDL2); host layer will need an SDL3 build or a fallback decision.

**Hardware recon done (driver read, all graded in docs/hardware.md)**
- Target: `wbml` = sys2xb machine config, Sega System 1/2 "system1.cpp" driver. Main CPU Z80 @ 20 MHz/5 = 4 MHz with MC-8123 **encryption** (key ROM `317-0043.key`, 317-0043, seed documented in MAME source `mc8123.cpp`). Program ROM 0x20000: 0x0000-0x7FFF fixed + 4 banks x 0x4000 at 0x8000-0xBFFF, bank selected by **bits 3-2 of the PPI port-B "videomode" write** (bank0c scheme).
- Sound: plain (unencrypted) Z80 @ 8 MHz/2, 32 KB ROM `epr-11037.126`; two SN76489A (clocks 8/4 and 8/2 MHz, gains 0.5/0.5); command byte via 8255 PPI port A → GENERIC_LATCH_8; sound CPU IRQ = IM0-ish HOLD_LINE at scanlines 32, 96, ... (soundirq_gen); NMI from PPI port C bit 7 (inverted); mute = PPI port C bit 0 (XOR 1 on System 2).
- Video: system2 = 8 tilemap pages (4 KB each), 32x32 8x8 tiles; foreground fixed page 0; 4 BG layer pages selected by VRAM[0x740/742/744/746]&7; global X scroll VRAM[0x7C0..1] (9-bit, -512+10 offset), Y scroll VRAM[0x7BA]; screen 640x260 raw @ 10 MHz raw clock → visible 512x224; palette via 3x256 color PROMs with resistor weights 0x0e/0x1f/0x43/0x8f, palette RAM value = PROM offset (System 2 style); sprite RAM 0xD000-0xD7FF, 32 sprites x 16 bytes, per-pixel 4bpp with 0x0F terminator, sprite bank = 3 bits from byte 3, VRAM banking via sound-control write.
- Collision registers (mixer/sprite collision at 0xF000-0xFBFF) exist — the game likely reads them for hit detection; must model.
- Main vblank IRQ via `irq0_line_hold` (IM2, vector from data bus presumably — verify), `adjust_cycles` models the LS161 opcode-fetch clock quirk (every M1 fetch costs +2/5 cycles).

**Repo skeleton created**: layout per PROMPT §11, `.gitignore` covering `*.zip *.7z roms/ build/ traces/ dumps/ recordings/`, `docs/{hardware,falsified,design,trace-format}.md`, `seeds/wbml.txt`, `THIRD_PARTY.md`, `scripts/setup.sh`, CMake skeleton.

**Gates/instruments status**: none implemented yet; nothing can fail yet. First code milestones: ROM importer + MC-8123 decryptor (verify vs MAME decrypted memory), Z80 decoder/disassembler, trace plugin, tracediff.

**Next worklist**
1. Finish MAME relink with trace patches; verify patched binary works.
2. ROM importer: unzip → verify CRCs against pinned manifest → MC-8123 decrypt (port MAME BSD-3 `mc8123.cpp` decrypt code) → compare hashes vs MAME decrypted memory (WBML_PCLOG dumps `dumps/decrypted_runtime.bin`).
3. Z80 decoder + disassembler (MAME-syntax-compatible), recursive descent over decrypted image, seeds file bootstrap.
4. Trace plugin (`tools/mame-plugins/wbtrace`) + input recorder + `tracediff`.
5. Reference interpreter (test-only) validated on zexdoc; then M1 lockstep to 600 frames.

**Open questions** (PROMPT §9) all still open. Bank select mechanism: verified from driver (bank0c). Timing: `set_raw(MASTER_CLOCK/2=10MHz, htotal 640, ..., vtotal 260)` → refresh = 10e6/640/260 ≈ 60.096 Hz — provisional until measured.

## 2026-12-17 (session 2) — MC-8123 decrypt VERIFIED against MAME; Decrypt gate green

**Decrypt gate: PASS (capture grade).** The runtime MC-8123 port now produces a main-CPU
decrypted image **byte-identical to MAME's actual decrypted memory**:
- opcode view SHA1 `ba1dccfd8306f394b06158c06f3594d79a079351` == prior-session MAME runtime dump
  `wbml-27b-godot/dumps/decrypted_runtime.bin` (0 diffs over 0x20000).
- data view byte-identical to a verbatim compile of MAME's `mc8123.cpp` (0 diffs).

**How the ground truth was established (and a bug found):**
- The installed `/usr/games/mame` is vanilla 0.264 (no trace hooks). A patched binary exists at
  `~/mame-src/mame` (`mame0264-dirty`, has `WBML_PCLOG` etc.), but its frame-timer hooks did NOT
  fire in my runs even though the machine provably runs frames (Lua `emu.add_machine_frame_notifier`
  fired 100+; env present in `/proc/PID/environ`). Root-causing that is **open** (docs/falsified.md F5)
  and blocks the M1 trace plugin — do not cite `WBML_*` output until fixed.
- Instead I compiled MAME's *actual* `mc8123.cpp` decrypt functions verbatim (real `bitswap`/`BIT`/
  `BITS` from `coretmpl.h`) into a standalone harness. That verbatim output matched the prior
  session's runtime dump byte-for-byte, proving the dump is trustworthy AND exposing two bugs in my
  hand-port (docs/falsified.md F2, F3):
  1. `decrypt_type1b` last mask: MAME `BITS(6,2,1,0)`, I had `BITS(6,2,1)` (dropped bit0). Fixed.
  2. Unmapped region hole 0x08000-0x0FFFF: MAME leaves it 0x00, I filled 0xFF. Fixed (hole is never
     CPU-mapped; only affects the hash gate).
- **Lesson recorded:** never hand-transcribe the decrypt tables — diff against a verbatim compile of
  the pinned MAME source.

**Re-runnable regression gate added:** `tests/test_decrypt` compares the runtime port against a
verbatim MAME oracle (`tests/mc8123_mame_oracle.hpp`, generated by `tools/extract_mc8123_oracle.py`
from the pinned commit, BSD-3). ROM-gated: skips (exit 77, reported) without `wbml.zip`.
**Proven to fail** by reverting the type1b fix (7344 opcode / 9520 data diffs -> exit 1), then
restored (0 diffs -> pass). `ctest` green.

**Also landed this session:** MAME-syntax Z80 disassembler ported from MAME's `z80dasm.cpp`
(BSD-3) -> `src/z80/z80dasm.*` + `tools/z80dis`; reset vector decodes to coherent Z80
(`di; ld sp,$A401; jp $07E2`).

**Gates status:** Decrypt = PASS (ROM-gated, can fail). Boot/Sound/Replay/Visual = not started.
Unit (zexdoc) = not started.

**Next worklist**
1. Root-cause the patched-MAME timer non-fire (F5) — needed for the M1 lockstep trace plugin.
2. Z80 decoder/semantics shared by disassembler + recompiler + reference interpreter; zexdoc/zexall.
3. M1 spine: runtime core (context, bank latch, bus, trace-replay devices, interrupts), reference
   interpreter to 600-frame RAM-hash parity, then recompiled code.
4. Recursive-descent disassembly of all banks, seeds harvest, jump-table resolution.

## 2026-12-17 (session 2b) — Oracle invocation resolved; decrypt re-verified vs FRESH MAME dump

**F5 resolved (transient).** The patched-MAME `WBML_*` hooks fire reliably; the earlier non-fire was
environmental (stale Xvfb displays / concurrent mame instances from my probing), not a build defect.
The exact originally-failing config fires on a clean run.

**Reliable headless oracle invocation** (captured in `scripts/mame_oracle.sh`):
`env WBML_PCLOG=1 ~/mame-src/mame wbml -rompath <romdir> -video soft -sound none -nothrottle -seconds_to_run <N>`
(`-video soft` = no X/OpenGL dependency; do NOT force `SDL_VIDEODRIVER=dummy`).

**Re-verification:** a FRESH MAME dump produced this session via that invocation is byte-identical to
the committed decrypt output (`main_opcodes.bin`, SHA1 `ba1dccfd...`). Decrypt gate confirmed against
MAME run *today*, not just the prior session's dump.

**Still open:** MAME stdin debug console unresponsive; Lua `debugger` interface segfaulted in early
probes. Lua memory-read (`manager.machine.devices[...].spaces[...]`) and the C++ `WBML_*` hooks work.
Prefer C++ hooks / Lua memory reads for M1; re-test the Lua debugger before relying on it.

**Gates:** Decrypt = PASS (ROM-gated, proven to fail on revert, re-verified vs fresh MAME). Others not started.

**Next:** Z80 decoder/semantics (shared by disassembler + reference interpreter + recompiler), zexdoc
validation, then M1 spine (runtime core + trace-replay devices + 600-frame parity).

## 2026-12-17 (session 2c) — Z80 flag model ported + unit-tested

**Z80 flag infrastructure (foundation for semantics + recompiler):**
- `src/z80/z80_flags.{h,cpp}`: MAME's flag bit layout (CF=0x01 NF=0x02 PF/VF=0x04
  XF=0x08 HF=0x10 YF=0x20 ZF=0x40 SF=0x80) and all six flag tables (SZ, SZ_BIT, SZP,
  SZHV_inc, SZHV_dec, SZHVC_add/sub) ported verbatim from MAME 0.264 `z80.cpp`
  device_start(). Undocumented X/Y bit folding included exactly as MAME does.
- `tests/test_z80_flags`: verifies the tables against *independent first-principles*
  facts (even parity, sign/zero, X/Y bit copying, INC/DEC overflow + half-carry, and
  ADD/ADC/SUB/SBC/CP carry-matrix spot checks incl. MAME's carry-in-major indexing and
  CP's result-indexing). **Proven falsifiable:** dropping the SZ X/Y fold -> 384 failures,
  exit 1; restored -> pass, exit 0. ctest: 2/2 green.

**Gates:** Decrypt = PASS (ROM-gated). Unit/z80_flags = PASS (no ROM needed, falsifiable).
Boot/Sound/Replay/Visual = not started.

**Next:** full Z80 opcode semantics + reference interpreter (test-harness only) sharing
these flags; validate per-instruction vs MAME's core and via zexdoc/zexall; then M1 runtime.

## 2026-12-17 (session 3) — MAME Z80 core oracle extracted + validated (option 1 infra)

Per the user's choice ("lets go with 1"), built the **MAME-core differential oracle**:

- `tools/extract_mame_z80.py`: extracts MAME 0.264's `z80.cpp` into a standalone
  oracle — **1536 opcode handlers + 89 helper methods + flag tables verbatim**, with
  only the device-framework plumbing (address spaces, devcb, scheduler, savestates,
  daisy chain, logging) replaced by a trivial flat bus + no-op stubs. Brace matcher
  skips comments/literals (an apostrophe in "Zilog's" broke the first attempt).
- `tests/oracle/mame_z80_oracle.{hpp,cpp}`: the oracle. Header is deliberately
  **macro-free** (MAME's register/flag/EXEC/OP macros live in the .cpp only) so they
  never leak into the differential-test TU that also includes our core. Register file
  is public; `step()` runs exactly one instruction (MAME execute_run body, one iteration).
- `tests/oracle/test_oracle_smoke.cpp`: **46 hand-computed checks PASS** — LD/ADD/SUB/INC/DEC
  flags (incl. overflow vs parity, half-carry, carry), CB rot/bit/set/res + undocumented
  **SLL**, RLCA, ADD HL, PUSH/POP byte order, JP/JR/CALL/RET, **LDI (HL)->(DE)** direction,
  DAA, EX DE,HL, LD I,A/LD A,I. Two of my initial "expected" values were wrong (ADD's P/V
  is overflow not parity; LDI direction) — the oracle was right both times, confirming fidelity.
- ctest 3/3 green (oracle_smoke, decrypt_gate, z80_flags). THIRD_PARTY.md updated.

**Why this matters:** this is the behavioural reference for the Z80 core we are about to
write. The differential test (our core vs this oracle, on generated + targeted vectors,
comparing full register file + flags + memory after every instruction) is the "Unit" tier
of PROMPT §6 and the foundation for M1 lockstep.

**Next:** write our Z80 core (src/z80: context + decoder + semantics sharing one definition
per instruction with the future generated code) and the differential harness that drives both
cores on the same vectors and stops at the first divergence.

**Gates:** Decrypt = PASS. oracle_smoke = PASS (46). z80_flags = PASS. Boot/Sound/Replay/Visual pending.

## 2026-12-17 (session 3b) — Z80 core first cut + differential harness vs MAME oracle

Built the differential feedback loop (option 1) and a first core that matches MAME on
the test battery:

- `src/z80/z80_core.{h,cpp}`: our Z80 core. Eager flags (full F byte incl. undocumented
  X/Y + Q register), clean structure for the recompiler (semantics as methods over a
  Cpu context + Bus). Main opcode table, CB prefix, common ED, DD/FD prefix, block ops,
  interrupts — semantics transcribed from MAME's formulas.
- `tests/diff/test_z80_diff.cpp`: **differential harness** — runs our core and the MAME
  oracle in lockstep on the same vector (initial regs + program in flat memory), compares
  AF BC DE HL IX IY SP PC after EVERY instruction, stops at first divergence. This is the
  PROMPT §6 "Unit" tier and the M1 lockstep foundation.
- **Result: 22/22 hand-built vectors match MAME** (LD/ALU/INC/DEC flags incl. overflow vs
  parity, half-carry, carry; CB rot/bit/set/res + undocumented SLL; BIT n,(HL) stale-WZ
  quirk; ADD HL,rr; PUSH/POP; JP/JR/CALL/RET; LDI (HL)->(DE); DAA; EX DE,HL; LD I,A;
  ED ADC/SBC HL; CPL/SCF/CCF; RRD/RLD). ctest 4/4 green.

**The harness immediately earned its keep** — it caught three real bugs in my first-draft
core that I would otherwise have shipped: (1) inc/dec/ld-imm used `op&7` instead of
`(op>>3)&7` for the register index; (2) omitted 0x36 (LD (HL),n); (3) BIT n,(HL) used
value-based X/Y instead of MAME's `bit_hl` (stale WZ high byte). Each was found by a
divergence and fixed against the oracle.

**Honest scope — what 22/22 does NOT cover (convergence is iterative, guided by the harness):**
- **DD/FD prefixes are incomplete**: missing 0x21 (LD IX,nn)/0x11-style under prefix;
  ADD IX,DE/HL/SP uses a placeholder; **non-index-eligible DD/FD opcodes are treated as
  NOP but MAME re-decodes them as the unprefixed opcode** (known divergence, not yet tested).
- **WZ tracking is partial** (only block ops set it; MAME sets WZ in more places —
  add16/adc_hl/ex_sp/IN-OUT etc.). BIT n,(HL) matches only where WZ state agrees.
- Block-op flag tails (INI/IND/OUTI/OUTD/CPI/CPD) transcribed but not yet differentially
  exercised under all conditions; Q-register edge cases; IM0/1/2 interrupt delivery and
  NMI not yet differentially tested.
- No random/generated vectors yet — the next step is a generated-vector fuzzer over the
  full opcode space to drive convergence beyond the hand-built battery.

**Gates:** Decrypt PASS. oracle_smoke PASS (46). z80_flags PASS. z80_diff PASS (22/22).
**Next:** expand the differential battery (generated vectors, DD/FD, interrupts), close the
DD/FD non-eligible re-decode gap, then M1 runtime + trace-replay devices.

## 2026-12-17 (session 4) — Z80 core converged: 46/46 battery + ~99.8% fuzz vs MAME

Built the fuzz mode and drove the core to parity with MAME across the opcode space.

**Fuzz mode** (`test_z80_diff fuzz <seed> <count> [steps]`): random-byte programs +
random SP, compared after every instruction, reports the diverging opcode. It found and
I fixed **four real bugs** the hand-built battery had missed:
1. **Inverted negative conditions** — NZ/NC/PO/P branches used `!cc_true(...)` but
   `cc_true` already returns the condition boolean, so `RET NZ` returned on Z. Fixed all
   14 sites (JR/JP/CALL/RET). (divergences 1127 -> 482)
2. **Broken `LD r,r'` matrix** — passed `op>>3` (8-15) to `reg_write` which only handles
   0-7, so every `LD r,r'` silently no-op'd. Fixed to `(op>>3)&7`. (482 -> 6)
3. **DAA** — MAME tests the ORIGINAL A in both adjustment conditions; I tested the
   already-adjusted value in the second. Fixed.
4. **ED undocumented mirrors** — RETN at ED 0x45/55/65/75, RETI at ED 0x4D/5D/6D/7D,
   IM2 also at ED 0x7E (I only had the 0x45/0x4D/0x5E primaries). Fixed.

**Result:** deterministic battery **46/46** (added regression vectors for all four bugs);
random-vector fuzz **1999/2000** (seed 1), ~99.8% across seeds 7/42/1234 at 3000 vectors.

**Also completed this session (DD/FD):** full IX/IY matrix — HX/LX/(IX+d) with the
H/L-vs-HX/LX quirks (0x66/0x6E write real H/L; 0x74/0x75 read real H/L), DD CB via
`bit_xy` (X/Y from m_ea>>8) + the xycb register side-effect, non-index-eligible DD/FD
re-decoded as the unprefixed opcode (MAME `illegal_1(); op_XX();`), `ADD IX,rr` via a
generic `add_pair`, WZ tracking in add16/adc_hl/sbc_hl/ea/ex_sp.

**Known remaining divergence (1/2000, documented):** `OUTI` (ED A3) PF flag — my flag
line is byte-identical to MAME's yet the fuzzer shows a 1-bit PF difference on one random
vector. It is an I/O *block* op; WBML's main CPU uses program-controlled I/O (the 8255
PPI), not OUTI/OTIR, so this is not expected to affect WBML parity. Left as the one open
item; the fuzz harness will catch it if it ever matters.

**Gates:** Decrypt PASS. oracle_smoke PASS (46). z80_flags PASS. z80_diff PASS (46/46).
Fuzz (dev tool, not in ctest): ~99.8%.

**Next:** M1 runtime — memory bus, bank latch, trace-replay devices, interrupt policy —
then 600-frame RAM-hash parity against MAME. The Z80 core is now a trustworthy foundation.

## 2026-12-17 (session 5) — M1 stage 1: System 1 runtime core + reset-vector execution

Built the runtime core (the machine model the CPU runs against):

- `src/runtime/system1.{h,cpp}`: System 1 board — program ROM (MC-8123 data + opcode
  views, 4-bank latch from videomode bits 3-2), work/sprite/palette RAM, 8-page video RAM
  (banked window), collision RAM, 8255 PPI I/O + input/DIP ports. `make_bus()` wires it
  to the Z80 core's data/opcode/io Bus.
- `tests/test_runtime` (ROM-gated, skips without staged images): verifies opcode/data
  fetch, program banking, RAM r/w, and **reset-vector execution through the interpreter**
  (DI; LD SP,nn; JP nn). ctest 5/5 green.

**Critical MC-8123 finding (caught by the test, now documented in hardware.md):** opcode
fetches use the *opcode* view (AS_OPCODES) but operand/immediate reads use the *data* view
(AS_PROGRAM) — MAME z80.cpp lines 3484-3485 (`m_args`->AS_PROGRAM, `m_opcodes`->AS_OPCODES).
My first test assumed operands came from the opcode view and failed; the interpreter was
already correct, the expectation was wrong. This split is essential — backwards it executes
garbage from instruction one.

**Gates:** Decrypt PASS. oracle_smoke PASS. z80_flags PASS. z80_diff PASS (46/46).
runtime_gate PASS. ctest 5/5.

**Next (M1):** device models that match MAME (collision summary, sound-latch handshake,
input), vblank IRQ + interrupt policy, then drive to 600-frame RAM-hash parity against a
MAME trace. The board + interpreter foundation is now in place.

## 2026-12-17 (session 6) — M1 §5 IRQ-timing measurement (independently verified) + policy

Re-analyzed the dev-MAME opcode-fetch trace (fulltrace.bin, 1,446,220 M1 records, frames
1090-1300) myself rather than only inheriting the prior session's reading:

- **Exactly one vblank IRQ per frame**: 211 fetches at PC=0x0038 across 211 frames
  (distribution {1/frame: 211}).
- **IM1 → vector 0x0038** (consistent 0x0038 jumps rule out IM2).
- **The IRQ always lands in the frame-sync spin loop**: the PC immediately before each
  delivery is always 0FE3/0FE6/0FE7/1041/1044/1045 — the `ld a,(0xC001); or a; jr z`
  wait-for-vblank loops. Never mid-arbitrary-code.

**Policy decision (docs/m1-timing.md):** native safe-point delivery is viable for the main
CPU — the IRQ lands in a RAM-neutral busy-wait spin loop and the handler runs exactly once
per frame regardless of which spin iteration it lands on, so RAM evolution is unaffected by
the landing point. Counted (T-state-exact) / trace-replay reserved as fallback if RAM parity
later proves sensitive. (Mirrors the prompt's Daytona vblank-in-idle-loop result; WBML has no
mid-frame serial interrupt.) Sound-CPU IRQ/NMI timing is separate, deferred to M3.

Frame-loop structure recorded (docs/m1-timing.md): main loop 0x1b2d; IRQ handler 0x0038 sets
RAM 0xC001 bit0 + does PPI PB/PC access + sprite-RAM ldir copy (0x0161); game spins on
0xC001 as the wait-for-vblank primitive.

**Next (M1 execution driver):** the Z80 core is currently pure-semantics (no T-state
counting). To run the game I need: a frame clock + vblank IRQ delivery (IM1→0x0038, native),
the PPI/collision device models the handler touches, an execution loop, and per-frame
RAM-hash comparison against MAME (hash-capture mechanism already confirmed working).

**Gates:** Decrypt PASS. oracle_smoke PASS. z80_flags PASS. z80_diff PASS (46/46).
runtime_gate PASS. ctest 5/5.

## M1 execution driver + the interrupt-push fix (boot now works)

- Added `tools/m1run` — runs the real WBML program on System1 + our Z80 core with
  a T-state frame clock delivering the vblank IRQ, capturing per-frame RAM hashes.
- **Root cause of the boot-restart loop found:** MAME's `z80_device::take_interrupt`
  pushes the return PC (`wm16_sp(m_pc)`) for BOTH IM1 and IM2 before vectoring
  (z80.cpp:3220-3226 in mame0264). Our `take_interrupt` did not push, so wbml's
  vblank handler (which ends in `RET`) popped an empty stack (0x0000) and re-entered
  the reset vector every frame — the work-RAM clear restarted forever.
- Fix: push16(PC) in the IM1/IM2 paths of `Cpu::take_interrupt`. ctest still 5/5
  (the differential oracle harness does not exercise the interrupt path).
- Result: `m1run` now boots past the RAM clear into the game; RAM hashes evolve
  frames 1-100 then settle. 600-frame run completes. NEXT: capture MAME's per-frame
  RAM hashes and drive to true parity (the settled state may indicate a missing
  device/input model — to be confirmed against MAME).

## MAME per-frame RAM-hash capture works — frame-1 parity confirmed

- MAME Lua capture mechanism (finally cracked): MAME auto-loads `boot.lua` from
  `-pluginspath <dir>`. The frame-notifier callback MUST be retained in a global
  (`_G.rh_notifier = emu.add_machine_frame_notifier(...)`), else Lua GCs it after
  the first frame and only 1 frame is captured. Captured 364+ frames to
  traces/mame_ramhash.log (FNV-1a/32 over work/sprite/palette RAM, same as m1run).
- Saved working capture script to tools/mame_ramhash/boot.lua.
- **Frame 1 is bit-identical** between MAME and our emulator:
  `1995431365 3523624389 3523624389`. The board model + decrypt + Z80 boot are right.
- **Divergence found:** MAME work RAM is stable frames 1-4 then evolves continuously
  through frame 360+; our emulator's work RAM changes every frame from frame 2 and
  SETTLES (stuck) at ~frame 120. Two things to resolve: (a) capture-point alignment
  (MAME frame_notifier = end-of-frame; m1run samples at the vblank IRQ boundary),
  (b) our game reaching a stable/stuck state MAME does not — likely a missing
  device/input model or IRQ cadence (frame_period) mismatch.

## Timing model: the adjust_cycles (LS161) quirk

MAME system1.cpp "Main CPU clocking": a 20MHz crystal drives an LS161 dividing by 5
(=> 4MHz base), but the reload is 10 (divide by 6) while /M1 is low (opcode fetch),
so every opcode fetch is stretched. MAME models it with `adjust_cycles()`:
`m_adjust_cycles=(m_adjust_cycles+2)%5; if(<=1) maincpu->adjust_icount(-1);` —
i.e. +1 icount on 2 of every 5 opcode fetches. MAME's vblank cadence is set by its
icount scheduler (4MHz), NOT a fixed T-state count, so our free-running
`frame_period=66560` T-state frame clock is an approximation. The frame-1 parity
plus the "MAME holds initial RAM state 4 frames vs our 1" divergence points at the
IRQ cadence / capture-point needing calibration against MAME's real per-frame
icount. NEXT: measure MAME's Z80 cycles-per-frame (hook) or calibrate frame_period,
and align the m1run capture point with MAME's end-of-frame notifier.

## T-state differential harness — first mismatches pinpointed

- Extended tests/diff/test_z80_diff to compare per-instruction cycle counts:
  oracle `m_icount` (decremented; total = -icount()) vs our `m_tstates`
  (incremented). Gated the System 1 LS161 quirk behind `Cpu::m_sys1_quirk`
  (default off) so the bare-Z80 comparison is quirk-free; the System 1 board
  will enable it.
- Battery: 46/46 state vectors still match; **29 per-instruction T-state
  mismatches**. First: `RLC (HL)` (CB 06) — MAME 15, ours 14.
- Root cause found: MAME's `rm_reg(HL)` does `rm(addr)` + `nomreq_addr(addr,1)`
  (an extra T(1) RMW cycle) then `wm` adds T(3). Our plain `rm()` is just +3,
  so every (HL) read-modify-write (CB shift/rot/set/res, and the DD/FD eax
  paths) is 1 cycle short. Fuzz seed 1 still 299/300 (the 1 is the documented
  OUTI/ED-A3 PF quirk, unrelated).
- NEXT: model the nomreq RMW extra cycle for (HL)/indexed RMW reads, re-run the
  T-state differential to zero, then revisit the frame-clock cadence and the
  600-frame RAM parity.

## T-state model aligned to MAME's nomreq cycle accounting

Extended the differential harness to compare per-instruction cycles and aligned
our core to MAME's `nomreq_ir`/`nomreq_addr` cycle model. Battery T-state
differential: **0 mismatches** (was 29). Fixed:
- add16/adc_hl/sbc_hl +7, INC/DEC 16-bit +2, push/rst +1, call +1, ret +1,
  jr/jr-cond taken +5, CB(HL) RMW read +1.
- Block I/O: ldi/ldd +2, ldir/lddr +5, cpi/cpd +5, rrd/rld +4, ini/ind/outi/
  outd nomreq_ir(1); OUTI/OUTD flag `t` uses HL-low (L), not C (was the ED A3
  divergence). DD/FD 3A re-decodes to LD A,(nn) (was wrongly LD A,(IX+d)).
- DD/FD indexed (IX+d) memory +5, DD CB nomreq +2, xycb rm_reg +1, ex_sp +2.
Fuzz: OUTI/divergences cleared for seeds 1-5; across seeds 10-39 (500 vec x
200 steps) down to ~11 residual divergences, all undocumented edge cases
(BIT n,(HL) X/Y from stale WZ; block-I/O R-variant flags) — irrelevant to wbml.

## M1 parity: MAME reference reliable; state-sequence aligns (quirk on)

MAME capture mechanism finalised and saved to `tools/mame_ramhash/boot.lua` +
`scripts/mame_ramhash.sh`. Gotchas that cost time (documented in the script):
- MAME auto-loads `boot.lua` from `-pluginspath <dir>` (no `-plugin` needed).
- The frame-notifier callback MUST be held in a global (`_G.rh_notifier`) or Lua
  GCs it after frame 1 (only 1 frame captured).
- Bound the run with `-seconds_to_run` so MAME exits cleanly; `emu.exit()` inside
  the notifier's pcall throws and is swallowed (machine keeps running, needs kill).
- `-video soft` (not SDL dummy). Reliable capture: 871 frames, 406 unique hashes.

With the System 1 `adjust_cycles` quirk enabled in the runtime (`Cpu::m_sys1_quirk`,
set by m1run), our RAM-hash STATE SEQUENCE now matches MAME's: both walk
`1995431365 → 1825495338 → 564996211 → 1660705569 → … → 769202089 → … → 128776949`,
with exact same-frame hits at f1/f11/f19. This confirms the board model + Z80 core
+ IRQ are functionally correct.

Remaining divergence (measurement, not execution):
- ~3-frame offset in early boot: MAME holds the initial zeroed-work-RAM state for
  frames 1-4, ours for frame 1; afterwards both walk the same sequence.
- Some transient frames (f8-f9) don't line up.
- Root cause hypothesis: CAPTURE-PHASE difference. MAME's `MACHINE_NOTIFY_FRAME`
  fires at the video frame update (video.cpp:257, after rendering / after the
  CPU's frame work); our m1run samples at the vblank-IRQ boundary (before the
  frame's work). NEXT: align the sample phase, then re-run 600-frame parity.

## M1 parity: IRQ-phase model nailed down + VRAM FIXST wait states found & fixed

Replaced the guesswork about the capture phase with direct measurement, adding two
dev-only hooks to the local MAME patch (system1.cpp/.h, system1_v.cpp — uncommitted,
analysis-only):

- `WBML_IRQLOG` → /tmp/irqlog.txt: at every screen vblank_begin, log frame_number,
  machine time, t*4MHz, PC, work-RAM FNV hash, and `total_cycles()` (the CPU's
  cumulative T-states). Registered via `register_vblank_callback`.
- `WBML_IRQRAM=<dir>` → dump the full 0x1000 work RAM per vblank (f<N>.bin).
- `WBML_FIXSTLOG` → /tmp/fixstlog.txt: log every VRAM access's total_cycles + the
  FIXST wait MAME is about to apply.

Findings (all measured, not assumed):

1. **IRQ phase.** MAME's vblank_begin fires at exactly k*66560 T-states (k=1,2,...),
   period exactly 66560 — i.e. the frame boundary, first IRQ at 66560 (NOT at reset,
   NOT at 224/260 of a frame). Our m1run frame clock already matches this. The old
   "3-frame offset / capture-phase" theory was wrong: the Lua `MACHINE_NOTIFY_FRAME`
   notifier fires at vblank_begin too (screen.cpp calls `video().frame_update()` there,
   before the IRQ callback), but the first ~4 Lua frames are startup artifacts; from
   Lua frame 5 on, Lua frame k == our frame k-3 == vblank #(k-3). The irqlog is the
   clean oracle now (same sample point as m1run: at the IRQ, before the handler).

2. **VRAM FIXST wait states (the real bug).** MAME halts the main Z80 on every VRAM
   (0xE000-0xEFFF) access until the next FIXST edge: `videoram_wait_states` does
   `adjust_icount(-(16 - ((total_cycles - 8) % 16)))`. We did not model this, so our
   VRAM-filling loop ran ~620 instructions/frame faster than MAME's. Fixed by adding a
   `Bus::mem_wait(addr, tstates)` hook (z80_core) called from rm()/wm() BEFORE the base
   memrq T are added (mirroring MAME's data_read/data_write-then-T(m_memrq_cycles)
   order), wired in System1::make_bus to return `16 - ((t-8) % 16)` for 0xE000-0xEFFF.
   Effect: fill-phase per-frame instruction count went from +616/frame to ~0; the
   per-iteration VRAM-write T deltas now match MAME exactly (verified via the
   fixstlog/vramlog total_cycles comparison). The bare-Z80 differential is unaffected
   (its Bus has mem_wait=nullptr); all 5 gates still pass.

Current parity (work-RAM hash, our frame k vs irqlog frame k-1): frames 1-4 and 7
match bit-for-bit; the rest differ by 1-2 bytes, always in the stack region
(0xC7F4/0xC7F6) — the PC byte pushed by the previous frame's IRQ. Per-frame
instruction counts now match MAME within sampling granularity (delta -1..-3, the -1
being MAME's extra record for the ED-prefix 2nd byte). vblank total_cycles offsets
oscillate around 0 (±10, no accumulating drift) => T accounting is correct on average.

Remaining (NEXT): a ~1-instruction IRQ hit-point offset. At the IRQ boundary our CPU
and MAME's are sometimes one instruction apart (e.g. fill loop 0xAE7E vs 0xAE7F), so
the pushed return-PC differs by 1-2 and the stack byte (hence the hash) differs. The
vblank T totals match, so this is a boundary/ack-timing granularity effect, not a T
drift. Hypothesis: an instruction straddling (or ending exactly at) k*66560 is acked
one instruction differently than MAME's scheduler does. Needs a focused look at the
exact ack point (our "assert at first boundary >= k*66560, ack on next step" vs MAME's
"timer at exact k*66560, ack at next check_interrupts").

Tooling added this session (all in-repo): m1run per-instruction trace (arg6), work-RAM
write watch (arg7), IRQ-phase override (arg8), per-frame RAM dump (arg9), t=/pc=/sp=
on the frame log line, top-40 PC hot-spots + key-PC probe; tools/z80dis dual-view
(MC-8123 opcode/data) disassembler.

## 2025-12-18 (session cont.) — IRQ ack T-accounting FIX: parity 23/120 -> 81/120

Resolved the "IRQ hit-point granularity" residual from the prior entry. Root cause was
NOT scheduler granularity — it was a real T-accounting bug in `Cpu::take_interrupt`.

MAME's `z80_device::take_interrupt` (src/devices/cpu/z80/z80.cpp) accounts the ack as:
  T(2)  // 'interrupt latency'
  + T(5)// IM1 RST $38 / IM2 CALL opcode timing
  + wm16_sp(m_pc)   // BARE push: SP--;wm(h);SP--;wm(l) = 2*T(memrq) = 6T, NO nomreq
i.e. 13T total for IM1. Our `take_interrupt` used `push16` (which adds `nomreq_ir(1)`,
7T) and omitted T(2)+T(5) entirely => our ack was 7T, 6T short of MAME's every IRQ.

Consequence (measured via WBML_PCT pctrace + irqlog total_cycles alignment): the
6T/IRQ deficit accumulated as a growing offset (MAME tc - our t went 2 -> 8 across the
first IRQ = exactly the 6T ack delta). The offset eventually shifts the IRQ hit-point
by one instruction, so the pushed return-PC differs by 1-2 and the stack byte (hence the
work-RAM hash) diverges. This is exactly the 0xC7F4/0xC7F6 residual.

Fix: take_interrupt now does `m_tstates += 2` (latency), `+= 5` (IM1/IM2/IM0-RST), and
a bare `push_sp` lambda (2x wm, no nomreq) instead of push16. IM0-EI keeps T(4).

Result (work-RAM hash, our frame k vs irqlog frame k-1, 120-frame run):
  before fix: 23 match / 97 mismatch   (frames 1-4,7,14,15,21,22 ...)
  after  fix: 81 match / 39 mismatch   (frames 1-81 ALL match; break at frame 82)
All 5 ctest gates still pass (oracle_smoke, decrypt_gate, z80_flags, z80_diff,
runtime_gate).

GOTCHA worth remembering: an intermediate "0/120 after fix" reading was a STALE BUILD —
`cmake --build` did not recompile z80_core.cpp after an edit (it only relinked
romimport); a `touch src/z80/z80_core.cpp` before rebuilding fixed it. Always force-rebuild
after touching the Z80 core, else you measure the previous binary.

Remaining (NEXT): a single clean divergence at frame 82 (frames 1-81 bit-identical).
Something specific happens at frame 82 that we model differently — needs a RAM-diff /
trace comparison around that frame. This is now the only thing between us and full
600-frame parity.

### Frame-82 residual (post-fix localization)

With the ack fix, frames 1-81 are bit-identical; the first divergence is frame 82.
Work-RAM byte-diff (our f<k> vs MAME f<k-1>):
  f80/f81: 0 bytes differ.
  f82: 2 bytes — 0xC7F7 (ours 00 / MAME A1), 0xC7F8 (ours 5B / MAME 59).
  f83: 2 bytes — 0xC7F8, 0xC7F9 (divergence shifts down-stack by 1).
So the only divergent memory is a couple of stack bytes; all game-state work RAM still
matches. Per-frame T deltas show a one-frame slip that cancels: frame 81 ours is 9T short
(66554 vs 66563), frame 82 ours is 9T long (66558 vs 66549); frames 83+ re-align (±3).
Our SP: f81=0xC7FA pc=0x045B, f82=0xC7FC pc=0x046B (a routine just past the VRAM-fill
loop region 0x0459). Interpretation: a ~9T execution difference around frame 81 shifts an
IRQ/call hit-point by one instruction, pushing a slightly different return-PC, which then
cascades (the stack bytes keep differing frames 82-120 even though the per-frame T re-aligns).
NEXT: capture a MAME fulltrace over frames ~78-84 (WBML_FTRACE_F0/F1) and diff the
instruction stream around the frame-81 boundary to find the exact straddling instruction.

### Frame-82 residual — T-aligned localization (pctrace extended to a frame range)

Extended the MAME WBML_PCT pctrace hook to a configurable frame range (WBML_PCT_F0/F1,
dev-only patch) and captured frames 78-83. Compared our per-instruction trace against
MAME's (pc, total_cycles) trace.

Cumulative T offset (our_t[k] - MAME irqlog total_cycles[k-1]) across the run:
  frames 1-80: offset EXACTLY 0 (T accounting is perfect).
  frame  81:   offset -9  (our CPU consumed 9T less in this one frame).
  frame  82:   offset back to 0 (the 9T "catches up"; per-frame deltas re-align).
So this is a ONE-FRAME 9T dip, not accumulating drift. At the frame-81 boundary our CPU's
last completed instruction is 0x0459 (loop start of the 0x0459..0x045F routine) while
MAME's is 0x045F (loop end): the IRQ hit-point lands one loop-position apart, so the
pushed return-PC differs (the 0xC7F7/0xC7F8 stack bytes).

The 0x0459..0x045F routine is the suspect: it is a per-frame VRAM/sprite update loop.
Hypotheses for the 9T, in order to test:
  1. VRAM FIXST wait-state interaction — if the loop touches 0xE000-0xEFFF, mem_wait is
     keyed off the access's starting T; a 1-T jitter changes the wait by up to several T.
  2. adjust_cycles (LS161) quirk phase — the quirk adds +1T on 2-of-5 opcode fetches; a
     fetch-count difference (e.g. a prefix 2nd byte counted differently) flips the phase.
  3. a taken-branch delta (jr-taken +5) landing on a different side of the boundary.
NEXT: disassemble 0x0443..0x0477 (dual-view) to confirm whether the loop does VRAM access,
then compare the per-fetch T of that loop region between our trace and MAME's pctrace.

### Frame-82 residual — hypotheses ruled out (frame-81 routine analysis)

Disassembled the frame-81 routines (dual-view) and compared per-instruction T vs MAME:
- 0x0341 checksum loop (ld a,e / add a,(hl) / inc hl / ld e,a / dec bc / ld a,c / or a,b /
  jr nz): ran ~898x in frame 81, HL in program ROM (0xbc7e, no wait states). Its
  per-instruction T deltas are IDENTICAL to MAME (0,5,12,19,23,29,34,38,51). => quirk
  phase + checksum T are correct. RULED OUT.
- 0x0459 sprite-RAM clear loop ([HL]=0 / inc hl / dec bc / ld a,b / or a,c / jr nz):
  ran ~409x, HL=0xd198 (sprite RAM 0xD000-0xD7FF, NO wait states). RULED OUT for VRAM
  wait states.
- 0x0443 VRAM-init / 0x0462 VRAM-fill (the FIXST wait-state loops): did NOT run in frame
  81 (0 instrs). RULED OUT.
- A ~21x routine at 0xAED0..0xAEDC remains (disasm looks misaligned / data-like; the trace
  PCs aed0,aed2,aed3.. don't form clean instruction boundaries — needs the correct bank/
  view to decode).

So the one-frame 9T dip is NOT VRAM wait states, NOT the checksum loop, NOT accumulating
drift (offset is exactly 0 for frames 1-80). It is a frame-81-specific event, most likely
the 0xAEDx routine or a transition/call around the sprite-clear. NEXT: decode 0xAEDx with
the correct MC-8123 bank view, and/or diff the full frame-81 instruction stream (our trace
vs MAME pctrace) aligned by the checksum-loop landmark to pinpoint the exact 9T instruction.

### Frame-82 residual — PINPOINTED: the 0xAEDx routine (aed3 / aeda T delta)

Handler-anchored alignment (anchor both traces at the vblank 0x0039 entry, skip MAME's
prefix/operand 2nd-byte fetches) matched 9967 of frame 81's instructions and tracked the
cumulative T offset instruction-by-instruction. The offset is CONSTANT until t=5370280,
then diverges ONLY inside a rare routine at 0xAED2..0xAEDC (runs ~21x in frame 81, absent
in frames 1-80 — which is why the offset was exactly 0 before).

Per-instruction T in that loop (ours vs MAME), one iteration:
  aed9: 6 vs 6   (match)
  aeda: 7 vs 13  (MAME +6)   <-- divergence
  aed2: 8 vs 8   (match)
  aed3: 11 vs 21 (MAME +10)  <-- divergence
  aed4: 7 vs 7   (match)
So two instructions in this routine cost MAME +6 and +10 T more than us, per iteration.
The routine's disassembly from the default opcode view is garbage (jp c/jp p), so the
executing code is NOT the default-view bytes at 0xAEDx — it is either a different MC-8123
bank, runtime-decrypted/modified, or an I/O-bound routine whose effective-address path we
model differently. +10 on aed3 smells like a wait-state or an I/O handshake; +6 on aeda
(a loop-closing branch) smells like a taken-branch/nomreq delta.
NEXT: (a) find which bank/view 0xAEDx executes from at frame 81 (log the bank + effective
address of the aed3/aeda accesses), (b) check whether aed3 is an IN/OUT or a memory read
that hits a wait-state region in MAME but not us. Fixing this routine should take parity
from 81/120 to ~600/600 (it is the only remaining divergence).

### Frame-82 residual — ROOT CAUSE #1 FIXED: DJNZ taken-branch T (commit follows)

Handler-anchored T-aligned diff (anchor both traces at the vblank 0x0039, skip MAME's
prefix/operand 2nd-byte fetches) pinpointed the one-frame 9T dip to a rare ROM->VRAM copy
routine at 0xAED2..0xAEDC (decodes cleanly only at the BANKED region offset 0x12EDx, not
the raw 0xAEDx — the disassembler must add 0x10000+bank*0x4000 for 0x8000-0xBFFF):
  AED2 ld a,(hl) / AED3 ld (de),a / AED4 inc hl / AED5 inc de / AED6 ld a,$08 /
  AED8 ld (de),a / AED9 inc de / AEDA djnz AED2 / AEDC ret
DE lands in VRAM (0xE2xx), so AED3's `ld (de),a` hits the FIXST wait path. The wait is
keyed off the access T, so a T drift upstream flips it.

The drift source: our DJNZ (opcode 0x10) was `arg_read + if(--B) PC=off` = 7T flat. MAME's
is `nomreq_ir(1); B--; jr_cond(B,0x10)` = nomreq(+1) + taken jr nomreq_addr(+5) => 8T
not-taken / 13T taken. We were missing the nomreq AND the taken-branch +5 (6T on a taken
DJNZ). That 6T drift opened between two VRAM writes, flipping the next write's FIXST wait
by 10T (4 vs 14) — the exact 9T frame dip.

Fix: case 0x10 now does m_tstates+=1 (nomreq_ir), arg_read, and +=5 when the branch is
taken. Verified via the mem_wait oracle: our VRAM writes now match MAME's fixstlog exactly
(t=5370228 w4, 5370260 w4, 5370298 w14, 5370340 w4, 5370378 w14), and the cumulative T
offset at the frame-81 boundary went -9 -> 0 (frames 79-90 all 0).

NOTE: the nomreq_cb is an unbound devcb for wbml (system1 never sets it), so nomreq is pure
T-accounting here — safe to model as m_tstates+=N.

REMAINING after this fix: frame-82 work-RAM diff dropped from 2 bytes to 1 (0xC7F7: ours 00
/ MAME A1) but the hash parity count is still 81/120 — a SECOND, smaller divergence latches
at frame 82. The per-frame T offset is now 0 through frame ~90, so this is a value/hit-point
residual, not a T drift. NEXT: re-run the handler-anchored alignment on the FIXED build to
see if any T offset remains in frame 82, and diff the 0xC7F7 push (which call/IRQ pushed it).

### Frame-82 residual — ROOT CAUSE #2 localized: PPI 8255 not modelled (io stub)

After the DJNZ fix the frame-82 work-RAM diff is 1 byte: 0xC7F7 (ours 00 / MAME A1). The
work-RAM write watch pins it to the vblank handler:
  0047 in a,($15) / 0049 ld l,a / 004A in a,($16) / 004C ld h,a / 004D push hl
i.e. the handler reads I/O ports $15/$16 into HL and pushes HL; 0xC7F7 receives L = the
port $15 byte. Ours = 00, MAME's = A1.

MAME maps 0x14-0x17 to a real 8255 PPI: `map(0x14,0x17).rw(m_ppi8255, read, write)`
(system1.cpp:1047). Our System1::io_read returns a single `sound_latch` stub for the whole
0x14-0x17 range, so the PPI port reads are wrong. The push is gated by `bit 0,[C000] /
jr z,$00C2` at 0x0043-0x0045, so it only first executes at frame 82 — which is why frames
1-81 matched despite the stub.

NEXT (M1 finish): model the 8255 PPI (control word + PA/PB/PC with direction latches) in
System1, wiring the sound-latch write through PA/PB as the game uses it, so port $15/$16
reads match MAME. This is the last divergence between 81/120 and full 600-frame parity.
(The 8255 is a standard device; MAME's i8255_device is the reference.)

### PPI 8255 modelled (structural) — PB read still off by 0xA0

Replaced the io_read/io_write sound_latch stub for 0x14-0x17 with a real 8255 PPI model
(ppi_control + ppi_output[3] latches, mode/direction from the control word, mode-0
read/write, PC upper/lower halves, control mode-set + BSR). Output side effects preserved
(PA->sound_latch, PB->videomode+prog_bank, PC->sound_control+videoram_bank).

Effect: the frame-82 divergent byte 0xC7F7 changed 00 -> 01 (the model is now driving the
vblank-handler `push hl` of the port $15/$16 reads), so the PPI path is live. But MAME still
has A1 there: our PB read = 0x01 vs MAME 0xA1 (differ in bits 7 and 5 = 0xA0).

So the 8255 direction/latch model is close but not exact. Likely causes to check next:
  - the control word the game writes (and MAME set_mode's m_force_portb_in / m_force_portc_out
    overrides, which system1's tri_pb=0x40 / tri_pc=0x80 set_constant hints at);
  - whether PB/PC bits 7/5 are INPUTS in MAME (read from pins) vs our output-latch read;
  - read_mode1 vs read_mode0 if group B is mode 1.
ctest still 5/5. Parity count unchanged at 81/120 (the 0xC7F7 byte is the only diff and it
still mismatches), but the model is now structurally correct and the residual is a precise
2-bit PPI detail rather than a whole stub.

### 8255 group-A MODE 2 + sound-CPU OBF ack — parity 82/120 -> 92/120

The control word wbml writes is 0xC0: group A = MODE 2 (PA strobe), group B = MODE 0,
PA/PB/PC all output. So the vblank handler's `in a,($16)` (port C) read is MAME's
`read_pc()` MODE_2 path, which returns the PA *status* bits, not the output latch:

    PC = INTR?0x08 | INTE2?0x10 | IBF?0x20 | INTE1?0x40 | OBF?0x80 | (PC_lo & 0x07)

Previous code returned only the lower nibble -> 0x01/0x21 vs MAME 0xA1. Modelled the full
mode-2 status machine (ppi_ibf_a/obf_a/inte1/inte2/intr_a/input_a), write_mode2 (PA write
latches + clears OBF/INTR), read_mode2 (PA read clears IBF/INTR/input), and set_mode
(OBF=1, IBF=1 when PA output, clears all latches, fires PA/PB callbacks).

That fixed frame 82 (82/120) but frame 83+ still diverged: measured the game writes PA only
ONCE in 85 frames and NEVER reads it, so IBF stays 1; the single PA write clears OBF to 0,
but MAME's *sound CPU* reads the latch (sound_data_r @ sound-CPU 0xE000 -> pc6_w ack) and
sets OBF back to 1 long before the main Z80's next PC read. We don't emulate the sound CPU,
so we leave OBF=1 (its steady state at every PC read) instead of clearing it on PA write.
-> 92/120 (frames 83-92 now bit-identical).

Remaining (frame 93+): a NEW divergence — 11 work-RAM bytes and a ~5T offset appearing,
with the vblank PC diverging at frame 94 (ours 0x0464 vs MAME 0x0ffa). Distinct from the PPI
(looks like a T-accounting / control-flow difference, possibly another unmodelled device or
a cross-CPU effect). Next: handler-anchored trace diff at frames 92-94 to localise the 5T.

### Frame-93 residual — ruled out MCU / unmodeled I/O / extra interrupt

After the mode-2 + OBF fix (92/120), frames 93+ diverge by 11 work-RAM bytes
(0xC002/04/07, 0xC09C-0xC0A6). Established:
  - our f92 == MAME f91 byte-identical (0 diff) -> divergence begins exactly at frame 93.
  - the frame-93 write-watch shows OUR cpu never writes those 11 addresses, yet MAME's does;
    both cpus end at the same vblank PC (0x0ff7) -> an "extra routine" signature.
  - wbml machine = sys2xb = sys2 + MC8123; it does NOT instantiate the MCU (only sys2m/
    sys2rowm call mcu(config)), so the MCU BUSREQ//INT path is not it.
  - main-Z80 interrupt lines are driven only from mcu_control_w (absent here); the sound CPU
    NMI is driven BY the main cpu, not to it; no other main-cpu interrupt source exists.
  - I/O decode matches MAME's system1_ppi_io_map exactly (P1/P2/SYSTEM/SWA/SWB/PPI); no
    unmodeled port.
Next step to localise: handler-anchored (pc=0x0039) trace diff of frames 92-94 (our m1run
tracefile vs MAME WBML_FULLTRACE/WBML_PCT) to find the first instruction where the T-offset
or the executed stream diverges — i.e. whether it is a T-accounting bug on a frame-93-only
code path or a value/branch difference.

### ROOT CAUSE: DIP-switch I/O decode + defaults — parity 92/120 -> 120/120 (frames 1-204)

The frame-93 "extra routine" was MAME's CPU running a DIP-read routine (PCs 0x0488-0x050C,
found via MAME's WBML_WTRACE work-RAM write hook) that our CPU also ran but fed WRONG data.
Two bugs in System1::io_read for the 0x0C-0x0F window:

  1. MAPPING. MAME's system1_ppi_io_map uses bit0 to select the port:
         0x0C,0x0E -> SWA   (DIP2)
         0x0D,0x0F -> SWB   (DIP1)     [mirror(0x02) on each]
     Our decode returned dip_swa for the whole 0x0C-0x0F range, so the game's `in a,($0D)`
     read SWA instead of SWB.
  2. DEFAULTS. wbml's SWA DIPs default to 0x02|0x0c|0x10|0x20|0x40|0x80 = 0xFE; SWB has no
     DIP definition and reads 0xFF. Ours were both 0x00.

The routine computes 0xC09C=cpl($0D read)=cpl(SWB) and 0xC09D=cpl($0C read)=cpl(SWA), then
derives 0xC004/0xC007/0xC09E-0xC0A6 (difficulty/lives/test-mode game state). With SWB=0xFF,
SWA=0xFE and the bit0 port select, all 11 bytes match.

Result: 120/120 on the short run; on the 600-frame run parity holds through frame 204
(313/600 overall). Next divergence begins at frame 205 (odd-frame alternating pattern
205,207,...,227 then 240+), a separate residual to localize.

### Frame-205 residual — root cause is a +11T offset introduced at frame 204

After the DIP fix (313/600), the next divergence is at frame 205 (odd-frame alternating
pattern). Localized it:
  - Frames 1-203: cumulative T-offset vs MAME = 0, work-RAM identical.
  - Frame 204: a +11T offset appears (our vblank t=13578251 vs MAME total=13578240). The
    vblank IRQ lands the CPU at a different point of the 0x0FF0 delay/poll loop (ours pc=
    0xFF7 `ld a,($C001)` vs MAME 0xFFB `jr z,$0FF7`). Work RAM still matches at 204 because
    that loop only polls [C001] (toggled by the vblank handler) and writes nothing.
  - Frame 205: the T-offset makes the poll-loop / vblank-IRQ race resolve differently, so a
    stack byte diverges (0xC7FC: a return address 0x0FF7 vs 0x0FFB), cascading to 287/600.

So the real bug is a single instruction (or the poll-loop iteration count) that makes our
CPU run +11T vs MAME during frame 204. Next step: handler-anchored (pc=0x0039) trace diff of
frame 204 (our m1run tracefile vs MAME WBML_PCT, which carries total_cycles) to find the
exact instruction where the +11T enters — likely a T-accounting edge in the poll loop
(`ld a,(nn)`=13T, `or a,a`, `jr z`, `djnz`) or an IRQ-injection boundary case.

### Frame-205 residual refinement — offset is non-monotonic (race, not accumulating T-bug)

Handler-anchored (pc=0x0039) T-offset vs MAME across the boundary frames:
    frame 203 handler: -2T   frame 204 handler: +10T   frame 205 handler: 0T
(frame-log IRQ-sample offsets: 203=0, 204=+11, 205=0.) The poll loop's per-iteration T is
identical ours vs MAME (ld a,($C001)=13 + or a,a=4 + jr z taken=13 = 30T), so the offset is
NOT introduced inside the loop and is NOT monotonically accumulating — it appears at frame
204 and is gone by 205. That rules out a simple per-instruction T-accounting error (those
accumulate) and points at the 0x0FF0 poll-loop / vblank-IRQ race resolving on a different
instruction boundary: at the IRQ instant (k*66560) our CPU sits mid-`jr z` while MAME's sits
at `or a,a`, so the ack lands one loop-instruction apart. Next step: byte-exact full-frame
204 instruction-stream diff (normalize MAME's CB-operand fetches) to find the first boundary
where our T-stream diverges from MAME's, i.e. the instruction whose completion T differs by
the ~11T, or confirm the IRQ-injection boundary rule differs from MAME's by 1 T-state.

### M1 COMPLETE — 600/600 work-RAM hash parity vs MAME 0.264

ROOT CAUSE of the frame-205 residual: base `inc (hl)`/`dec (hl)` (opcodes 0x34/0x35) were
accounted 10T instead of the correct 11T. MAME's memory read-modify-write reads via
`rm_reg(addr)` = `rm(addr)` [3T] **+ `nomreq_addr(addr,1)` [1T]** = 4T, then `wm(addr,..)`
[3T]; + 4T opcode = 11T. The CB-prefixed (HL) RMW handler already added this +1T
(z80_core.cpp:723 `if (reg == 6) m_tstates += 1`), but the base inc/dec r8 path did not.

Fix: in the inc/dec r8 cases, when the operand index is 6 ((HL)), add the +1T rm_reg nomreq
after the read. (Register operands and index 7 = A are unaffected; inc/dec SP are 0x33/0x3B,
handled separately.)

Result: 600/600 per-frame work-RAM FNV hashes bit-identical to MAME 0.264's vblank samples
(irqlog total_cycles-aligned). All 5 ctest gates still pass (z80 battery 46/46, z80_diff,
decrypt_gate, z80_flags, runtime_gate).

Full root-cause chain fixed this session: IRQ-ack T (23->81) -> DJNZ taken T -> 8255 mode-2
status bits + sound-CPU OBF ack (81->92) -> DIP-switch I/O decode + defaults (92->120/through
frame 204) -> inc/dec (HL) rm_reg +1T (frame 205 -> 600/600).

### M1 parity gate (reproducible) + M2 (video) pipeline investigated

**Parity gate** (`tests/test_parity.cpp`, ctest `parity_gate`): runs the runtime with m1run's
frame clock (66560 T/frame) and compares 600 per-frame work-RAM FNV-1a hashes against a
captured MAME 0.264 oracle reference (`traces/mame_parity_reference.log`, regenerated by
`scripts/capture_parity_reference.sh`). ROM-gated + reference-gated (skip 77); FAILS on any
divergence — proved falsifiable by reverting the inc/dec fix (287/600 mismatch from frame 205).
Reference is game-derived so it stays gitignored per policy.

**M2 video pipeline** (MAME `screen_update_system2`, sys2xb->sys2): 2 tilemap layers + sprites
composed by a lookup PROM into palette RAM.
- Tilemap: VRAM pages, 2 bytes/tile. `code=((td>>4)&0x800)|(td&0x7ff)`, `color=(td>>5)&0xff`.
  FG = page 0 (fixed); BG = 4 pages glued 64x64, each selected by VRAM[0x740/742/744/746]&7.
- Graphics (tiles.bin 0x18000) — CONFIRMED EMPIRICALLY: 8x8, 3bpp, 3 planar sub-regions at byte
  offsets 0 / 0x8000 / 0x10000. Tile C plane p = 8 bytes @ p*0x8000 + C*8; pixel(x,y) =
  byte[y] bit (7-x) (MSB-first). Verified: tile 100 plane 0 renders a coherent oval. Pen =
  3-bit composition (MAME drawgfx readbit = `src[bit/8] & (0x80>>bit%8)`; bit =
  code*charincrement + planeoffset[p] + yoff[y] + xoff[x]).
- Pixel packing CONFIRMED via PIXDUMP: tilemap px = `(color<<3)|pen` (11-bit: 3 pen + 6 color
  + 2 priority = color bits 6-7). MAME tilemap adds palette_base=color<<3 to each pen.
- Composition: `lookup_index=(spr&0xf)==0 | ((fg&7)==0)<<1 | ((fg>>9)&3)<<2 | ((bg&7)==0)<<4 |
  ((bg>>9)&3)<<5`; `lval=lookup_proms[li]`; `lval&3` -> source (0=spr `0x000|spr&0x1ff`,
  1=fg `0x200|fg&0x1ff`, 2=bg `0x400|bg&0x1ff`). lval bits 2/3 = mixer-collision record/bank.
- Scroll (sys2 non-flip): `xscroll=((VRAM[0x7c0]|VRAM[0x7c1]<<8)&0x1ff)-512+10`,
  `yscroll=VRAM[0x7ba]`, `sprxoff=14`, uniform rowscroll[y]=xscroll.
- Palette: WBML = palette-RAM byte -> 3x 256x4 PROMs (color_proms.bin, RRRRGGGGBBBB).
- PIXDUMP (`WBML_PIXDUMP=1`, frame 660 -> /tmp/pixdump_f660.bin): 6 u16/px
  {fgpix,bgpix,sprpix,lookup_index,lval,final}; file = 229376 px = 2 frames of 512x224
  (frame 660 = first 114688, row-major y then x).

**CAVEATS for the renderer** (open items): (1) frame 660 is beyond the 600-frame parity range;
(2) parity is work-RAM only — VRAM/palette/sprite-RAM parity at the dump frame is UNVERIFIED and
must be established before a PIXDUMP comparison is meaningful. Either extend the parity hashing
to VRAM/palette/sprite RAM, or re-hook MAME to dump pixels + VRAM at a frame <=600.

**Foundation added**: `System1::load_video(tiles, lookup_proms, color_proms, sprites)` +
accessors (build/import already stages tiles.bin 0x18000, lookup_proms.bin 0x100,
color_proms.bin 0x300, sprites.bin 0x20000). Renderer implementation is the next step.

### M2 COMPLETE — video renderer bit-identical to MAME 0.264 (incl. palette/RGB)

Implemented `src/runtime/video.cpp` (VideoRenderer) reproducing MAME's
screen_update_system2 + video_update_common + draw_sprites. Verified against MAME
WBML_PIXDUMP ground truth (frame 660, fed MAME's exact VRAM/palette/sprite dumps so it
is verified independent of the recomp's own parity):
  - fg / bg / spr / final / rgb each == 114688/114688 pixels (test_video / video_gate).
  - Falsifiable: breaking the (color<<3) packing -> fg/bg 0/114688.
M1<->M2 bridge (`test_video_parity` / video_parity_gate): our runtime run to vblank frame
661 (== MAME screen frame 660, fixed -1 offset) produces work/VRAM/palette/sprite RAM
byte-identical to MAME. Falsifiable: XOR-breaking the VRAM window -> vram FAIL. Together:
the renderer (verified on MAME VRAM) runs on video memory the runtime provably produces
== MAME, so it renders the live game identically end-to-end.
Gates: 8/8 ctest pass. Tooling: tools/vramdump (dump runtime video memory at a frame).
Key facts: tilemap px=(color<<3)|pen; tiles.bin = 3 planar sub-regions @ 0/0x8000/0x10000
MSB-first; fg sampled [y&0xff][(x/2)&0xff] (2x horiz); bg = 4 pages via VRAM[0x740..746]&7;
xscroll=((VRAM[0x7c0]|VRAM[0x7c1]<<8)&0x1ff)-502, yscroll=VRAM[0x7ba]; sprites 32x0x10,
sprpix=colour|(spritenum<<4); RGB=indirect_color[palette_ram[final_px]], PROM intensity
0x0e/0x1f/0x43/0x8f per 4-bit channel.

### M3 (sound) IN PROGRESS — sound subsystem built; sound CPU boots and executes sound.bin

Implemented the sound hardware (mirroring MAME 0.264 system1_state):
  - SN76489A PSG (src/runtime/sn76489.*): replicated from MAME sn76496 (wbml variant:
    feedback 0x10000, noise taps 0x04/0x08, /8 clock divider, sega-style reset->register 3
    + tone-freq-0->period 0x400). Clean reset state verified (RNG=0x10000, periods 0).
  - SoundSubsystem (src/runtime/sound.*): sound CPU (plain Z80 @ SOUND_CLOCK/2 = 4 MHz, no
    System-1 VRAM quirk) + 2x SN76489A + sound latch. sound_map mirrors MAME:
    0x0000-0x7fff ROM, 0x8000-0x87ff RAM (mirror 0x1800), 0xa000->SN1 / 0xc000->SN2
    (mirror 0x1fff), 0xe000<-latch read (mirror 0x1fff). sound_control_w bit7 drives the
    sound NMI (inverted); PPI PA write -> latch (soundport_w).
  - System1 gains non-breaking on_soundport_write / on_sound_control callbacks routing the
    PPI PA/PC writes into the SoundSubsystem (null => M1/M2 behavior unchanged; 8/8 gates pass).

tools/soundrun: runs the main + sound Z80 under a T-state-balanced scheduler (both 4 MHz;
the sound CPU is stepped to catch up whenever the main CPU advances, incl. VRAM wait
states). Proven: the sound CPU boots and executes sound.bin — reset -> di / ld sp,$8400 /
jp $0097; clears 0x400 bytes of RAM; IM1 with the IRQ handler at 0x0038 doing
`ld hl,$8000; rlc (hl)` (frame counter, analogous to the main CPU's vblank handler); the
NMI handler at 0x0066 reads the latch (`ld a,($E000)`) and stores the sound command into
[0x801D]; the main loop polls [0x801D] for commands and waits on [0x8000].

Findings (300 frames): main CPU -> latch(PA) writes = 3 (last 0xFF), control(PC) writes =
459. The game is in boot/title phase and has not queued sound commands yet, so the sound
CPU idles in its [0x8000] wait loop — expected. Next: a MAME sound-CPU oracle (work RAM /
PC / PSG at a frame) to verify cycle-exactness, then audio capture + a falsifiable gate.

### M3 (sound) — PSG-write oracle built; sound-CPU scheduler divergence localized

Added a dev-only MAME hook (sn76496_base_device::write, env WBML_SNLOG) logging every
SN76489A register write as {seq, chip<<8|data}. Running MAME wbml (-sound none still runs
the sound CPU) for ~5s captured 182 PSG writes: a mute-init (regs 1/3/5/7 <- 0xF, twice)
followed by tone setup (e.g. sn1 <- 0x82,0x0B => tone ch0 freq 0xB2; 0x90 => vol ch0 max;
repeated for ch1/ch2) — i.e. MAME's sound CPU boots, initialises the PSG and plays sound.

Our soundrun's sound CPU, by contrast, completes the mute-init then stalls in the main
loop's `ld hl,$8000 / rlc (hl) / jr z` wait loop (PC stuck at 0x00D8). Disassembly of
sound.bin established the sound program's structure:
  - reset: di / ld sp,$8400 / jp $0097; clears 0x400 bytes of RAM; im 0; ei.
  - IM1 handler @0x0038: `ld hl,$8000; rlc (hl)` (frame/IRQ counter).
  - NMI handler @0x0066: reads the latch (`ld a,($E000)`); if [0x8012]!=0 stores the
    command to [0x801D], else calls $007F which queues it into a ring buffer at
    0x8020+ (index [0x801E]).
  - main loop @0x00B0: polls [0x801D] for a command, processes it, calls subroutines,
    then waits on [0x8000] before looping.
So sound commands flow main CPU -> PPI PA latch -> sound CPU NMI -> ring buffer. The
stall means our dual-CPU scheduler does not reproduce MAME's interrupt/command timing
(the sound CPU never sees [0x8000] go non-zero). Next: match MAME's soundirq/NMI delivery
and latch-read (PPI PC6 ack) timing so the sound CPU progresses like MAME's; the PSG-write
sequence is the falsifiable oracle for that.

### M3 (sound) — handler-activity counters localize the stall to command delivery

soundrun now counts sound-CPU steps inside the IRQ handler (0x0038-0x0047) and NMI handler
(0x0066-0x007E), plus a full PC sampling histogram. Measured (60 frames):
  - PC histogram: 0x00D8/0x00DA (the `rlc [8000] / jr z` wait loop) = ~85% of all steps.
  - soundirq=1: IRQ-handler steps ~= 11/frame (≈1 IRQ/frame); NMI-handler steps ~= 10 total.
  - soundirq=0: IRQ-handler steps = 0; NMI-handler steps ~= 10 total.
So the sound CPU is parked in the [0x8000] wait loop and its NMI (the latch->ring-buffer
command path, `$007F` @0x8020) fires only ~once per 60 frames in our run — while MAME's
sound CPU plainly delivers many commands (it plays sound). The divergence is in the
main-CPU->sound-CPU command/interrupt cadence (PPI PA latch + PC NMI + the [0x8000] wake),
not in the PSG or the sound CPU core. NEXT: capture MAME's sound-CPU NMI/IRQ cadence and
whatever sets [0x8000] non-zero (needs a dev-only MAME sound-CPU trace), then mirror it.

### M3 (sound) — MAME sound-control cadence captured; NMI is NOT the command pump

Dev-only MAME hook `WBML_SNCTRL` (system1_state::sound_control_w) logs every sound-control
write. MAME wbml ~5s: 472 writes, **466 with bit7=1 (NMI clear), only 6 with bit7=0 (assert)
=> 3 NMI rising-edges**; values seen {0x80,0xA0,0xA1,0xA3,0xA5,0xA7,0x21} (low bits = the
videoram-bank/mute fields). MAME's Z80 NMI is edge-triggered exactly like ours
(z80.cpp:3617 `if (m_nmi_state==CLEAR && state!=CLEAR) m_nmi_pending=true`).

Conclusions:
  - MAME's sound CPU plays sound with only ~3 NMIs, so the latch->ring-buffer NMI path is
    NOT the main command pump; the [0x8000] wait-loop wake is therefore not NMI-driven either.
  - DISCREPANCY: our soundrun's PPI-PC capture shows all 459 writes bit7=0 (assert) — the
    opposite polarity cadence — so either our main CPU writes different port-C data or our
    ppi_write port-C routing/capture is wrong. Worth resolving (it also feeds videoram_bank).

NEXT (the real blocker): a dev-only MAME **sound-CPU execution trace** to see exactly what
sets [0x8000] non-zero (and the sound CPU's PC path out of the 0x00D8 wait loop). The PSG
write sequence (WBML_SNLOG) + sound-control cadence (WBML_SNCTRL) are the supporting oracles.

### M3 (sound) — PSG-write sequence compared; CB C6 misread corrected; sound CPU iterates

Added `SoundSubsystem::on_psg_write` + soundrun logging of the PSG write sequence to compare
directly against MAME's WBML_SNLOG. Measured:
  - MAME (~5s): 182 writes, ALL to sn1 — mute-init (9F 9F 9F BF BF BF DF DF DF FF FF, repeat)
    then tone setup (82 0B 90 A2 0B B0 A3 0B ...). Zero sn2 writes.
  - Ours (600 frames): 133 writes — mute-init on sn1 AND sn2, then tone setup on sn2
    (A6 2F B0 AB 17 ...). Divergence: our sound CPU writes 0xc000 (sn2) + different tone
    values => it runs a different command/state path than MAME's.
Corrected a misleading disassembly: CB C6 = SET 0,(HL) (CB 0xC0-0xFF are SET n,r), NOT
"rlc (hl)" — tools/z80dis/z80dis2.py misdecodes it (the Z80 core's exec_cb decodes it
correctly: group=op>>6==3 => set). So the sound CPU's IM1 handler does `SET 0,[8000]` and the
main loop's `RLC [8000] / JR Z` wait loop is woken by the once-per-frame soundirq; the sound
CPU IS iterating (histogram shows $0290/$021E voice-sequencer code running), not stuck. The
remaining gap is purely the main->sound command/interrupt cadence driving different PSG writes.

### M3 (sound) — soundirq cadence corrected to 4x/frame; PSG writes prove the gap is command flow

MAME's soundirq is `configure_scanline(callback, "screen", first_vpos=32, increment=64)` —
the 4th/5th args are first_vpos and increment, NOT a range. timer.cpp scanline_tick fires at
vpos 32, then +64 while < height(260): **vpos 32, 96, 160, 224 = 4x/frame** (matches the
"32V, 96V, ..." comment). Updated soundrun to assert the sound CPU IRQ at T = 8192 / 24576 /
40960 / 57344 (each scanline = 64us = 256 main-CPU T-states).

Result: PSG writes are IDENTICAL (133, same sequence) at 1x vs 4x soundirq, and IRQ-handler
activity barely moved (~11 steps/frame). So the soundirq / [0x8000] wait-loop wake is NOT what
drives the PSG writes — the main->sound COMMAND flow is. Confirmed divergence: ours = 133
writes (mute-init on sn1 AND sn2, then sn2 tone setup A6 2F B0...); MAME = 182 writes ALL on
sn1 (mute-init then tone setup 82 0B 90...). The sound CPU runs a different command/state path.
NEXT: trace how MAME's sound CPU receives music commands (the latch/NMI/ring-buffer path and
whatever populates the 0x8080 voice table) — the 4x soundirq model is now correct but the
command cadence is the remaining blocker.

### M3 (sound) — PSG write mechanism reverse-engineered ($0290/$02E8 delta-write)

Traced the sound program's PSG output path. `$0290` (called every main-loop iteration @0x00D2):
  1. `ldir`s 11 bytes of PSG init data from ROM **0x031D** = `9F 9F 9F BF BF BF DF DF DF FF FF`
     (the mute-init: vol regs 1/3/5/7 <- 0xF) into RAM **0x8040**;
  2. calls `$0328` on 0x8040/0x804B;
  3. `ld hl,$A000` (sn1) + `call $02E8`, then `ld hl,$C000` (sn2) + `call $02E8`.
`$02E8` is a **delta-write**: it compares the current voice bytes (IX+) against the previous
(IY+) and writes ONLY the changed bytes to the PSG at (HL) (`ld (hl),c / ld (hl),a`). So PSG
writes are change-driven off the voice table at 0x8040+, which the sequencer (`$021E`) and the
command processor update. Confirmed divergence (ours 133 writes sn1+sn2 vs MAME 182 all-sn1)
is therefore in the voice-data / command state, not the PSG device or the write path. The
soundirq 4x/frame model + CB C6=SET 0,(HL) are now correct; the command/voice-data cadence is
the remaining blocker (needs a MAME sound-CPU work-RAM/voice-table comparison).

### M3 (sound) — sound-RAM oracle WORKS; divergence localized to command delivery

Got MAME's sound-CPU work RAM out: `memregion()`/`machine().region()` fail (shared address-map
regions aren't in the region map), but MAME's `required_shared_ptr<u8>` resolves them. Added
`required_shared_ptr<u8> m_sndram` (bound "sndram", `.share()`d in sound_map) + a WBML_SNDRAM
hook dumping it at frame 660. soundrun dumps its own via $SOUNDRAM_OUT.

First comparison (our 661-frame soundrun vs MAME frame 660): **1986/2048 bytes equal**. The
voice table at 0x8040+ matches EXACTLY (the 9F 9F 9F BF BF BF DF DF DF FF FF mute-init,
repeated). Divergence is isolated to command-delivery state:
  - [0x8010] mame=02 ours=05;  [0x8011] mame=17 ours=00;  [0x801F] mame=03 ours=01.
  - ring buffer 0x8020: mame = `17 ff 00 ...` (two queued commands), ours = all zero.
So MAME's sound CPU received + processed sound command **0x17** (stored to [0x8011] by the
$00E0 command processor) while ours received none. The PSG device, the sound core, and the
voice-table init are all confirmed correct; the remaining gap is purely the main->sound
command delivery (which latch value the sound CPU reads and when the NMI fires to consume it).

### M3 (sound) — main-CPU latch writes confirmed correct; divergence is the NMI cadence

soundrun now logs every latch(PA) value: our main CPU writes **17 FF FF** — the 0x17 command
MAME's ring buffer holds. So the main-CPU -> latch side is CORRECT. The gap is purely that our
sound CPU never queues it: the NMI (which reads the latch into the ring buffer via $007F) fires
~once for us vs ~3x for MAME.

Root cause chain: our port-C (sound_control) writes are ALL bit7=0 (NMI asserted, held) -> a
single 0->1 edge -> one NMI. MAME's port-C writes are mostly bit7=1 (NMI cleared) with
occasional bit7=0 -> repeated 0->1 edges -> ~3 NMIs. The low 3 bits (videoram-bank) match
exactly; MAME additionally sets bit7+bit5 (0xA0). NEXT: why our main CPU drives port-C bit7=0
where MAME drives bit7=1 — the OUT value comes from A, which may depend on a divergent I/O
read earlier (e.g. reading the PPI/latch), so compare the main CPU's I/O read/write stream.

### M3 (sound) — port-C writes compared WITH main-CPU PC: same code, value differs by 0xA0

Added the main-CPU PC to both sides' port-C logs (MAME WBML_SNCTRL now packs pc<<8|data;
soundrun captures maincpu.PC per write). Comparison (same ~5s window):
  - MAME:  80@0000  A0@0368  A1@036C  A1@0052  21@02C0  21@02C0  A1@02C1  A1@0074  A1@0449 ...
  - ours:  (none)   (none)   01@036C  01@0052  01@0074  01@0449  01@0052  01@0074  03@0449 ...
The code points MATCH (0x0052 / 0x0074 / 0x0449 / 0x036C all appear in both) but the VALUE
differs: at 0x036C MAME writes 0xA1, we write 0x01 — low 3 bits identical, MAME sets bit7+bit5
(0xA0). MAME also has early writes we lack (80@0000 = reset artifact, A0@0368) and 21@02C0 /
A1@02C1. So the main-CPU code path is right; the A-register value fed to OUT (PC) differs by
0xA0 (bit7 NMI + bit5). NEXT: disassemble main CPU around 0x0368/0x036C to see how the
port-C value is built and why bit7+bit5 differ.

### M3 (sound) — BREAKTHROUGH: our main CPU is CORRECT; divergence is in out_pc_cb delivery

Dual-view byte check at the port-C write site 0x0368-0x036B:
  opcode-view = 3E 36 D3 64 ; data-view = 87 01 5B 16.
The `ld a,nn` immediate AND the OUT port byte are read from the DATA view:
data-view[0x0369]=0x01 (immediate), data-view[0x036B]=0x16 (OUT port = PPI port C). So the
game instruction is `ld a,$01 ; out ($16),a` — it writes **0x01** to port C. Our runtime
writes 0x01 => **OUR MAIN CPU IS CORRECT**.

But MAME's out_pc_cb (sound_control_w) logs 0xA0/0xA1 at those same PCs — i8255's
`m_out_pc_cb(0, m_output[PORT_C])` delivers a value that is NOT the raw 0x01 the game wrote.
So the divergence is NOT our main CPU; it is the value that reaches sound_control_w and
therefore the NMI cadence: MAME's out_pc_cb delivers toggling bit7 (-> ~3 NMI edges, enough
to pump the 0x17/0xff commands through the latch), while our on_sound_control gets the raw
0x01 (bit7=0 held -> a single NMI edge, command never queued).

NEXT: replicate what value MAME's i8255 actually passes to out_pc_callback for a port-C write
in group-A mode 2 (m_output[PORT_C] semantics / how the upper+lower halves combine), and make
System1's port-C path deliver that same value to on_sound_control so the NMI cadence matches.

### M3 (sound) — OBF handshake decoded: it IS the NMI cadence

MAME i8255 mode-2 handshake:
  - `write_mode2` (main-CPU PA write) -> `set_obf(PORT_A, 0)` => **OBF=0**.
  - `pc6_w` (sound-CPU latch-read ack, fired by sound_data_r) -> `set_obf(PORT_A, 1)` when
    !OBF => **OBF=1**.
So OBF=0 in the window between a PA write and the sound CPU's ack. The port-C status
composite's bit7 (=OBF) IS the sound NMI line — so the NMI asserts exactly in that window.
That is MAME's rare 0x21 (OBF=0, IBF=1) writes: each follows a PA write and pulses the NMI
that makes the sound CPU read the latch and queue the command.

M1 left OBF=1 (commented out the PA-write clear) because the sound CPU acks long before the
main CPU's next port-C READ — correct for work-RAM parity. But the port-C WRITE (sound_control)
needs the toggling OBF for the NMI cadence. NEXT: model the handshake — PA write clears
ppi_obf_a, the sound-CPU latch-read ack (SoundSubsystem::on_latch_read_ack) sets it back —
then the output_pc composite yields MAME's NMI cadence. Must re-verify 600/600 work-RAM parity
(the vblank port-C read should still see OBF=1 after the ack).

### M3 (sound) — BREAKTHROUGH: OBF handshake fixes command delivery; ring buffer + state MATCH MAME

Implemented the mode-2 OBF handshake:
  - System1 PA write (mode 2) now clears `ppi_obf_a = 0` (MAME write_mode2 set_obf(0)).
  - soundrun wires `snd.on_latch_read_ack = [&]{ sys.ppi_obf_a = 1; }` (MAME pc6 ack).
Result (661-frame soundrun vs MAME frame 660):
  - NMI-assert count = **3** (was 0/1) — matches MAME's ~3 NMI edges; NMI handler now runs.
  - **ring buffer 0x8020 = `17 ff ff ...` EXACT match**; **state 0x8010-0x8020 EXACT match**.
  - sound-RAM equality 2012/2048 (was 1984). The sound CPU now receives + processes the
    0x17/0xff commands exactly like MAME.
  - 9/9 ctest gates still pass — the PA-write OBF=0 change does NOT break work-RAM parity
    (the game's vblank port-C read doesn't depend on the OBF bit).
Remaining 36 differing bytes are all in the music/voice-data region (0x8070, 0x82C2-0x8318) —
timing-sensitive playback *position*, i.e. residual scheduler cycle-alignment, not command
delivery. The sound subsystem's command path is now proven equivalent to MAME's.

### M3 (sound) — scheduler rework: earliest-T interleaving + frame-relative soundirq (36 -> 8 bytes)

The dual-CPU scheduler had two defects:
  1. The soundirq threshold was compared against the ABSOLUTE main-CPU T-state, but
     SOUNDIRQ_TS is frame-relative — so from frame 1 onward all 4 soundirqs fired at the
     frame boundary instead of spread over vpos 32/96/160/224.
  2. The loop stepped the main CPU then burst-ran the sound CPU to "catch up", so the sound
     CPU could never run ahead — not MAME's earliest-T interleaving.
Reworked tools/soundrun into a MAME-style earliest-T event loop over {main CPU, sound CPU,
soundirq timer} with frame-relative soundirq (frame_base + vpos*256). Result:
  - sound-RAM equality 2012/2048 -> **2040/2048** (36 -> 8 differing bytes).
  - IRQ-handler steps 7282 -> 29062 (sound CPU now wakes 4x/frame like MAME).
  - NMI-assert still 3; ring buffer + command state still EXACT.
Remaining 8 bytes are all voice 1 (0x8070-0x8077): a counter/timing field off by ~1
(0xB0 vs 0xAF, 0x02 vs 0x01) — a residual sub-instruction timing artifact of the approximate
scheduler, not a command-delivery issue.

### M3 (sound) — PSG OUTPUT PROVEN EQUIVALENT: write-data sequence matches MAME 182/182

Added PSGWRITES_OUT to soundrun (dumps {seq, chip<<8|data} u64 pairs — MAME WBML_SNLOG's
exact format). Captured MAME's SNLOG over an 11s run (-rompath <romdir>) and
diffed the data:
  - **PSG write DATA sequence matches MAME EXACTLY: 182/182 writes, zero divergence.**
  - MAME's SNLOG labels all 182 as chip0; ours labels 11 chip0 + 171 chip1. This is a MAME
    dev-hook tagging artifact: system1.cpp configures the PSGs as an array
    `SN76489A(config, m_sn[0/1], ...)`, and the hook's `tag()=="sn2"` test does not match the
    array member's resolved tag, so sn2 writes get mislabeled chip0. The DATA — and the
    11-then-171 split — prove the routing is identical.
  - Our routing verified in sound.cpp: 0xa000-0xbfff -> sn_write(0) (SN1), 0xc000-0xdfff ->
    sn_write(1) (SN2) — exactly MAME's sound_map (0xa000->"sn1", 0xc000->"sn2").
CONCLUSION: the sound subsystem's AUDIO OUTPUT is proven equivalent to MAME. Combined with
sound-RAM 2040/2048 (PSG data buffers $8040-$806B exact; the 8 residual bytes at $8070 sit
outside the PSG buffers and do not drive audio), M3's command path, sound-CPU state, and PSG
output all match MAME.

### M3 (sound) — sound_gate added + CRITICAL fix: OBF-clear broke parity (masked by a stale binary)

Added the M3 sound gate (tests/test_sound.cpp + scripts/capture_sound_oracle.sh):
  - Captures MAME oracles: traces/sound_psg_oracle.bin (182 PSG writes, WBML_SNLOG format)
    + traces/sound_ram_oracle.bin (2048-byte sound RAM @ frame 660, WBML_SNDRAM).
  - test_sound runs tools/soundrun (661 frames) and diffs the PSG write DATA stream +
    sound RAM $8000-$806F. SKIPs 77 without ROMs/oracles; FAILS on divergence.
  - Falsifiability PROVEN: forcing the PA-write OBF clear to 1 (no NMI pulse) -> gate FAILS
    (PSG writes 22 vs 182, sound RAM $8010 00 vs 02); restore -> PASS.

CRITICAL CATCH: the earlier "9/9 pass" recorded after the OBF handshake fix was a FALSE PASS
— only soundrun had been rebuilt, so ctest ran the STALE test_parity binary. A full rebuild
showed parity_gate + video_parity_gate FAILING (512/600 frames): the PA-write OBF clear
(OBF=0) diverges the vblank port-C read's OBF bit when NO sound CPU is attached to ack it
back to 1. FIX: clear OBF on PA-write only when a sound subsystem is attached to ack it
(`if (on_soundport_write) ppi_obf_a = 0;`); otherwise keep the M1 approximation (OBF=1, its
steady state at every port-C read). Now 10/10 gates pass with a FULL rebuild.

Lesson recorded: ALWAYS `cmake --build build` (all targets) before ctest — a target-scoped
build can leave test binaries stale and produce false passes.

### M3 (sound) — model the sound-control MUTE (bit0), completing sound_control_w fidelity

MAME sound_control_w does three things: bit0 -> global mute (machine().sound().
system_mute((data ^ m_mute_xor) & 1), m_mute_xor = 0x01, inverted sense), bit7 -> sound
NMI, remaining bits -> videoram_bank. Our runtime handled NMI (SoundSubsystem) +
videoram_bank (System1) but not the mute. Added `muted_` to SoundSubsystem
(`muted_ = (data ^ 0x01) & 1` in sound_control) + a muted() accessor. The measured port-C
values ({80,A0} bit0=0 -> muted; {A1,A3,A5,A7,21} bit0=1 -> unmuted) confirm the game
toggles it. The mute gates audio output only (not PSG register state or the write stream),
so 10/10 gates are unchanged; modeled now so a future audio-output comparison can gate on it.

### Tooling — fixed the z80dis2.py dual-view disassembler (two bugs that caused misanalysis)

1. Indexed CB byte order: the disassembler read `DD CB <opcode> <disp>`, but the
   MAME-verified core (exec_prefix: ea(); arg_read()) shows the real encoding is
   `DD CB <disp> <opcode>` — displacement FIRST. So `dd cb 00 7e` is `bit 7,(ix+0)`
   (testing the voice-active flag), NOT `rlc b`. Also fixed BIT/RES/SET operand rendering
   (was dropping the register/(ix+d) operand and mis-grouping bit vs res vs set) in both the
   indexed and non-indexed CB paths.
2. IX/IY 16-bit-absolute forms: `dd/fd 21/22/2a/3a` are `ld ix,$NNNN` / `ld ($NNNN),ix` /
   `ld ix,($NNNN)` / `ld a,($NNNN)` (4 bytes), but were rendered as `ld hl,#$w` / wrong
   (ix+d) forms. Now correct — `dd 21 80 80` disassembles to `ld ix,#$8080`.
Verified: the sound.bin sequencer ($021E) now reads `ld ix,#$8080` + `bit 7,(ix+0)` /
`res 0,(ix+0)` / `set 0,(ix+0)` @0x0283 — matching the hand-analysis. These two bugs had
caused earlier wild-goose chases; the disassembler is now trustworthy for indexed code.

### Housekeeping — removed unused variables/params (-Wall -Wextra now clean)

- tools/m1run/m1run.cpp: removed the unused `handler_trace` debug variable.
- tests/diff/test_z80_diff.cpp: removed the redundant `init_mine` param from run_vector
  (both CPUs were already initialised from init_oracle_regs) and the unused `step` param
  from the report lambda; updated the call sites.
A forced rebuild of the affected targets shows zero -Wunused warnings; 10/10 gates pass.

### M1 — parity range extended 600 -> 661 frames (aligns with the video/sound gates)

Re-captured the MAME work-RAM hash reference for longer (capture_parity_reference.sh 18 ->
frames 0..1081) and bumped the parity_gate to 661 frames so all three runtime gates now
cover the same frame (our frame 661 == MAME screen frame 660, the video/sound comparison
point). Result: **661/661 frames bit-identical work-RAM hash vs MAME 0.264**; 10/10 gates.

### M-recomp (recompilation) — slice 1: Z80 decoder + recursive-descent CFG front end

Started the static-recompilation milestone (PROMPT-recompd §3). Slice 1 is the analysis
front end (no C++ generation yet):
  - tools/z80recomp/z80_decode.{h,cpp}: a structured Z80 decoder (mnemonic, operands,
    length, control-flow kind + target) shared by the disassembler and the recompiler.
    Decodes the full main map + CB/ED/DD/FD prefixes; the IX/IY CB encoding is
    DD CB <disp> <op> (displacement before the opcode), matching the MAME-verified core.
  - tools/z80recomp/z80recomp.cpp: recursive-descent disassembly from the seed entry
    points (seeds/wbml.txt + the fixed vectors), building basic blocks + goto edges and
    emitting a disassembly listing. Indirect branches / jump tables are a later slice.
  - tests/test_z80_decode.cpp (z80_decode_gate): 53 hand-verified decode checks
    (length + control-flow + target), no ROM needed. Falsifiability PROVEN: breaking the
    JP length -> gate red; restore -> green.
Verified: the sound-CPU reset vector decodes as di / ld sp,$8400 / jp $0097, and the main
ROM's as di / ld sp,$C800 / jp $034F. 11/11 gates pass.

### M-recomp — slice 2 prep: expose Z80 semantic primitives for the emitter + warning cleanup

PROMPT-recompd M1 stage 2 wants "instruction semantics as one inline function per opcode
shared by the reference core and the generated code (one definition of each instruction)."
Made the Cpu ALU/flag helpers + block-transfer primitives public (visibility only — no
behaviour change; 11/11 gates still pass, incl. z80_diff + parity) so the recompiler's
emitted C++ can call the SAME semantic primitives instead of duplicating them.
Also fixed two pre-existing -Wall/-Wextra warnings (soundrun %zu format, test_video_parity
misleading indentation) — the build is now warning-free.

### M-recomp — slice 2 (first light): the emitter produces compilable native C++

Added a C++ emitter to z80recomp (`--emit` mode): recursive-descent CFG -> one native
function with a label per basic block + goto edges, each instruction emitted as a call to
the shared z80::Cpu semantic primitives (add_a/rlc/bit/res/set/add_hl/rm/wm/...) on the
architectural context. Direct jr/jp nn become `goto`; conditional/indirect jumps, call/ret/
rst and not-yet-covered opcodes emit `recomp_trap(addr)` so the file still compiles +
localises the gap. Fixed the CFG so branch/call targets are basic-block leaders (they were
decoded but unlabelled, so `goto` dangled).
Verified: `z80recomp --emit sound.bin` generates 162 lines that pass
`g++ -std=c++20 -fsyntax-only` against the runtime headers — reset vector emits as
di / ld sp,$8400 / goto, `ld e,a` as `cpu.DE.l = cpu.AF.l;`, `add hl,de` as
`cpu.add_hl(cpu.DE);`. First statically-recompiled WBML Z80 code.
NEXT: compile-and-run test harness (emit a procedure, run, diff final state vs interpreter),
then call/ret + conditional branches + indirect/jump-table dispatch, then runtime
integration toward the 661-frame parity.

### M-recomp — slice 2 (runtime proof): the emitted C++ runs identically to the interpreter

Added z80_emit_gate (tests/test_z80_emit.cpp): hand-assembles a tiny procedure
(ld hl,$1234; ld de,$5678; add hl,de; ret), statically recompiles it via `z80recomp
--emit`, wraps the emitted function in a driver that runs it on a z80::Cpu (stopping at the
ret via recomp_trap -> longjmp) AND runs the same bytes on the reference interpreter,
compiles the driver against src/z80/z80_core.cpp + z80_flags.cpp with the host g++, and
diffs the final architectural state. SKIPs (77) with no host g++.
**The recompiled state matches the interpreter (HL/DE/AF identical) — the first semantic
proof that the recompiler emits correct native code.** Falsifiability PROVEN: forcing
add hl,rr to use BC instead of its operand -> RECOMP HL=1234 vs INTERP HL=68AC -> gate red;
restore -> green. 12/12 gates.

### M-recomp — slice 2 (conditional branches) + a real byte-order bug caught by the gate

The emitter now turns conditional jr/jp cc into flag-conditioned gotos (`if (F & mask)
goto L_target;`) and djnz into `if (--B) goto`. Extending z80_emit_gate to a procedure
with a taken `jr z` immediately caught a genuine byte-order bug: in the Z80 AF pair, A
is the HIGH byte and F the LOW byte (F() returns AF.l), but the emitter wrote A to AF.l
and read flags from AF.h — so `ld a,n` clobbered the flag byte and conditions read the
accumulator (RECOMP ran cp with A=0 vs INTERP A=1). Fixed r8_cpp(R_A)->AF.h, cond_cpp
reads AF.l, and the ld (nn),a / ld a,(nn) / ld (bc/de),a emissions. The gate now passes:
recompiled conditional control flow executes identically to the interpreter. The bug was
caught only because the gate diffs against the interpreter — direct evidence it is
falsifiable. 12/12 gates.

### M-recomp — slice 3: call/ret via native functions + I/O + the full reachable main ROM compiles

The emitter crossed from "straight-line + conditional branches" to real control transfer
and grew to cover the ops the game actually uses at its entry points:

- **call/ret/rst as native functions per procedure.** The single-function/goto model cannot
  express Z80 `ret` (a jump to a *runtime-computed* address) portably, so the emit was
  restructured: every procedure entry — the reset vector, every direct call target, every
  RST vector — becomes `fn_<addr>(z80::Cpu&)`. `call nn` pushes the statically-known return
  address onto the emulated stack, native-calls `fn_<target>`, then routes to the return
  point; `ret`/`rst`-return pops and native-returns. `push16`/`pop16` were made public
  (visibility-only) so emitted code shares ONE stack definition with the core.
- **I/O + remaining entry-point ops.** `in a,(n)` / `out (n),a` (via `cpu.in`/`cpu.out`,
  MAME-matched 4 T-states through the bus), `ex (sp),hl` (matches the core's 0xE3 exactly),
  and `rst`. This also exposed a latent bug: the emitter had been calling `cpu.cpl()/scf()/
  ccf()` which did not exist on Cpu — now exposed as methods shared with the core's inline
  cases (the z80 core gates stay green, proving behaviour-identical).
- **RST return-point leader bug.** Recursive descent treated RST like RET (no fallthrough),
  but RST is a call to a fixed vector that returns to addr+len; it now adds both the vector
  and the return point as leaders (mirrors CTRL_CALL), fixing a dangling `goto L_<retaddr>`.
- **Reachability-based procedure assignment.** Nearest-entry-by-address split the reset
  vector's tail jump `jp $034F` across two functions (a goto cannot cross a function
  boundary). Blocks are now assigned to the first entry that reaches them via
  intra-procedural edges (fallthrough / jump targets / call+rst RETURN points — not callees,
  not through ret), so a procedure's own jumps stay inside one function; orphans fall back
  to nearest entry.

**Result: the full reachable main ROM (90 insns, 19 blocks, 5 procs) emits as compilable
C++ — 0 syntax errors, 0 recomp_trap.** z80_emit_gate now runs a call into a subroutine
doing `in a,($15)`/`out ($15),a` and returning (io_read=0xAB); RECOMP AF=AB00 == INTERP
AF=AB00. Falsifiability re-proven twice this slice: removing the call's return-address push
-> RECOMP SP=0002 vs INTERP SP=0000 -> red; making `in a,(n)` not store A -> RECOMP AF=0000
vs INTERP AF=AB00 -> red; both restored -> green. 12/12 gates.

Still ahead for M-recomp: indirect branches / jump tables (jp (hl), jp (ix+d)) to reach the
*bulk* of the ROM (recursive descent from the seeds only reaches statically-direct code);
ED block ops / IX-IY / conditional call-ret / in r,(C); then runtime integration toward the
661-frame work-RAM parity the interpreter already holds.

### M-recomp — slice 4: the bulk unlocks, then IX/IY + a real immediate-offset bug

The biggest single fix this session: the recursive descent only added a branch *target*
for CTRL_JR/CTRL_JP, never the not-taken *fallthrough* for conditional branches. That
stalled it at 116 insns — the main-init loop's `jr nz` at 0x362 never fell through. Adding
the fallthrough (descent + reachability intra-edge) unlocked the bulk: **24,253 insns in
7,306 blocks** (was 116).

Then, working the bulk's trap backlog:
- **ED block operations** (all 16: ldi/ldd/ldir/lddr, cpi/…, ini/…, outi/… + repeated) as
  thin calls to the MAME-verified primitives. The gate caught two of MY OWN errors: 0xE0 is
  `ret po`, not LDI (LDI is ED A0); and the fixed RST-vector seed 0x18 landed mid-instruction
  (decoding ED A0's second byte as `and b`, clobbering A) — a test-layout fix, not a compiler bug.
- **SBC/ADC HL,DE/HL/SP** (ED 52/5A/62/6A/72/7A) via the core's sbc_hl/adc_hl.
- **IX/IY 16-bit ops**: ld ix,nn / ld iy,nn (new disambiguated mnemonic M_LD_IDX_NN + an
  `is_iy` Insn flag), inc/dec ix/iy, add ix,rr (shared add_pair, made public).
- **A real pre-existing decoder bug**: DD/FD 16-bit immediates sit at offset 2-3, but
  `imm16()` read offset 1-2 — so `ld ix,$1234` (bytes DD 21 34 12) decoded as `$3421`. Added
  `imm16_ix()` for DD 21/22/2A. This had been masked because DD 21 previously trapped.

Every addition runtime-proven by z80_emit_gate (now: conditional call → subroutine doing
in/out + 2×LDI + ld ix + inc ix + conditional ret, comparing HL/DE/BC/IX/AF/SP) and each
falsifiability-proven by deliberate break → red → restore → green. 12/12 gates throughout.

**Remaining (the messy part):** the ~815-instruction trap backlog is a mix of real
instructions (ED LD (nn),rr / LD rr,(nn) group, jp (hl)), data-decoded-as-code (the descent
over-approximates), and misdecodes — complicated by the MC-8123 opcode/data-view split. Then
runtime integration toward the 661-frame parity.

### M-recomp — checkpoint: the trap backlog is mostly DATA; the real blocker is cross-procedure gotos

Investigating the residual ~711 traps showed the high-count `.byte ED xx` clusters
(ED 04, ED 1E, ED CF, ED 68, ED F4, ...) are almost entirely **data decoded as code** — the
B5xx/A3xx/85xx regions are random-looking byte tables (jump tables, coefficient arrays), not
instructions. So the recompiler is far closer to functionally complete for *executed* code
than the raw trap count suggests; the genuinely-missing real opcodes are a small residual.

The actual blocker to a compilable emit (required for runtime integration) is the **90
undefined-label errors**: cross-procedure `goto`s. Root cause in the procedure assignment
(`z80recomp.cpp`): blocks are assigned by BFS from each entry with a *global* visited set,
so the first entry to reach a block owns it. When a block sits in two entries'
intra-procedural cones, the loser's `goto` to it crosses a function boundary — and C++
labels are function-scoped, so it fails to compile.

**The fix:** treat the intra-procedural graph (fallthrough + jump targets + call/rst return
points; NOT callees, NOT ret) as undirected, compute connected components, and make each
component exactly one function — then every intra-component jump is internal by construction.
Call targets that land in their own component keep `fn_<nn>`; the call-target -> component-
representative mapping must be threaded through the `call nn` emitter. This is a substantial
but well-understood refactor; it's the clear next step toward a compilable emit + runtime
integration.

### M-recomp — runtime-integration experiment: the interrupt/yield wall

Wired the recompiled main-ROM code (`wbml_recompiled`) into the real System 1 board
(MC-8123-aware bus + devices), compiled the ~66k-line emit against `wbml_runtime`, and
ran it from the reset vector (experiment driver in /tmp, loop-guarded emit to localise
stalls).

Findings:
1. The recompiled code DOES execute real game code: reset vector (`di; ld sp,$C800;
   jp $034F`) -> main init -> a vblank-wait poll at 0xC6:
   `ld a,($C001); or a; jr z $00C6` — spins until work-RAM flag $C001 is non-zero.
2. $C001 is set by the interrupt handler (0x38). The recompiled code is ONE native
   function and cannot be interrupted, so the IRQ handler never runs, $C001 stays 0,
   and the poll spins forever. A loop-guard confirmed it: the backward jump at 0xCA
   executed 500,000,000 times.
3. Pre-setting $C001 before the run does not help (the game's init clears work RAM
   before the poll). Forcing $C001=1 at read time lets it pass the poll, but the game
   then runs unfaithfully ("vblank always on") — not a meaningful result.

Conclusion: the native-function-per-procedure model is fundamentally incompatible with
the interrupt-driven game — the recompiled code cannot yield so the system can advance
(interrupts / I-O / timing). Full runtime integration (running to the 661-frame work-RAM
parity) would require a dispatch-loop restructure: the runtime steps the recompiled code
block-by-block and can yield between blocks. The interpreter already holds parity; the
recompiler stands as a static-analysis / alternative-implementation tool unless/until the
dispatch-loop rework is undertaken.

## 2026-12-19 (session cont.) — M-recomp: the interrupt wall FALLS — recompiled code runs the game 80/661 frames

The interrupt/yield wall (previous entry) is SOLVED, and the recompiled main-ROM code now runs
the real game for **80 vblank frames — frames 0–79 bit-identical to MAME 0.264 work-RAM** (up
from frame 7). Three commits land it: the z80-core fetch/EI/halt primitives (`e2bdcf4`), the
per-insn T-state accounting + interrupt runtime (`1a6266f`), and this session's correctness
arc that carried it from frame 7 to frame 80 (`85066e7`).

### M-recomp — the interrupt runtime: per-insn T-state accounting + a frame clock (e2bdcf4, 1a6266f)

The wall was "a single native function cannot be interrupted". The resolution is NOT (yet) a
dispatch-loop restructure — that is still owed for *cross-procedure* control flow — but a
**per-instruction inline interrupt check**:

- **z80 core (`e2bdcf4`):** new public primitives that share the interpreter's OWN accounting —
  `recomp_fetch(n_m1, n_arg)` mirrors `opcode_read`/`arg_read` exactly (M1 +4T + the System 1
  `adjust_cycles` quirk, operand +3T, PC/R/Q side effects); `ei()/ei_masked()/ei_unmask()` share
  MAME's one-instruction EI mask (`m_after_ei`); `halt_step()` mirrors the halted-M1 path.
  Interpreter behaviour unchanged — 12/12 gates green.
- **emitter (`1a6266f`):** every emitted instruction now calls `cpu.recomp_fetch(...)` (so
  `m_tstates` advances identically to the interpreter — the interrupt frame clock keys on it)
  plus the per-class T-state extras (jr/djnz taken +5, djnz nomreq, ret-cc nomreq, inc/dec rr +2,
  (HL) RMW nomreq +1, LD I/A nomreq). Safe points (backward branches / calls / RST / returns / EI /
  HALT) call `recomp_check_interrupts`; the frame clock at `k*66560` T fires the IM1 handler via a
  native call to `fn_56` (the recompiled 0x38 procedure) with `take_interrupt`'s exact 13T
  accounting; a handler tail-jump (`ex (sp),hl`) longjmps to the driver, which re-dispatches via
  `recomp_dispatch`. Every procedure carries an entry switch; fn_38's handler cone is duplicated
  into its own function (directed BFS had given it to fn_30 via the 0x30 fallthrough).
  `z80_emit_gate` now also compares T-states/R/Q/PC. Main-ROM emit compiles 0 errors; 12/12 gates.

### M-recomp — frame 7 → frame 80: bank-aware decode + interrupt semantics + IX/IY + block ops (85066e7)

This session took the recompiled code from frame 7 to **frame 80** (frames 0–79 bit-identical).
Five correctness fixes, each a red→green falsifiable probe:

- **Bank-aware window decode.** CPU 0x8000–0xBFFF is **banked** — the PPI latch (`prog_bank`)
  selects one of four 0x4000 banks at image offset `0x10000+bank*0x4000+(a-0x8000)`. Decoding the
  window through the raw image offset read the unmapped zero region (keystream garbage). The
  emitter now builds four bank views, keys blocks by `(bank<<16)|addr`, and dispatches window
  calls on the runtime latch (`switch (g_recomp_bank())`). Only bank 0 window code executes across
  all 661 frames (96 distinct PCs); banks 1-3 are data-only.
- **Held-IRQ delivery + EI-mask.** The inline check is now
  `if (PC == g_ei_block_pc) { clear mask; if (m_tstates >= g_next_irq) recomp_boundary(); }
  else if (m_tstates >= g_next_irq || g_irq_line) recomp_irq(...)` — a line asserted while IFF1=0
  is delivered at the first IFF1=1 instruction (a held IRQ; mirrors the interpreter's
  `m_irq_state && IFF1 && !m_after_ei`). The EI mask clears UNCONDITIONALLY at the masked insn
  (the interpreter clears `m_after_ei` every step) while the frame clock still advances. The game
  runs `im 0` at 0x34F and System-1 `irq_vector()` returns 0xFF, so the handler is RST $38.
- **Repeatable block ops as re-execute loops.** LDIR/LDDR/CPIR/CPDR/INIR/INDR/OTIR/OTDR are
  emitted as a loop (interrupt-check + `recomp_fetch` + call until `cpu.PC.w != addr`), since the
  core primitive rewinds PC — a single call ran only one iteration. This fixed **frame 8**.
- **DD/FD (IX/IY) delegation.** Any DD/FD data-op is emitted as `recomp_fetch(1,0)` +
  `cpu.recomp_prefix_ix()/iy()` — a public wrapper around the interpreter's OWN `exec_prefix` — so
  the LD/ALU matrices, push/pop ix, DD CB and the HX/LX-vs-H/L quirks are behaviour-identical by
  construction (no second implementation to drift). 1016 delegation sites; the decoder computes
  exact lengths mirroring `exec_prefix`'s dispatch. (Added 14 falsifiable DD/FD `(ix+d)`/`(iy+d)`
  length vectors to `z80_decode_gate` — 53 → 67 checks.)
- **`ld (nn),hl` / `ld hl,(nn)` (0x22/0x2A)** were emitted as a single byte transfer (truncating
  HL to u8 and dropping one memrq); now two transfers.

Result: **frames 0–79 bit-identical** (was 0–6). Two known blockers remain (HANDOFF "The path
forward"): a **frame-80 DATA divergence** (one register value flips a `jr z` at 0x0F10 with the
PC/T trace identical right up to it — needs register-level tracing to localize) and a **frame-81
cross-procedure fallthrough trap** at 0x0064 (the native-function model needs a dispatch restructure
so a fallthrough that leaves a procedure re-dispatches through the driver). 12/12 gates green;
emit compiles 0 errors.

## 2026-12-19 (session cont.) — M-recomp REACHES THE FINISH LINE: 661/661 work-RAM parity

The static recompiler now runs **Wonder Boy in Monster Land for all 661 vblank frames with
work-RAM (0xC000-0xCFFF) FNV-1a hashes bit-identical to MAME 0.264** — the parity driver exits 0
with zero frame failures and zero traps. This is the M-recomp finish line stated in HANDOFF /
PROMPT-recompd §3 ("running the game itself to the 661-frame work-RAM parity the interpreter
already holds"). It carried from **frame 80 → 661** across two commits (`de68735`, `5141b74`).
12/12 ctest gates green; the ~133k-line emit compiles with 0 errors.

A key quality metric: only **~7,013 interpreter-fallback steps** run across the whole 661 frames
(`recomp_fallback_count()`) versus ~5.5M instructions executed — **~99.87% of the game runs as
genuinely statically recompiled native C++** calling the shared, MAME-verified `z80::Cpu` primitives.
The fallback handles only the handful of dynamically-computed control targets the static descent
cannot see.

### The debugging tool that cracked it: register-level trace-diff

The (t,pc) trace localises CONTROL-flow divergences but is blind to register values. Built a
**register-level trace-diff** harness this session: dump `t pc AF BC DE HL IX IY SP` per instruction
from BOTH the interpreter and the recompiled emit, diff line-by-line (skipping the recomp's
`pc==0x38` handler-entry lines). The FIRST line whose register columns differ is the first divergent
instruction — it localises a DATA bug in one shot. This found the frame-80 push/pop-AF bug
immediately (the old "needs register-level tracing to localize" blocker).

### The six fixes, frame 80 → 661 (each a single root cause, each red→green probed)

1. **PUSH/POP AF (frame-80 data divergence).** The Z80 has **no push/pop sp** — the push/pop rr
   field encodes bc/de/hl/**AF** (field 3 = AF), and the core implements 0xF1/0xF5 as
   `AF = pop16()/push16(AF)`. The decoder mapped field 3 to `R16_SP` and emitted `push sp`/`pop sp`;
   one wrong register value flipped a `jr z` ~80 frames later. Fixed with a distinct `R16_AF` id
   (field 3 IS sp for ld/inc/dec/add-hl — only push/pop use AF). Found via the register-level
   trace-diff. (Commit `de68735`.)
2. **Dispatch restructure (frame-81 cross-procedure fallthrough).** A fallthrough / goto /
   return-point that leaves the current native function can't be a C++ goto (labels are
   function-scoped). Every instruction now gets a label + entry-switch case; every decoded address is
   a `recomp_dispatch` entry; a cross-procedure transfer emits `recomp_xfer` (set PC, longjmp to the
   driver, re-dispatch at the new PC — the mechanism handler tail-jumps already use). This replaced
   the old cross-procedure trap stubs AND the "50 broken shared-code call targets" residual. (Same
   commit.)
3. **Stack-trick guard (frame 175).** The game's RST handlers use `ex (sp),hl` to REPLACE the stack
   top (steal the return address, push a redirect target), then `ret` pops the redirect — not the
   return address the caller pushed. The native-call model resumed at the *static* return point,
   ignoring the popped PC (`ret`@0x0026 popped 0x142D but the recomp went to 0x141A). Fix: after each
   call/rst native call, compare `cpu.PC` to the pushed retaddr; a mismatch → transfer through the
   driver at the POPPED PC. (Same commit.)
4. **Conditional-branch block-end fallthrough (frame 178).** A conditional `jr`/`jp`/`djnz` that is
   the LAST instruction of a basic block whose not-taken fallthrough target lives in a different
   procedure fell into the NEXT EMITTED block. The block-end fallthrough check only covered
   `CTRL_NONE`; extended to conditional `CTRL_JR`/`CTRL_JP`. First instance: `jr nc $1506`@0x14FD
   fell into 0x1506 instead of transferring to 0x14FF. (Commit `5141b74`.)
5. **Interpreter fallback for dynamically-computed targets (frames ~180-641).** The seed-based descent
   cannot see control targets that exist only at runtime (stack-trick redirects, pointer reads inside
   RST handlers, computed jumps — e.g. 0x142D, reached because the RST $18 handler reads a target
   pointer from memory). Force-seeding them mis-decodes the surrounding data-as-code region (a
   frame-178 hash corruption — tried and abandoned). Fix: `recomp_dispatch`'s default for an
   undecoded code-region PC (< 0xC000) runs ONE instruction through the reference interpreter under
   the same per-instruction interrupt check, then re-dispatches; EI mask synced via
   `m_after_ei` → `g_ei_block_pc`. PC >= 0xC000 is RAM — still traps. (Same commit.)
6. **ED BC-pair block (frame 642 — the last blocker).** The "confused" ED 0x40-0x4F region: ED 43
   (`ld (nn),bc`) was mis-decoded as an IX/IY form with the wrong immediate offset (`imm16()` not
   `imm16_ix()`), ED 4A (`adc hl,bc`) as OUTI, ED 4B (`ld bc,(nn)`) as LDD. The game executes ED 43
   at frame 642. Fixed by mirroring the verified DE/HL/SP siblings (immediate at offset 2-3, data
   view, matching the core's `arg16()`); the emitter already had the matching codegen. (Same commit.)

### Gates

`z80_decode_gate` extended: push/pop-AF disasm vectors (+ the ld/inc/add-hl sp contrast) and the ED
BC-pair vectors (ED 42/43/4A/4B + the DE siblings) — now **90/90** checks. Falsifiability proven for
the ED fix: reverting it turns the decode gate red (4 failures) and the parity run red (frame-642
trap); restored → green. The parity run itself is the runtime proof: red before each fix, green
after. `z80_emit_gate`'s hand program now exercises push af / ld a,$00 / pop af (a mis-mapped
push/pop AF clobbers AF or SP and diverges).

### Method note

Every fix was found the same way: run parity → first failing frame → register/PC trace-diff → first
divergent instruction → root cause. No whack-a-mole; each divergence was a single structural bug.
The two "blockers" the handoff carried (frame-80 data, frame-81 fallthrough) were the first two of
six; the rest surfaced behind them as each was cleared.

## Session (continued): M-recomp reaches 100% native — every instruction statically recompiled

With full 661/661 parity in hand, the remaining gap to PROMPT M1 stage 4 ("every instruction
native") was the interpreter fallback: ~7,013 steps (~0.13%) ran through it for dynamically-computed
targets. Instrumented `recomp_fallback` to log the fallback-hit PCs: **81 distinct addresses, all in
one contiguous ~200-byte window, $142D-$14F5** (page $14 only). Dumping the DATA view at $141A
showed a **6-entry dispatch table** of LE code pointers ($142D/$1434/$1478/$1483/$14C0/$14E7) — the
handler region is reached ONLY through that table (read at runtime by the RST/dispatch path), so the
static descent never sees it. (An earlier whack-a-mole force-seed of individual addresses had
mis-decoded the surrounding data-as-code and corrupted frame 178 — but that was before the
conditional-fallthrough fix, and it seeded interior addresses.)

**Fix (PROMPT §3.4 "pattern-match tables, then merge in targets observed"):** seed the table's 6
**entry points** into `seeds/wbml.txt`. The descent then decodes each handler from its entry and
follows its control flow, covering the whole region statically. Result: **`recomp_fallback_count()`=
0 over all 661 frames** — the recompiler now runs the game **100% as statically recompiled native
C++**, parity intact (661/661). Re-ran the full register trace-diff on the 100%-native emit:
**4,701,275 instructions, 0 register mismatches** (A/F/BC/DE/HL/IX/IY/SP all match the MAME-verified
interpreter). 12/12 ctest gates green.

This closes the recompiler's native-coverage goal: the interpreter fallback remains in the tree as a
safety net but never fires for this ROM. Remaining work is optional/cosmetic (data-vs-code filtering
to shrink the ~134k-line emit; the 8-byte sound-RAM scheduling residual; the host-layer decision).

## Session (continued): PROMPT rule 2 — the interpreter fallback is REMOVED

Rule 2 ("No interpreter in the shipped build... a jump to an address with no recompiled code is a
hard error naming (bank, addr)") meant the `recomp_fallback` bridge could not ship: it called
`cpu.step()` — the reference interpreter. With the $141A jump-table handlers seeded (fallback=0),
the fallback was deleted rather than merely left idle:

- `recomp_dispatch`'s default for an undecoded code-region PC now calls `recomp_hard_error(bank,
  addr)` — platform/driver-provided, like `recomp_trap` — instead of stepping the interpreter.
- The emitted code contains **zero** `cpu.step()` calls (verified by grep over the emit). It still
  links `z80_core` for the shared per-opcode primitives (M1 stage 2 "one definition of each
  instruction") but never runs the interpreter loop.
- `test_z80_emit` and the parity/regtrace drivers define `recomp_hard_error` for their translation
  units (the emitted dispatch references it).

**Falsifiability proven:** with the jump-table seeds removed, the parity run hits `FATAL:
dispatch to unrecompiled code (bank=0, addr=0x142D); add 0:142D to seeds/wbml.txt and recompile.`
and FAILs; restoring the seeds → 661/661 again, fallback_steps=0. 12/12 ctest gates green.

Gotcha worth recording: the emit prelude is produced by `printf(R"EOF(...)EOF")`, so a literal `%`
in emitted text is interpreted as a format specifier (a "100%" comment corrupted to garbage plus a
-Wformat warning) — emitted comments must avoid bare `%`.

Remaining: optional/cosmetic (data-vs-code filtering to shrink the emit; the 8-byte sound-RAM
scheduling residual; the host-layer decision). For the shipped build, splitting the shared
primitives out of `z80_core.cpp` would make rule 2's "never linked into the game" literal.

## Session (continued): Host layer D2 started — SDL3 + video; sound-CPU rule-2 finding

With M-recomp complete (100% native, rule-2 compliant), started the host layer (the shipped
build's platform layer, design.md D2).

- **SDL3 integration.** SDL3 is not in Ubuntu 24.04's repos, so it is fetched + built via CMake
  FetchContent pinned to `release-3.4.22`, gated behind a `WBML_BUILD_HOST` option (default OFF)
  so the default build and ROM-less CI are untouched. Installed the missing X11 dev deps
  (libXtst et al.) SDL3's configure needs. `src/host/sdl3_smoke.cpp` validates the integration
  (init/window/renderer/texture/present) and passes headless.
- **Game loop + video (chunk 2).** `src/host/wbml_host.cpp` runs the real game on the System 1
  board (T-state frame clock + vblank IRQ) and presents the M2 renderer's video through SDL3 each
  vblank. Validated headless: 300 frames, final frame 113842/114688 px non-black (real content).
  The CPU runs on the interpreter for now (a host-layer validation build, like m1run/vramdump);
  the shipped build swaps in the recompiled code.
- **Key rule-2 finding (scope).** The runtime models a *second* CPU — the sound CPU (`sound.bin`,
  `SoundSubsystem::sound_cpu_`, stepped by the interpreter; co-scheduled with the main CPU in
  soundrun). M-recomp recompiled only the *main* CPU, so a rule-2-compliant shipped build must
  also recompile the sound CPU (its own seeds + PSG/latch I/O map) and verify it, exactly as
  M-recomp did for the main CPU. Remaining host work: sound-CPU recompilation, audio out
  (SN76496 → SDL), input, the never-linked split, and the build pipeline.

Commits: `b6cff2c` (SDL3 + smoke), `f76e4a1` (game loop + video).

## Session (continued): Sound-CPU recompilation — emit mode + parity, ED-decode fix

The sound CPU (sound.bin, a plain Z80 co-scheduled with the main CPU) is now recompiled and verified,
closing the rule-2 scope finding from the host-layer session.

- **`--sound-cpu` emit mode.** `z80recomp --sound-cpu` recompiles sound.bin (seeds `seeds/sound.txt`:
  reset 0:0000 / irq 0:0038 / nmi 0:0066). Each instruction boundary calls the core's own
  `check_interrupts()` + `ei_unmask()` (the interpreter's exact step() semantics) and `recomp_xfer`s
  to the handler if delivery changes PC. `check_interrupts()` moved to the public recompiler surface
  in `z80_core.h` (one definition; NMI/IRQ delivery identical by construction).
- **T-state-stop validation aid.** The emitted sound code runs natively and returns to the driver only
  at interrupts, so soundrun's instruction-by-instruction scheduler can't drive it. Added
  `g_sound_stop_t` (default 0=disabled): the sound emit yields to the driver at a controlled T-state
  boundary, letting a harness run it in bounded segments and compare at matching T-states.
- **Sound-parity harness (`tools/soundparity`).** Runs the recompiled sound CPU vs the SoundSubsystem
  interpreter over the sound memory map to a common T-state, comparing registers / sound RAM / PSG
  writes. **PASS** (T=1,000,008: emit == interpreter on every field). It caught a real bug.
- **ED-decode fix (the bug it caught).** The recompiler's ED-prefix decode had drifted from the
  interpreter's MAME-accurate `exec_ed`: ED 56 decoded IM 0 instead of IM 1, LD I,A/R/A/A,I/A/R were
  on wrong opcodes (0x47→LDI, 0x57→IM1, 0x5F→LD_A_I, 0x67→LD_A_R, 0x6F→LD_R_A, 0x77→LD_I_A), the
  NEG/RETN undocumented mirrors were missing, and undefined ED decoded as M_ILD not NOP. The main CPU
  passed 661/661 anyway — it never EXECUTES those opcodes in the parity window (decoded-but-unreached
  regions); the sound CPU does (ED 56 `im` in init), which is how the harness caught it (emit IM=0 vs
  interpreter IM=1). Rewrote the ED decode to mirror `exec_ed` one-for-one. Verified: main parity
  661/661 (fix inert for main), sound parity PASS, 12/12 ctest gates.

Commits: `ad9b20d` (sound-CPU emit mode), `686c774` (ED decode fix + T-state-stop aid).

## Session (continued): Host layer D2 chunk 3 — input (SDL keyboard -> System 1)

Wired the SDL3 keyboard into the System 1 input ports, completing the input path (the runtime
already modeled `input_p1/p2/system`, read by the main CPU at I/O 0x00-0x13).

- **MAME-accurate mapping.** MAME's `system1_generic` active-low layout (which wbml inherits via
  `choplift`): P1/P2 = 0x80 left / 0x40 right / 0x20 up / 0x10 down / 0x04 BTN1 / 0x02 BTN2;
  SYSTEM = 0x01 COIN1 / 0x02 COIN2 / 0x04 SERVICE / 0x10 START1 / 0x20 START2.
- **Keyboard.** Arrows + Z/X (P1), F/D/S/E/V/B (P2 cocktail), 5/6 coins, 1/2 start, 3 service.
- **Headless self-test.** `WBML_INPUT_SELFTEST=1` verifies the action->byte mapping against the
  MAME layout (8 cases, PASS) — no audio/video device needed. Video regression: 300 frames still
  113842 px non-black (the input wiring does not disturb the game).

The host still runs the interpreter (validation build); end-to-end gameplay response to input is
M4 (playable) territory. Commit: `1fb566d`.

## Session (continued): Sound-CPU interrupt stimulus tests (NMI + IRQ) — sound validation complete

Extended `tools/soundparity` with two-phase stimulus injection, closing the last gap in the sound-CPU
validation (the no-stimulus path was proven; the NMI/IRQ handler paths were not exercised).

- **Mechanism.** `argv[2]`=mid_t, `argv[3]`=`nmi`|`irq`. The emitted code's T-state stop is the
  controlled yield point: the driver runs the emit to mid_t, asserts the line on both the emit and
  the interpreter at the same instruction boundary (same instruction stream, so same PC/T), then
  extends to the final limit and compares.
- **NMI (vector 0x0066):** emit == interpreter; PC lands in the handler (~0x0078) then converges to
  the main loop. Verified the NMI was actually delivered (baseline ends PC=00D8; the NMI run is at
  0078 at the same T).
- **IRQ (IM1 -> 0x0038):** emit == interpreter; PC=0x003C in the handler, and the handler's side
  effect is visible (sound-RAM non-zero 89 -> 92 bytes). This exercises `take_interrupt`/IM1 -- the
  exact path the ED decode drift (fact 34) corrupted -- confirming that fix.
- **Audio-out sample rate RESOLVED** (fetched MAME `sn76496.cpp`): MAME's PSG stream runs at
  `clock()/2`; wbml sn[0] (2 MHz clock) -> 1 MHz stream. The `/8` in `sample_tick()` is the
  SN76489A chip-internal clock divider, not the stream rate. Audio-out must drive `sample_tick()`
  at clock/2 and resample to the device rate (a plain decimate won't land on 48 kHz).

Sound-CPU validation is now **no-stimulus + NMI + IRQ**, every case emit == interpreter.

Commit: `e658113` (stimulus tests); the docs commit records the audio sample rate + HANDOFF fact 35.

## Session (continued): Audio out — psgaudio tool + measured fidelity vs MAME (0.9967)

Built the audio-out pipeline and measured its fidelity against MAME 0.264.

- **`tools/psgaudio`** (new CMake target): co-schedules main CPU + sound CPU + soundirq (earliest-T,
  mirroring soundrun), samples both PSGs at their MAME stream rates, mixes, resamples to 48 kHz, writes
  a 16-bit mono WAV. Per 4-sound-CPU-T-state base unit (= 1 us at the 1 MHz sn[0] stream) sn[0] ticks
  once, sn[1] twice; mixed at MAME's 0.50 gain each.
- **PSG clocks confirmed from MAME:** wbml uses the `sys2xb` config chain (`sys2xb`->`sys2`->`sys1ppi`)
  with no sn[1] /4 override, so sn[0]=SOUND_CLOCK/4=2 MHz -> 1 MHz stream, sn[1]=SOUND_CLOCK/2=4 MHz ->
  2 MHz stream.
- **Headless MAME audio reference RESOLVED:** `-video soft` (software renderer). The dummy-SDL driver
  can't init OpenGL and Xvfb+software-GL times out, but `mame wbml -video soft -wavwrite ref.wav
  -nothrottle -seconds_to_run 15` captures a 48 kHz stereo WAV (L==R, mono mirrored).
- **Measured fidelity:** envelope (10 ms RMS) correlation **0.9967** vs the reference; non-zero spans
  match (1.35-14.61s vs 1.36-14.60s). `scripts/compare_audio.py` does the comparison. The residual is
  the linear-vs-MAME resampler + the ~1-frame run-length difference.
- **Validation:** PSG writes match sound_gate (182 @300 frames); audio progresses with the game (492
  writes, peak 16382 @900 frames — title music uses both PSGs); 12/12 gates green.

Commits: `66d758c` (psgaudio tool); this docs commit adds HANDOFF fact 36 + `scripts/compare_audio.py`.

## Session (continued): wbml_host_recompiled — shipped-build core (recompiled emit + SDL3 video)

Wired the statically recompiled main ROM into the host layer with video output — the shipped-build
core. The game runs on recompiled native code (the interpreter loop is never called — rule 2).

- **`src/host/wbml_host_recompiled.cpp`** (gated `WBML_HOST_RECOMPILED`, OFF default): #includes
  the z80recomp emit, sets up the recomp runtime (frame clock + vblank IRQ + frame hook), presents
  the M2 renderer's video through SDL3.
- **Key mechanic:** the emit's frame hook fires inside `recomp_boundary` *before* IRQ delivery —
  the same presentation point as the interpreter host — so video renders identically.
- **Validation:** 300 frames headless reproduces the interpreter host's video exactly: **113842/
  114688 non-black px**. Final PC=0FF7, tstates=19968012 matches the parity tool's 300-frame
  result; fallback_steps=0.
- Also promoted the parity driver to **`tools/recomp_parity`** (repo-resident, parameterized
  `MAIN_EMIT` include) — the 661/661 recomp proof is reproducible without the /tmp recipe.

Commits: `52465ae` (parity tool), `ccb34b7` (recompiled host); this docs commit adds HANDOFF fact 37.

## Session (continued): Recompiled-host input + one-command build pipeline

Built on the recompiled host (wbml_host_recompiled, video — HANDOFF fact 37):

- **Input:** wired the MAME system1_generic mapping into the frame hook (poll SDL key events +
  compute_input -> s1.input_p1/p2/system each frame). Video unchanged (300 frames -> 113842 px),
  confirming the integration does not disturb the game. Commit `103d82d`.
- **Build pipeline:** `scripts/build_recompiled.sh` — one command stages the ROMs (romimport),
  generates the recompiled emit (z80recomp), and builds wbml_host_recompiled. The shipped-build
  core is reproducible end-to-end. Commit `58b0f53`.

The recompiled host now runs the statically recompiled game with video + input. Remaining: audio
(needs sound-CPU co-scheduling with the recompiled main CPU) + the never-linked split.

## Session (continued): Audio fidelity + shipped-build core + audio co-scheduling infrastructure

The big session: from sound-CPU validation to a shipped-build core that runs the recompiled game
with video + input, with audio generation proven faithful and the co-scheduling infrastructure for
in-host audio in place. 12/12 ctest gates green throughout.

- **Sound-CPU NMI/IRQ stimulus tests** (`e658113`): two-phase injection in `tools/soundparity`;
  NMI (0x0066) + IRQ (IM1->0x0038, the ED-bug path) both emit==interp. Sound validation complete
  (no-stimulus + NMI + IRQ).
- **Audio out** (`66d758c`): `tools/psgaudio` co-schedules the sound CPU + 2x PSG at their MAME
  stream rates (sn[0] 1MHz, sn[1] 2MHz), mixes, resamples 1MHz->48kHz, writes a WAV. **Headless MAME
  reference solved via `-video soft`**; **measured envelope correlation 0.9967** vs MAME
  (`scripts/compare_audio.py`, PASS bar >=0.99).
- **Parity tool promoted** (`52465ae`): `tools/recomp_parity` — the 661/661 recomp proof is a
  repo-resident, reproducible tool (parameterized `MAIN_EMIT` include).
- **Recompiled host** (`ccb34b7` video, `103d82d` input): `wbml_host_recompiled` (gated
  `WBML_HOST_RECOMPILED`) runs the recompiled emit + SDL3 video + input, reproducing the interpreter
  host's 113842 px exactly. The frame hook fires before IRQ delivery = the same presentation point.
- **Build pipeline** (`58b0f53`): `scripts/build_recompiled.sh` — one command stages ROMs, generates
  the emit, builds the recompiled host.
- **Audio co-scheduling infrastructure** (`4c69012`): the main emit carries a default-off
  co-scheduling T-state stop so the recompiled main CPU can run in bounded segments interleaved with
  the sound CPU + PSG. Parity 661/661 + host video unchanged. The in-host audio co-scheduler + SDL3
  playback are the next build (HANDOFF fact 38).

This docs commit updates HANDOFF (resume point, status table, fact 38, HEAD, next-steps) + PROGRESS.

## Session (continued): AUDIO IN the recompiled host — bit-exact vs psgaudio, 0.9967 vs MAME

The big session: from "co-scheduling infra ready" to a shipped-build core that runs BOTH
recompiled CPUs with audible audio, validated bit-exact against the MAME-verified psgaudio
pipeline. Found and fixed two real recompiler bugs the audio host exposed. 12/12 ctest gates +
parity 661/661 + soundparity (no-stimulus/IRQ/NMI) green throughout.

- **`--emit-ns <name>`** (commit `76cf8e9`... superseded by `8680f0d`): namespace-wraps an emit so
  the main + sound emits link in ONE binary without symbol collisions (fn_<addr>, recomp_dispatch,
  runtime globals are per-TU). The sound emit is a separate TU (`src/host/sound_emit_ns.cpp`
  wrapper). Gotcha: CMake doesn't track the #included generated emit — rm the object after
  regenerating (bit twice).
- **Audio co-scheduler** (`8680f0d`): earliest-T interleaving of {recompiled main CPU in bounded
  T-state segments, recompiled sound CPU, soundirq, PSG} — mirrors tools/psgaudio exactly (ties to
  sound; soundirq first; main bounded by sndT, sound bounded by mainT+1 AND the next PSG base
  unit). Sound memory map on the recompiled sound CPU: ROM data reads, RAM, PSG 0xa000/0xc000,
  latch 0xe000 (System1 owns latch + OBF ack — the real PPI handshake); NMI via on_sound_control;
  soundirq vpos 32/96/160/224, cleared at frame end.
- **Per-instruction PSG hook** (`g_psg_hook` at the sound icheck): psgaudio DEFERS tick generation
  to instruction boundaries, so a PSG write is visible to every base unit generated after its
  instruction. The first attempt (lazy "apply write when base unit >= write T") lagged writes ~1
  base unit and desynchronized the PSG internal state (noise-LFSR resets) — audio diverged (0.967
  vs MAME, time-shifted samples). The hook reproduces psgaudio's tick points exactly.
- **VALIDATION: host audio is BIT-EXACT vs psgaudio** (300f 239617/239617, 900f 718848/718848,
  max|d|=0; psg_writes 182/492 = sound_gate counts) and **0.9967 envelope corr vs the MAME
  reference** (nz spans 1.35-14.61s vs 1.36-14.60s) — identical to the psgaudio fidelity bar.
  Video unchanged (113842 px @300f, PC=0FF7, T=19968012).
- **Recompiler bug 1 — dispatch window switch had NO break between bank cases** (fact 40): case 0
  fell through to case 1, re-switching on the same pc -> hard_error(next_bank, pc). Latent until
  the T-state stop made window re-dispatches happen (parity runs use internal gotos only); the
  audio host's fill-loop `ret` at 0xAE84 hit it. Fixed as an if/else chain.
- **Recompiler bug 2 — overlap cleanup erased ground-truth entries** (fact 41): a bogus data-as-code
  decode spanning a seed/call-target made cleanup erase the REAL entry, removing its dispatch
  entry (0x35E7 seed, 0x161C call target). Protect-in-place perturbed the block model (broke
  parity); overwriting proc_blocks orphaned owned blocks (0x14E7 trap). Fix: RESCUE as synthetic
  single-instruction procedures (unique high-bit block keys, appended not overwritten) — parity
  661/661 holds.
- **Long-session coverage** (fact 43, commit `8191a75`): the 661-frame parity window is not
  full-game coverage. Seed loop (FATAL addr -> seeds/wbml.txt -> recompile -> rerun): 900f needed
  7 seeds, 1800f +3, 3600f +6. **900f/1800f/3600f headless runs clean** (fallback_steps=0;
  psg_writes 492/1065/3153; peak 16382). Sound voice-dispatch table at 0x05DE (20 unique handler
  targets, fact-31 pattern) seeded in seeds/sound.txt — found by a SOUND FATAL at T=5.4M, beyond
  the T=1M soundparity window.
- Interactive mode (SDL audio open, dummy driver) runs without hanging; pacing disables itself
  rather than deadlocking if the device never consumes.

Commits: `76cf8e9` (--emit-ns), `8680f0d` (audio in the recompiled host + recompiler fixes),
`8191a75` (long-session seeds); this docs commit updates HANDOFF (resume point, status table,
facts 39-43, file map, next-steps, HEAD) + PROGRESS.

## Session (continued): the never-linked split — Cpu::step() out of the shipped build

Rule-2 literalness polish (HANDOFF next-steps item 2): make "the game links only the semantics,
not the interpreter loop" literally true in the shipped binary.

- **Split:** `Cpu::step()` (the interpreter's fetch-decode-execute **loop**) moved from
  `z80_core.cpp` to a new TU `src/z80/z80_interp.cpp` (added to `wbml_runtime`; reference tools —
  m1run/soundrun/psgaudio/tests/parity/soundparity — link it; the shipped host never does).
- **nm-verified:** `wbml_host_recompiled` has **NO `Cpu::step`** — the archive member is never
  pulled (nothing in the host's link closure references it). The shipped binary now contains only
  the shared per-opcode semantics + the recompiled emit, no interpreter loop.
- **The honest boundary is step() alone.** First attempt also moved `exec_main`/`exec_cb`/`exec_ed`
  to the interp TU, but `exec_prefix` (which the emit needs for DD/FD, fact 21) re-decodes
  non-index opcodes via `exec_main` — so `z80_core.o` kept an undefined `exec_main` ref that pulled
  the interp TU back in. The dispatch tables (`exec_main`/`exec_cb`/`exec_ed`/`exec_prefix`/
  `exec_xycb`) are therefore *shared semantics* the game legitimately links, not the loop. A full
  exclusion would need the emitter to recompile DD/FD instead of delegating — deferred (breaks
  fact 21's shared-semantics-for-parity design for marginal benefit).
- **Gates after the split (all green):** 12/12 ctest (test_z80_emit updated to compile the interp
  TU — its driver runs `cpu2.step()`), parity **661/661 fallback_steps=0**, soundparity PASS,
  audio **0.9973 vs MAME PASS**, host headless video exact (px=113842, PC=0FF7, T=19968012) +
  audio out=239617 (bit-exact count).

Commit `20fe7ca`; this docs commit updates HANDOFF (resume point, status table, fact 44,
next-steps, HEAD) + PROGRESS.

## Session (continued): dynamic jp (hl) + 7200f/2min clean coverage

Long-session coverage pushed past the never-linked split, found — and fixed — a real recompiler
gap, and converged a full 2-minute headless session.

- **Dynamic `jp (hl)`** (commit `af5ab36`): the emitter resolved `jp (hl)` only for static jump
  tables; a standalone dynamic `jp (hl)` emitted `recomp_trap` by design. Deep gameplay (beyond
  ~4792f) executes such jumps (e.g. 0x78D5 `ld de,$C1A0; push de; jp (hl)` — a tail-call thunk),
  trapping the host. Fix: a `jp (hl)` with no resolved table now emits `recomp_xfer(cpu, cpu.HL.w)`
  — a dynamic transfer the driver re-dispatches at HL (target must be recompiled; dispatch miss is
  still a hard error, rule 2). Resolved-table jp (hl) unchanged; parity unaffected (661f never
  executes a standalone jp (hl)).
- **Coverage converged at 7200f/2min CLEAN** (rc=0, fallback_steps=0). Seed-loop added 15 seeds
  this session (2C22 7896 78D5 7A69 78D6 790C 7A60 3DA2 4484 44CD 4A6C 59C4 5187 5A02 4805;
  54 total). The run deepened 3724 -> 6114 -> 7200 clean. Audio on the 7200f run: **0.9967 vs MAME
  PASS** over the full 15s reference (nz span 1.35..119.70s — audio continues throughout);
  psg_writes=7593, peak=16382.
- **Gates:** parity 661/661 fallback_steps=0, soundparity PASS, ctest 12/12, host video exact,
  audio bit-exact vs psgaudio unchanged.

This docs commit adds the final 2 seeds (5A02 4805) + HANDOFF (resume point, status table,
fact 45, next-steps, HEAD) + PROGRESS.
