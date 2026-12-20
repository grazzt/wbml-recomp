-- license:BSD-3-Clause
-- ramhash plugin — capture per-frame RAM hashes from MAME for WBML M1 parity.
-- Loaded with:  mame wbml -plugin ramhash ...
-- Writes one line per frame to LOGPATH: "frame workhash spritehash palettehash".
-- Hash is FNV-1a/32 over the same regions m1run hashes, so logs are comparable.

local exports = {
	name = 'ramhash',
	version = '0.0.1',
	description = 'WBML per-frame RAM hash capture for M1 parity',
	license = 'BSD-3-Clause',
	author = { name = 'Qwen 4 35B-A3B Q4' } }

local ramhash = exports

local LOGPATH = os.getenv("WBML_RAMHASH_LOG") or "traces/mame_ramhash.log"
local out, frame, buf, space = nil, 0, {}, nil

local function fnv1a(base, len)
    local h = 2166136261  -- 0x811c9dc5
    for i = 0, len - 1 do
        h = h ~ space:read_u8(base + i)
        h = (h * 16777619) % 4294967296
    end
    return h
end

local function on_frame()
    local ok, err = pcall(function()
        if space == nil then
            out = io.open(LOGPATH, "w")
            if not out then error("cannot open " .. LOGPATH) end
            local dev = manager.machine.devices[":maincpu"]
            if not dev then error("no :maincpu device") end
            space = dev.spaces["program"]
            if not space then error("no program space") end
        end
        frame = frame + 1
        local w  = fnv1a(0xC000, 0x1000)   -- work RAM
        local sp = fnv1a(0xD000, 0x800)    -- sprite RAM
        local p  = fnv1a(0xD800, 0x800)    -- palette RAM
        buf[#buf + 1] = string.format("%d %u %u %u\n", frame, w, sp, p)
        if #buf >= 100 then
            out:write(table.concat(buf)); out:flush(); buf = {}
        end
        if frame >= 700 then emu.exit() end
    end)
    if not ok then
        if out then out:write("# ERROR: " .. tostring(err) .. "\n"); out:flush() end
        emu.exit()
    end
end

function ramhash.startplugin()
    emu.add_machine_frame_notifier(on_frame)
    emu.register_exit(function()
        if out then
            if #buf > 0 then out:write(table.concat(buf)); out:flush() end
            out:close()
        end
    end)
end

return exports
