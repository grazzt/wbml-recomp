# WBML Hardware Notes

Target: MAME set **`wbml`** — *Wonder Boy in Monster Land* (Japan New Ver., MC-8123, 317-0043),
driver `src/mame/sega/system1.cpp`, machine config `sys2xb`.

**Source pin:** `~/mame-src` @ `5b670ad5` (tag `mame0264`), installed binary `/usr/games/mame` 0.264.
**Note:** the source tree carries local dev-only tracing patches (see PROGRESS.md); facts below are
from the *unpatched* driver logic, which the patches do not alter.

Evidence grades (PROMPT §12): **[V]** = verified against MAME source this session ·
**[I]** = inference from general System 1 knowledge, not yet confirmed · **[C]** = capture-verified.

## ROM sets (pinned)

| File | Region | Offset | Size | CRC | SHA1 (MAME `ROM_START(wbml)`) |
|---|---|---|---|---|---|
| epr-11031a.90 | maincpu | 0x00000 | 0x8000 | bd3349e5 | 65cc16e5d3b08429388946df254b8122ad1da339 |
| epr-11032.91 | maincpu | 0x10000 | 0x8000 | 9d03bdb2 | 7dbab23e7c7972d9b51a0d3d046374720b7d6af5 |
| epr-11033.92 | maincpu | 0x18000 | 0x8000 | 7076905c | 562fbd9bd60851f7e4e60b725193395b4f193479 |
| 317-0043.key | maincpu:key | 0x0000 | 0x2000 | e354abfc | 07b0d3c51301ebb25909234b6220a3ed20dbcc7d |
| epr-11037.126 | soundcpu | 0x0000 | 0x8000 | 7a4ee585 | 050436106cced5dcbf40a3d94d48202eedddc3ad |
| epr-11034.4 | tiles | 0x00000 | 0x8000 | 37a2077d | 57f032a98022bf03ff98cb2e563178ba97e4b63c |
| epr-11035.5 | tiles | 0x08000 | 0x8000 | cdf2a21b | db2553866f21e03bd9d668c179be3352adbaf8a6 |
| epr-11036.6 | tiles | 0x10000 | 0x8000 | 644687fa | d6c5bc95da4fc7e81091dcfe6205b6f47d54af76 |
| epr-11028.87 | sprites | 0x00000 | 0x8000 | af0b3972 | 413825f66b84c7e45aa1855131482abead8f7f3b |
| epr-11027.86 | sprites | 0x08000 | 0x8000 | 277d8f1d | 7854673503ed03d276abe971805a11f8c992f6d6 |
| epr-11030.89 | sprites | 0x10000 | 0x8000 | f05ffc76 | f3dbb518240f86430840c3d4cda04bac79c20f69 |
| epr-11029.88 | sprites | 0x18000 | 0x8000 | cedc9c61 | dbe5744f9b6f2a406b52b910dd4e133db7bce6b2 |
| pr11026.20 | color_proms | 0x000 | 0x100 | 27057298 | 654be7abb937bb0720263ee6512e31194662effe |
| pr11025.14 | color_proms | 0x100 | 0x100 | 41e4d86b | a86e8bb0a465d01b04410edfbb82eb96f12b909f |
| pr11024.8 | color_proms | 0x200 | 0x100 | 08d71954 | df045dbfb3d669e4d42fbdba1e7191cd046f7b47 |
| pr5317.37 | lookup_proms | 0x000 | 0x100 | 648350b8 | c7986aa9127ef5b50b845434cb4e81dff9861cd2 |

`mame -rompath . -verifyroms wbml` → good. **[C]** Never mix with `wbmljo`/bootlegs.

## Main CPU

- Z80 (MC-8123 encrypted), clock `MASTER_CLOCK/5` = 20 MHz / 5 = **4 MHz**. **[V]**
- **Encryption [V]:** NEC MC-8123, `src/devices/cpu/z80/mc8123.cpp`. Per-byte decryption keyed by
  12 bits of the (address-transformed) address and an opcode/data flag, indexing a 0x2000 key RAM
  (`317-0043.key` ROM). Key byte 0xFF (after XOR) = no decryption (used for RAM windows).
  Address transform in `decode()`: for ROM image index `i`, `adr = (i >= 0xC000) ? ((i & 0x3FFF) | 0x8000) : i`;
  table select = `bitswap<12>(adr, 15,14,13,12,11,10,8,6,4,2,1,0)`; key index `tbl | (opcode ? 0x0000 : 0x1000)`.
  Algorithm: 8 decrypt functions (type 0..3a/3b) selected by key bit-folding; port verbatim
  (BSD-3-Clause, see THIRD_PARTY.md). MAME decrypts **once at load** into `m_banked_decrypted_opcodes`
  (opcodes) and decrypts data in place in the ROM region. Our importer reproduces exactly this and
  must hash-compare against MAME's decrypted memory.
- **Program banking [V]:** ROM region 0x20000. `0x0000-0x7FFF` fixed; `0x8000-0xBFFF` banked,
  4 entries x 0x4000 (`(0x20000-0x10000)/0x4000`). Bank select: PPI **port B** write ("videomode"),
  `bank0c_custom_w`: `entry = (data & 0x0C) >> 2` — bits 3 and 2 of the videomode byte. Both the
  program map (`bank1`) and the decrypted-opcode map (`bank1d`) switch together.
- **Program memory map (AS_PROGRAM, `system1_map`) [V]:**

| Range | Content |
|---|---|
| 0x0000-0x7FFF | program ROM (fixed bank) |
| 0x8000-0xBFFF | program ROM bank (bank1, 4x16K) |
| 0xC000-0xCFFF | work RAM ("ram") |
| 0xD000-0xD7FF | sprite RAM ("spriteram") |
| 0xD800-0xDFFF | palette RAM (writes go to `paletteram_w`) |
| 0xE000-0xEFFF | video RAM window (4 KB, banked by `m_videoram_bank`; 8 pages exist) |
| 0xF000-0xF3FF | mixer collision R/W |
| 0xF400-0xF7FF | mixer collision reset (W) |
| 0xF800-0xFBFF | sprite collision R/W |
| 0xFC00-0xFCFF+ | sprite collision reset (W) |

- **Decrypted opcode map (AS_OPCODES, `banked_decrypted_opcodes_map`) [V]:** identical layout;
  0x0000-0x7FFF via `bank0d` (whole decrypted image, fixed base), 0x8000-0xBFFF via `bank1d`.
  RAM/spriteram/paletteram shared (no decryption — key 0xFF entries).
- **Interrupts [V/I]:** vblank ("screen") → `irq0_line_hold` = **IM2-style IRQ0 hold**; vector byte
  comes from the data bus (I register) — exact delivery policy to be measured (§5 of PROMPT).
  NMI: not wired for System 2 (only `sound_control` drives sound-CPU NMI). **Verify vector value from trace.**
- **Clock quirk [V]:** `adjust_cycles`: an LS161 divider makes every opcode fetch (M1) cost 2 extra
  20 MHz clocks = 2/5 Z80 cycles; driver emulates via `adjust_icount(-1)` when `m_adjust_cycles<=1`
  (pattern `(n+2)%5`). Affects only cycle-exact timing, not instruction semantics.
- **I/O map (`system1_ppi_io_map`, mask 0x1F) [V]:** 8255 PPI.

| Port | Content |
|---|---|
| 0x00 | P1: joystick + buttons (INPUT_PORTS "P1", see below) |
| 0x04 | P2: player 2 / unknown bits |
| 0x08 | SYSTEM: coin(s), start, service, pause |
| 0x0C | SWA: DIP2 |
| 0x0D | SWB: DIP1 (alt) |
| 0x10 | SWB: DIP1 |
| 0x14-0x17 | 8255 PPI control/data: PA→sound latch, PB→videomode/bank, PC→sound control |

- **8255 PPI roles [V]:** Port A out → `soundport_w` (write to sound latch, +100 µs perfect quantum);
  Port B out → `videomode_w` (bank select bits 3-2; bit 0 coin counter; bit 4 blank; bit 7 flip;
  bit 6 → MCU IRQ — unused here, no MCU on wbml); Port C out → `sound_control_w`
  (bit 0 mute, inverted (XOR 1); bit 7 → sound CPU **NMI** inverted (0 ⇒ asserted);
  bits → `videoram_bank_w` VRAM banking). tri-state defaults PA=0x00 PB=0x40 PC=0x80.
- **Inputs (wbml) [V]:** `INPUT_PORTS_START(wbml)` includes `choplift`; SWA/DIP2 = demo sounds;
  SWB DIP1: bit 1 demo-sounds (odd naming in driver), bits 3-2 lives (3/4/5/free-play),
  bit 5 bonus life, bit 6 difficulty, bit 7 test mode, bit 8 unused. Exact P1/P2/SYSTEM bit maps:
  re-read `INPUT_PORTS_START(choplift)` when wiring host input.
- **R register:** TBD — search recompiled code for `ED 5F`/`ED 4F` (§9.7).
- **Self-modifying code:** the MC-8123 decrypts data reads too; a program reading "code" bytes gets
  decrypted data. Runtime RAM code execution not yet ruled in/out — tracer must watch (§3).

## Sound CPU

- Plain Z80 (no encryption) @ `SOUND_CLOCK/2` = **4 MHz**. ROM 0x8000 `epr-11037.126` **[V]**.
- **Map (`sound_map`) [V]:** 0x0000-0x7FFF ROM; 0x8000-0x87FF RAM mirrored 0x1800 (0x8000,0x9800,0xB000);
  0xA000 → SN#1 write (mirror 0x1FFF); 0xC000 → SN#2 write; 0xE000 → `sound_data_r` read (ack sound latch).
- **IRQ [V]:** `soundirq_gen` timer at scanlines 32, 96, 160, ... → `set_input_line(0, HOLD_LINE)`
  (IM2 bus-driven vector; auto-ack). Period = 64 scanlines ≈ 1.065 ms.
- **NMI [V]:** PPI PC bit 7, active low (bit clear ⇒ NMI asserted); deasserted when bit set.
- **Command latch [V]:** main CPU writes byte to 8255 PA → GENERIC_LATCH_8; sound CPU reads it at
  0xE000 which also toggles PPI PC6 (ack). **The 0xE000 read is the handshake.**
- **Sound chips [V]:** two SN76489A. SN0 clock `SOUND_CLOCK/4` = 2 MHz, gain 0.50.
  SN1 clock `SOUND_CLOCK/2` = 4 MHz, gain 0.50 (jumper-selectable on real hardware; MAME default).
- **Mute [V]:** PPI PC bit 0, inverted sense on System 2 (`m_mute_xor=1`).

## Video

- Screen [V]: `set_raw(MASTER_CLOCK/2 = 10 MHz, htotal 640, hblanks 0..512 visible? , vtotal 260, 0..224)`
  → provisional refresh 10e6/640/260 ≈ **60.096 Hz**; visible 512x224. Orientation ROT0. **[V from driver; provisional until measured]**
- Tilemaps [V]: System 2 → **8 pages** of 4 KB videoram (`video_start_common(8)`), each a 32x32 grid
  of 8x8 tiles, row-scan, transparent pen 0. GFX decode `gfx_system1` (2bpp planar, MSB-first —
  verify element layout when implementing renderer).
- System 2 screen update (`screen_update_system2`) **[V]**:
  - Foreground = tilemap page 0.
  - 4 background layers: page = `VRAM[0x740|0x742|0x744|0x746] & 7` (offsets within the 4 KB window).
  - X scroll (no flip): `(VRAM[0x7C0] | VRAM[0x7C1]<<8) & 0x1FF) - 512 + 10`, same for all 32 rows
    (rowscroll table filled with the same value — System 2 has **no per-row scroll**, that's the
    `sys2row` variant used by other games).
  - Y scroll: `VRAM[0x7BA]`. Flip-screen variant reads `VRAM[0x7F6..7]`, `VRAM[0x784]`.
  - Sprite X offset +14 (no flip) / -14 (flip).
- **VRAM banking [V]:** `sound_control_w` (PPI PC) stores `m_videoram_bank`; `videoram_w` maps
  `offset |= 0x1000 * ((m_videoram_bank >> 1) % (m_tilemap_pages / 2))` → window 0xE000 selects
  among pages in pairs. **Exact WBML usage TBD from traces** (which pages get written when).
- **Palette [V]:** System 2 style: palette RAM byte = index into 3x256 color PROMs
  (R,G,B PROMs at color_proms+0x000/+0x100/+0x200). RGB weights per bit: `0x0e, 0x1f, 0x43, 0x8f`
  (resistor packs 250/495/995 Ω). 256 palette entries (0x800 bytes palette RAM, first 256 used?).
  Note: `system1_palette` sets 2048 entries with `set_entries(2048,256)` — sprite palette base is
  `spritenum*0x10` (see below) so effective sprite palette space is 32*16=512 offsets... resolve
  against `paletteram_w` when implementing.
- **Sprites [V]** (`draw_sprites`): sprite RAM 0xD000-0xD7FF, 32 entries x 16 bytes.
  Per entry: `[0]=top(y+1), [1]=bottom(y+1) (rows), [2..3]=x (16-bit, low 9 bits used) + flags,
  [4..5]=stride, [6..7]=source address in 32Kx4 sprite bank, [3] bits 7/5/3 → 3-bit bank select
  (0..7, mod 4 banks), byte0==0xFF ⇒ disable all sprites from here on.
  Data: 4bpp packed, **2 pixels per byte, terminated by nibble 0x0F**, addresses ≥ 0x8000 count
  down (horizontal flip via address direction). Color nibble 0 = transparent. No per-scanline
  sprite limit in MAME's model (all 32 drawn, later sprites under? — check draw order/priority vs
  tilemap in `video_update_common`; **flip/priority bits TBD** — this driver's format has no flip
  bits; flips come from screen flip only).
  Palette: sprite pixel color c (1..15) drawn as `c | (spritenum<<4)` → palette RAM offset lookup.
- **Collision registers [V, presence]:** mixer collision (64 bytes summary, 0xF000), sprite
  collision (1024 bytes, 0xF800) with reset writes; `VIDEO_ALWAYS_UPDATE` set "for proper hardware
  collisions". Whether WBML reads them for gameplay: **TBD from traces** (likely — Westone games
  use hardware collision). Reads return summary bytes.
- **Video blank/flip [V]:** videomode bit 4 = blank, bit 7 = flip screen.

## DIPs / persistence

- No NVRAM device in driver; high scores presumably in work RAM (**TBD**). Save-state only.
- Coin counters via videomode bit 0 **[V]**. No watchdog device on this driver for wbml **[V]**.
- No MCU on wbml (sys2xb has no `mcu()` call) **[V]** — the "protection" is only MC-8123 encryption.

## Timing summary (provisional)

- Main CPU 4 MHz, sound CPU 4 MHz (both derived from 20/8 MHz crystals via divider chips).
- Raw video clock 10 MHz, 640 dots/line, 260 lines/frame → 60.096 Hz. Sound IRQ every 64 scanlines
  (≈ 1.065 ms ≈ 95.6 µs*... recompute: 64 lines / 260 lines per frame / 60.096 Hz ≈ 4.096 ms).
- `set_maximum_quantum(1/6000 s)`.
- Interrupt placement policy: **not decided** — PROMPT §5 measurement pending.

## MC-8123 fetch routing (CRITICAL — verified against MAME z80.cpp lines 3484-3485)

The MC-8123 decrypts **opcode fetches** (M1 cycles) and **data/operand reads**
(non-M1 cycles) with different keying, producing two views (see §Main CPU /
decryption). MAME routes the Z80's accesses accordingly:

- `rop()` opcode fetch  -> `m_opcodes` -> **AS_OPCODES** = the *opcode* view
  (`main_opcodes.bin`).
- `arg()/arg16()` operand/immediate/displacement reads -> `m_args` -> **AS_PROGRAM**
  = the *data* view (`main_data.bin`).
- `rm()/wm()` data reads/writes -> `m_data` -> **AS_PROGRAM** (data view + RAM).

So for an instruction in ROM, the **opcode byte** comes from the opcode view but its
**operand bytes** come from the data view. Concretely, the reset vector's opcode-view
bytes are `f3 31 01 a4 c3 e2 07` (DI; LD SP,nn; JP nn), but `LD SP,nn`'s operand and
the `JP` target are read from the *data* view at the same addresses — so the actual
SP/load target differ from the opcode-view literal. The runtime (`src/runtime/system1.cpp`)
and Z80 core (`opcode_read` vs `arg_read`) implement exactly this split; `tests/test_runtime`
verifies it. Getting this backwards makes the CPU execute garbage from the first instruction.
