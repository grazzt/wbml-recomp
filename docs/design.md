# Design

Static recompilation of *Wonder Boy in Monster Land* (Sega System 1/2, MAME set `wbml`) to native
C++20. Full task specification: `PROMPT-recompd.md` (authoritative). This file records
decisions and divergences from the generic design.

## Layers (PROMPT §2)

1. **Generated game code** (gitignored `build/gen/`): one C++ function per Z80 procedure,
   keyed `(bank, addr)`, produced offline by `tools/z80recomp` from the user's ROMs.
2. **System 1 runtime** (`src/runtime/`): memory bus (flat arrays + MMIO page table), bank latches,
   sound latch, SN76496 model, tile/sprite/palette model, interrupt policy, input/DIP/coin.
3. **Host layer** (`src/host/`): SDL3 window/audio/input; `src/app/` frame loop.

## Decisions log

- **D1 (2026-12-17): MC-8123 decryption ported from MAME's BSD-3 `mc8123.cpp`** rather than
  re-derived. The decrypt tables/algorithm are by Nicola Salmoria/David Widel, BSD-3-Clause.
  We port `decrypt_internal` + type functions verbatim-in-spirit into `src/runtime/mc8123.*`
  (audited copy recorded in THIRD_PARTY.md). Verification: hash-compare decrypted images against
  MAME's decrypted memory (WBML_PCLOG dump / debug interface) — gate "Decrypt" per PROMPT §6.
- **D2 (RESOLVED): host toolkit = SDL3 via CMake FetchContent** (pinned `release-3.4.22`, gated
  behind `WBML_BUILD_HOST=OFF` so the default build/CI is untouched). Runtime and tools have no SDL
  dependency. The host layer (`src/host/`) now has video (M2 renderer -> SDL3), input (MAME
  system1_generic mapping), and `wbml_host_recompiled` — which runs the statically recompiled emit
  with SDL3 video + input, reproducing the interpreter host's 113842 px. Audio *generation* is proven
  standalone (`tools/psgaudio`, 0.9967 envelope corr vs MAME); audio *in* the host is next.
- **D3 (RESOLVED): native safe-point vblank delivery.** §5 measurement (docs/m1-timing.md)
  confirmed one IM1 vblank IRQ/frame landing in the RAM-neutral wait-for-vblank spin loop,
  so firing the IRQ once per frame at an instruction boundary reproduces MAME's RAM evolution.
  m1run implements this with a T-state frame clock; the System 1 `adjust_cycles` (LS161)
  quirk is enabled (`Cpu::m_sys1_quirk`). Counted/trace-replay delivery reserved as fallback.
- **D4 (2026-12-18): Z80 T-state model mirrors MAME's `nomreq_ir`/`nomreq_addr` accounting**
  (see docs/m1-timing.md). Verified per-instruction against the MAME oracle
  (`tests/diff/test_z80_diff`, battery 0 cycle mismatches). The LS161 quirk is gated behind
  `Cpu::m_sys1_quirk` so the bare-Z80 differential stays quirk-free.
- **D5 (M-recomp, updated 2026-12-19): native-function-per-procedure emit + a PER-INSTRUCTION
  interrupt check.** The recompiler (`tools/z80recomp`) emits one C++ function per procedure
  (`fn_<addr>(Cpu&)`), each instruction a call to a shared **public** `z80::Cpu` primitive (one
  definition of each instruction, shared with the interpreter) plus a per-instruction interrupt
  check `if (cpu.m_tstates >= g_next_irq || g_irq_line) recomp_irq(cpu, addr)`. `recomp_irq` mirrors
  `Cpu::take_interrupt` for IM 0/1/2 (T(2) latency + per-mode T + bare `wm16_sp` push, HOLD_LINE
  ack) and native-calls the recompiled 0x38 handler (`fn_56`); a handler tail-jump (`ex (sp),hl`)
  longjmps to the driver, which re-dispatches via `recomp_dispatch`. Delivery is **per-instruction,
  not safe-point-only** — safe-point-only lands mid-code and diverges (the vblank handler reads
  work-RAM the intervening instructions wrote); a held IRQ (asserted while IFF1=0) is delivered at
  the first IFF1=1 instruction. The frame clock keys on `k*66560` T-states and parity is keyed on
  `m_tstates` (never wall time), so a native-speed run fires IRQs at the correct emulated instants.
  This runs the game **all 661 vblank frames bit-identical to MAME 0.264 work-RAM**, 100% native
  (the interpreter fallback is REMOVED per rule 2). Cross-procedure control transfers cannot be C++
  `goto`s (labels are function-scoped); the dispatch restructure emits them as `recomp_xfer`
  transfers (set PC, longjmp to the driver, re-dispatch) — see HANDOFF.md "The path forward"
  (RESOLVED) + facts 26-32.

## Trace format

See `docs/trace-format.md` (stub until M0 plugin lands).
