// The reference Z80 interpreter loop: Cpu::step() — the fetch-decode-execute
// cycle that the recompiled emit REPLACES. This is the only part of the Z80
// core that is "interpreter loop" code; everything else in z80_core.cpp is
// shared per-opcode semantics (the primitives, plus the DD/FD dispatch tables
// exec_main/exec_cb/exec_ed/exec_prefix/exec_xycb that the recompiled emit
// itself calls via recomp_prefix_ix()/iy() — fact 21, shared for parity).
//
// Rule-2 "never linked" split (see HANDOFF): the shipped recompiled build
// (wbml_host_recompiled) links only z80_core.cpp and NEVER this file, so the
// interpreter's fetch-dispatch loop is not present in the shipped binary. The
// reference/verification tools (m1run, soundrun, psgaudio, the tests, and the
// parity/soundparity harnesses) link it.
#include "z80_core.h"

namespace z80 {

// ---------------------------------------------------------------------------
// step()
// ---------------------------------------------------------------------------
void Cpu::step()
{
    check_interrupts();
    m_after_ei = 0;
    u8 op = opcode_read();
    if (halted)
    {
        PC.w--;   // MAME: in HALT the fetched opcode is not dispatched
        return;
    }
    exec_main(op);
}

} // namespace z80
