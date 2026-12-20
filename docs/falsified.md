# Falsified readings

Each entry: the tempting reading, the decisive evidence, and what's true.
(newest at top)

---

## F6. "The recompiled native code can run the game as-is" — FALSIFIED → RESOLVED 2026-12-19 (M-recomp integration experiment → per-instruction interrupt runtime)

- **Tempting reading:** the `z80recomp --emit` output compiles cleanly (0 errors) and is a faithful
  native transcription of the Z80 program, so running `wbml_recompiled(cpu)` against the real
  System 1 board should simply run the game.
- **Decisive evidence:** run from reset it executes real game code (reset vector → init → a
  vblank-wait poll at 0xC6: `ld a,($C001); or a; jr z $00C6`) then hangs. A loop-guard inserted at
  backward gotos proved the poll's back-edge (0xCA) executed **500,000,000** times. The work-RAM
  flag `$C001` it waits on is set by the IM1 handler (0x38), but the recompiled code is **one native
  function and cannot be interrupted**, so the handler never runs and the flag stays 0. Pre-setting
  the flag fails (init clears work RAM first); force-reading it runs the game unfaithfully.
- **What's true (updated 2026-12-19 — resolution):** the original emit indeed had **no interrupt
  checks** and could not interleave with the interrupt-driven game. The fix is now **implemented** —
  but not as originally prescribed (safe-point-only): safe-point-only delivery lands mid-code and
  diverges (the vblank handler reads work-RAM the intervening instructions wrote), so the emitter
  checks **every instruction** (`if (cpu.m_tstates >= g_next_irq || g_irq_line) recomp_irq(...)`) and
  dispatches IM1 (`fn_56`) on the `k*66560` frame clock, with the handler tail-jump longjmping to the
  driver to re-dispatch. The recompiled code now **runs 80 vblank frames (frames 0–79 bit-identical
  to MAME 0.264)**. What remains is narrower than the original wall: a frame-80 **data** divergence
  (one register value, PC/T identical) and a frame-81 **cross-procedure fallthrough** trap — the
  latter IS the dispatch-loop restructure (a fallthrough that leaves a native function must re-dispatch
  through the driver, not `recomp_trap`). See HANDOFF.md "The path forward." Every emitted
  instruction remains runtime-proven identical to the interpreter by `z80_emit_gate`.

## F1. "The installed MAME binary matches the patched source tree" — FALSIFIED (2026-12-17)

- **Tempting reading:** PROGRESS/prompt says binary at `/usr/games/mame` matches `~/mame-src`;
  version strings both say 0.264, so assume the local `WBML_*` trace hooks are available.
- **Decisive evidence:** `strings /usr/games/mame | grep -c 'WBML_PCLOG\|WBML_FULLTRACE\|WBML_EXEC_CMD'`
  → 0, while `git -C ~/mame-src diff` shows those hooks are uncommitted local modifications to
  `system1.cpp/.h`, `system1_v.cpp` (objects in `build/linux_gcc` rebuilt Dec 17, final link missing).
- **What's true:** the installed binary is vanilla 0.264. The trace hooks exist only in the source
  tree; a patched binary must be (re)linked from `~/mame-src` before those hooks can be used.
  Any future evidence citing `WBML_*` env behaviour must name the patched binary explicitly.
  **UPDATE 2026-12-17:** a patched binary *does* exist at `~/mame-src/mame` (519 MB, linked
  Dec 17 15:15:46, `mame0264-dirty`, contains `WBML_PCLOG`/`WBML_FULLTRACE`/etc. per `strings`/`nm`).
  The "final link missing" reading was wrong — the link target is `~/mame-src/mame` (TARGETDIR
  resolves to the source root), not `build/linux_gcc/bin/.../mame`.

## F2. "My hand-port of MC-8123 `decrypt_type1b` matches MAME" — FALSIFIED (2026-12-17)

- **Tempting reading:** transcribing the eight `decrypt_typeN` functions by hand from
  `mc8123.cpp` and assuming a clean port.
- **Decisive evidence:** compiled MAME's *actual* `mc8123.cpp` decrypt functions verbatim
  (real `bitswap`/`BIT`/`BITS` from `coretmpl.h`) into a standalone harness and diffed against
  my port over the full 0x20000 image. 38352 bytes differed; after excluding the unmapped region
  hole (see F3) all 5584 remaining diffs were exactly bit0, isolated to `decrypt_type1b`.
  Root cause: MAME's last line is `if (BIT(param,0)) val ^= BITS(6,2,1,0);` — my port dropped the
  `,0` and wrote `BITS(6,2,1)`.
- **What's true:** MAME `decrypt_type1b` ends with `BITS(6,2,1,0)` (0x47). Fixed in
  `src/runtime/mc8123.cpp`. After the fix my decrypted opcode image is **byte-identical** to
  MAME's runtime `m_banked_decrypted_opcodes` dump (SHA1 `ba1dccfd8306f394b06158c06f3594d79a079351`,
  0 diffs over 0x20000) and the data view matches MAME-verbatim (0 diffs). **Lesson: never hand-
  transcribe the decrypt tables — diff against a verbatim compile of the pinned MAME source.**
  A regression test (`tests/test_decrypt`) now does exactly that.

## F3. "The maincpu region hole (0x08000-0x0FFFF) should be filled 0xFF" — FALSIFIED (2026-12-17)

- **Tempting reading:** EPROM blanks read as 0xFF, so fill the unmapped region hole with 0xFF.
- **Decisive evidence:** the 32768 non-bit0 diffs in F2's comparison were *all* in region offsets
  0x08000-0x0FFFF — covered by no `ROM_LOAD` (bank0 = 0x0000-0x7FFF, banked = 0x10000+) and never
  CPU-mapped. Brute-forcing the raw fill against MAME's decrypted hole: only **0x00** reproduces
  MAME's bytes (`decrypt(0x00 @0x08000)=ed` == MAME; `decrypt(0xff)=ff` != MAME's `ed`).
- **What's true:** MAME leaves the hole 0x00. `romimport` now fills 0x00 so the full image hashes
  equal. The hole is never executed, so this affects only the hash-compare gate, not behaviour.

## F4. "The `wbmld` bootleg CRCs validate MAME's decode()" — already known, re-confirmed (2026-12-17)

- The `wbmld` set is an mpatou decryption bootleg whose decryptor disagrees with MAME's `decode()`
  on ~30% of bank1hi (data-like) bytes; it is **not** a valid oracle for MAME's output. The valid
  oracle is MAME's own `decode()` (verbatim compile) and its runtime memory dump. (Prior session
  `wbml-27b-godot/docs/verification/mc8123.md` reached the same conclusion.)

## F5. RESOLVED (transient): patched-MAME `WBML_PCLOG` timer "did not fire" (2026-12-17)

- **Observation (earlier today):** running `~/mame-src/mame wbml` with `WBML_PCLOG=1` under
  `xvfb-run`, the machine ran frames (Lua notifier fired; `utime` climbed) and the env var was in
  `/proc/PID/environ`, yet `dumps/decrypted_runtime.bin` / `/tmp/pchist.bin` never appeared across
  many 30-60 s runs.
- **Resolution:** the non-fire was **not reproducible** once stale state was cleared. The *exact*
  originally-failing config (xvfb-run, no `-nothrottle`, no `-seconds_to_run`, `timeout -s KILL`)
  fires the hook reliably on a clean run. The earlier failures coincide with having spawned many
  concurrent mame/Xvfb instances (stale `Xvfb :100/:101`, duplicate mame PIDs observed) — i.e.
  environmental, not a defect in the hooks or the build.
- **Reliable headless oracle invocation (confirmed repeatedly):**
  `env WBML_PCLOG=1 ~/mame-src/mame wbml -rompath <romdir> -video soft -sound none -nothrottle -seconds_to_run <N>`
  (`-video soft` avoids any X/OpenGL dependency; `-seconds_to_run N` bounds machine time and exits
  cleanly; `-nothrottle` runs unthrottled). A fresh dump produced this way is byte-identical to the
  committed decrypt output (SHA1 `ba1dccfd...`).
- **Caveat still open:** the MAME *stdin debug console* did not respond and the *Lua `debugger`
  interface* segfaulted in early probes — those paths are NOT yet usable for the M1 trace plugin.
  The C++ `WBML_*` hooks (PCLOG/FULLTRACE/TRACE/WTRACE/EXEC_CMD/PIXDUMP) ARE usable via the
  invocation above. Re-test the Lua debugger before relying on it; prefer the C++ hooks or Lua
  memory-read (`manager.machine.devices[...].spaces[...]`) which do work.
