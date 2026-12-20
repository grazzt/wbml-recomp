# M1 interrupt timing (§5 measurement) and frame-loop structure

## §5 measurement — main-CPU vblank IRQ (independently verified)

Measured from the dev-MAME opcode-fetch trace (`fulltrace.bin`, frames 1090-1300,
1,446,220 M1 records) — re-analyzed and confirmed this session, not just inherited:

- **One vblank IRQ per frame**: 211 opcode fetches at PC=0x0038 across 211 frames
  (distribution `{1 IRQ/frame: 211 frames}`).
- **IM1, vector 0x0038** (the standard IM1 vector; a consistent jump to 0x0038 rules
  out IM2, whose vector would be `[I:data]`).
- **The IRQ always lands in the frame-sync spin loop.** The PC immediately before each
  IRQ delivery is always one of: `0FE7, 0FE3, 1045, 1041, 0FE6, 1044` — the
  `ld a,(0xC001); or a; jr z` wait-for-vblank spin loops (0x0fde/0x103d primitives).
  It never lands mid-arbitrary-code.

### Timing-policy decision

Because the vblank IRQ reliably lands in a known busy-wait spin loop (which only *reads*
0xC001 and changes no RAM), **native safe-point delivery is viable for the main CPU**:
firing the IRQ once per frame at an instruction boundary while the CPU is in that spin
loop reproduces MAME's RAM evolution. The exact spin-loop iteration the IRQ lands on
varies frame-to-frame in MAME (0FE3 vs 1041 vs 1045), but since the spin loop is
RAM-neutral and the handler runs exactly once per frame regardless, this does not affect
the RAM-hash parity target. Counted (T-state-exact) or trace-replay delivery is reserved
as a fallback only if RAM parity later proves sensitive to the landing point.

This mirrors the Daytona result cited in the prompt (vblank lands in the idle loop →
native mode works for vblank). WBML's main CPU has no mid-frame serial interrupt, so the
Daytona "mid-code serial interrupt" caveat does not apply here.

**Follow-up:** the sound CPU has its own interrupt (driver `soundirq_gen`, HOLD_LINE at
scanlines 32/96/160/... ≈ every 64 scanlines) and an NMI from PPI PC bit 7. Its timing is
separate and not yet measured; it matters for M3 (sound), not for main-CPU M1 parity.

## Frame-loop structure (from the prior session's trace analysis; IRQ facts above re-verified)

Source: `wbml-27b-godot/docs/frame_loop.md` (grade [C] trace + [D] MAME source). The
operands/targets there are read from the **data** view (correct — see hardware.md
"MC-8123 fetch routing"); an earlier skeleton that read them from the opcode view was
garbage and was superseded.

- **Main game loop — 0x1b2d**: entered once at boot, loops forever (`jr 1b2d`), one
  iteration per frame. Per-frame order: `call 0fde` (wait-for-vblank, spins on 0xC001
  bit0), then eleven subsystem calls (0x4316, 0x1832, 0x3544, 0x2172, 0x3f3f, 0x3aaf,
  0x20b0, 0x1bf0, 0x1eaf, 0x234e, conditional 0x1bc7), then loop/exit branches.
- **Vblank IRQ handler — 0x0038** (IM1): `di; ex af,af'; exx; ...`; **sets bit0 of RAM
  0xC001** (`ld hl,0xc001; set 0,(hl)` at 0x003b/0x003e); reads PPI PB (0x15) + PC,
  writes PPI PC (0x16); calls per-frame subsystems (0x0187, 0x0161 sprite-RAM ldir copy,
  0x0271, 0x0511, 0x02a4, 0x02c1, 0x06c6, 0x00d1); `exx; ex af,af'; reti`.
- **Frame-sync handshake — RAM 0xC001 bit0**: the IRQ handler SETS it once per frame;
  game code CLEARS it and spins on it (`ld a,(0xC001); or a; jr z`) — a software
  wait-for-vblank. Wait primitives: 0x0fde (wait B frames), 0x103d (wait 1 frame).
  Spin iteration counts ≈ 832/frame (0x1041) + 428/frame (0x0fe3).
- **Sprite-RAM copy — 0x0161** (called from the handler at 0x0055): shadow-buffer →
  hardware sprite-RAM bulk `ldir` (~98.7% of sprite-RAM writes; 77 ldir iterations/frame).
- **All executed code and call/jp targets in the traced window are inside bank0**
  (0x0000-0x7fff); bank1 had no executed code in frames 1090-1300 (attract/idle window).

## M1 implication

The reference interpreter must: run IM1, deliver the vblank IRQ once per frame (native
safe-point), and let the game's own handler + spin loop drive the frame cadence. The
handler's PPI reads/writes (0x15/0x16) and the sprite-RAM ldir need the device model; the
frame-sync flag (0xC001) is plain work RAM the interpreter already models.
---

## M1 execution driver + T-state model (this session)

### tools/m1run — the empirical M1 stack test
Runs the real WBML program on `System1` + our Z80 core, delivers the vblank IRQ
from a T-state frame clock, and logs per-frame RAM hashes (work 0xC000/0x1000,
sprite 0xD000/0x800, palette 0xD800/0x800, FNV-1a/32). ROM-gated (skips 77 without
`build/import`). Usage: `m1run [frames] [frame_period_tstates] [outfile] [dbg] [max_steps]`.

### The interrupt-push requirement (boot blocker, fixed)
MAME's `z80_device::take_interrupt` pushes the return PC (`wm16_sp(m_pc)`) for BOTH
IM1 and IM2 before vectoring. WBML's vblank handler ends in `RET`; without the push
it pops an empty stack (0x0000) and re-enters the reset vector every frame — the boot
RAM-clear restarts forever. Our `Cpu::take_interrupt` now pushes for IM1/IM2. (ctest
still 5/5 — the differential oracle harness does not exercise the interrupt path.)

### T-state model == MAME's nomreq accounting
`tests/diff/test_z80_diff` now compares per-instruction cycles (oracle `m_icount`
decremented vs our `m_tstates` incremented). The System 1 LS161 quirk is gated behind
`Cpu::m_sys1_quirk` (off for the bare-Z80 differential, on for the System 1 board).
Battery T-state differential: **0 mismatches**. The cycle model that matches MAME:
- opcode fetch (M1) 4; operand/mem read/write 3; I/O 4.
- `nomreq` additions: add16/adc_hl/sbc_hl +7; INC/DEC 16-bit +2; push/rst +1;
  call +1; ret +1; jr/jr-cond-taken +5; CB(HL) RMW read +1; block I/O ldi/ldd +2,
  ldir/lddr +5, cpi/cpd +5, rrd/rld +4, ini/ind/outi/outd +1; DD/FD (IX+d) memory +5;
  DD CB +2; xycb rm_reg +1; ex_sp +2.
- OUTI/OUTD flag `t` uses HL-low (L), not C. DD/FD 0x3A re-decodes to LD A,(nn).

### System 1 adjust_cycles (LS161) quirk
system1.cpp "Main CPU clocking": 20MHz crystal -> LS161 divides by 5 (4MHz base), but
by 6 while /M1 is low (opcode fetch), so every fetch is stretched. MAME models it with
`adjust_cycles()`: `m_adjust_cycles=(m_adjust_cycles+2)%5; if(<=1) maincpu->adjust_icount(-1)`
(+1 icount on 2 of every 5 fetches). m1run enables it (`cpu.m_sys1_quirk = true`).
Turning it on made our RAM-hash state SEQUENCE match MAME's.

### Capture-phase divergence (the open M1 item)
MAME's `MACHINE_NOTIFY_FRAME` (the Lua frame notifier) fires at the **video frame
update** (`video.cpp:257`, after rendering — i.e. after the CPU's frame work). Our
m1run samples at the **vblank-IRQ boundary** (before the frame's work). Result: a
~3-frame offset in early boot plus a few transient-frame mismatches, even though the
state sequences agree. NEXT: move the m1run sample phase to match MAME's post-render
point (or equivalently sample after the vblank handler + per-frame subsystem work),
then re-run the 600-frame hash comparison to drive toward exact parity.
