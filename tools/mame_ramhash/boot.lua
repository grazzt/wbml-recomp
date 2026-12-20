-- ramhash boot.lua — capture MAME's per-frame RAM hashes for WBML M1 parity.
--
-- MAME auto-loads boot.lua from -pluginspath <dir>; invoke with:
--   mame wbml -rompath . -video soft -sound none -nothrottle \
--        -seconds_to_run N -pluginspath <this dir>
-- Writes traces/mame_ramhash.log, one line per frame:
--   frame  workhash  spritehash  palettehash
-- Hash = FNV-1a/32 over the same regions tools/m1run hashes, so the two logs
-- are directly comparable.
--
-- Two hard-won requirements (do not regress):
--  1. The frame-notifier callback MUST be retained in a global (_G.rh_notifier).
--     Otherwise Lua GCs the closure after the first frame and only ONE frame is
--     ever captured. (Cost us a lot of time to find.)
--  2. Bound the run with -seconds_to_run so MAME exits cleanly. Do NOT call
--     emu.exit() inside the notifier: it throws, the surrounding pcall swallows
--     it, and the machine keeps running (we then have to kill -9 it).
--  3. Resolve manager.machine lazily on the first frame — it is null at plugin
--     load time.

local LOGPATH = os.getenv("WBML_RAMHASH_LOG")
    or "traces/mame_ramhash.log"

local out, frame, buf, space = nil, 0, {}, nil

-- FNV-1a/32; mask to 32 bits after each multiply so it matches the C++ uint32_t
-- arithmetic in tools/m1run exactly.
local function fnv1a(base, len)
    local h = 2166136261  -- 0x811c9dc5
    for i = 0, len - 1 do
        h = h ~ space:read_u8(base + i)
        h = (h * 16777619) % 4294967296
    end
    return h
end

_G.rh_notifier = emu.add_machine_frame_notifier(function()
    local ok, err = pcall(function()
        if space == nil then
            out = io.open(LOGPATH, "w")
            if not out then error("cannot open "..LOGPATH) end
            local dev = manager.machine.devices[":maincpu"]
            if not dev then error("no :maincpu device") end
            space = dev.spaces["program"]
            if not space then error("no program space") end
        end
        frame = frame + 1
        local w  = fnv1a(0xC000, 0x1000)   -- work RAM
        local sp = fnv1a(0xD000, 0x800)    -- sprite RAM
        local p  = fnv1a(0xD800, 0x800)    -- palette RAM
        buf[#buf+1] = string.format("%d %u %u %u\n", frame, w, sp, p)
        if #buf >= 100 then out:write(table.concat(buf)); out:flush(); buf = {} end
    end)
    if not ok and out then out:write("# ERR "..tostring(err).."\n"); out:flush() end
end)

emu.add_machine_stop_notifier(function()
    if out then
        if #buf > 0 then out:write(table.concat(buf)); out:flush() end
        out:close()
    end
end)
