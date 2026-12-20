// Z80 flag tables — verbatim port of MAME 0.264 src/devices/cpu/z80/z80.cpp
// device_start() table initialisation (lines 3345-3420).
// license: BSD-3-Clause (MAME contributors) — see THIRD_PARTY.md
//
// Do not "clean up" the arithmetic: the half-carry/overflow/carry conditions
// and the undocumented X/Y bit folding are the oracle behaviour. Diff against
// the pinned MAME source before changing anything (see tests/test_z80_flags).

#include "z80_flags.h"
#include <cstdlib>

namespace z80 {

namespace {

struct FlagTablesStore : FlagTables {
    uint8_t add_storage[2 * 256 * 256];
    uint8_t sub_storage[2 * 256 * 256];
    FlagTablesStore()
    {
        SZHVC_add = add_storage;
        SZHVC_sub = sub_storage;
    }
};

const FlagTablesStore &store()
{
    static FlagTablesStore t;
    static bool init = false;
    if (!init)
    {
        init = true;
        uint8_t *padd = &t.SZHVC_add[0 * 256];
        uint8_t *padc = &t.SZHVC_add[256 * 256];
        uint8_t *psub = &t.SZHVC_sub[0 * 256];
        uint8_t *psbc = &t.SZHVC_sub[256 * 256];
        for (int oldval = 0; oldval < 256; oldval++)
        {
            for (int newval = 0; newval < 256; newval++)
            {
                // add or adc w/o carry set
                int val = newval - oldval;
                *padd = (newval) ? ((newval & 0x80) ? SF : 0) : ZF;
                *padd |= (newval & (YF | XF)); // undocumented flag bits 5+3
                if ((newval & 0x0f) < (oldval & 0x0f)) *padd |= HF;
                if (newval < oldval) *padd |= CF;
                if ((val ^ oldval ^ 0x80) & (val ^ newval) & 0x80) *padd |= VF;
                padd++;

                // adc with carry set
                val = newval - oldval - 1;
                *padc = (newval) ? ((newval & 0x80) ? SF : 0) : ZF;
                *padc |= (newval & (YF | XF)); // undocumented flag bits 5+3
                if ((newval & 0x0f) <= (oldval & 0x0f)) *padc |= HF;
                if (newval <= oldval) *padc |= CF;
                if ((val ^ oldval ^ 0x80) & (val ^ newval) & 0x80) *padc |= VF;
                padc++;

                // cp, sub or sbc w/o carry set
                val = oldval - newval;
                *psub = NF | ((newval) ? ((newval & 0x80) ? SF : 0) : ZF);
                *psub |= (newval & (YF | XF)); // undocumented flag bits 5+3
                if ((newval & 0x0f) > (oldval & 0x0f)) *psub |= HF;
                if (newval > oldval) *psub |= CF;
                if ((val ^ oldval) & (oldval ^ newval) & 0x80) *psub |= VF;
                psub++;

                // sbc with carry set
                val = oldval - newval - 1;
                *psbc = NF | ((newval) ? ((newval & 0x80) ? SF : 0) : ZF);
                *psbc |= (newval & (YF | XF)); /* undocumented flag bits 5+3 */
                if ((newval & 0x0f) >= (oldval & 0x0f)) *psbc |= HF;
                if (newval >= oldval) *psbc |= CF;
                if ((val ^ oldval) & (oldval ^ newval) & 0x80) *psbc |= VF;
                psbc++;
            }
        }

        for (int i = 0; i < 256; i++)
        {
            int p = 0;
            if (i & 0x01) ++p;
            if (i & 0x02) ++p;
            if (i & 0x04) ++p;
            if (i & 0x08) ++p;
            if (i & 0x10) ++p;
            if (i & 0x20) ++p;
            if (i & 0x40) ++p;
            if (i & 0x80) ++p;
            t.SZ[i] = i ? i & SF : ZF;
            t.SZ[i] |= (i & (YF | XF)); // undocumented flag bits 5+3
            t.SZ_BIT[i] = i ? i & SF : ZF | PF;
            t.SZ_BIT[i] |= (i & (YF | XF)); // undocumented flag bits 5+3
            t.SZP[i] = t.SZ[i] | ((p & 1) ? 0 : PF);
            t.SZHV_inc[i] = t.SZ[i];
            if (i == 0x80) t.SZHV_inc[i] |= VF;
            if ((i & 0x0f) == 0x00) t.SZHV_inc[i] |= HF;
            t.SZHV_dec[i] = t.SZ[i] | NF;
            if (i == 0x7f) t.SZHV_dec[i] |= VF;
            if ((i & 0x0f) == 0x0f) t.SZHV_dec[i] |= HF;
        }
    }
    return t;
}

} // namespace

const FlagTables &flags() { return store(); }

} // namespace z80
