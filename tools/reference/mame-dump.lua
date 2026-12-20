-- Ballercade MAME-side capture: emits ballercade-state-dump-1 blocks.
-- The orchestrator prepends a table named BC (out_path, records,
-- marker_offset, cart). This script never reads an io address: a read of port 0x08
-- would clear the collision flags the program is about to read.
local machine = manager.machine
local cpu = machine.devices[":maincpu"]
local io_space = cpu.spaces["io"]
local owner = BC.cart == "owner"
local owner_checkpoints = { [1] = true, [2] = true, [8] = true, [32] = true, [120] = true }
local control, controls, rotates, writes, modes = 0, 0, 0, 0, 0

-- Direct indexing of the recorded tags only: iterating these userdata tables fails at the pin.
local shares = machine.memory.shares
local share = shares[":videoram"] or shares["videoram"]
assert(share, "BCDUMP no videoram share")
assert(share.size == 4096, "BCDUMP videoram share is not 4096 bytes")

local screen_tag = ":screen"
local screen = machine.screens[screen_tag]
assert(screen, "BCDUMP no screen")
print("BCDUMP screen " .. screen_tag)

assert(type(BC.records) == "number" and BC.records >= 1, "BCDUMP records must be at least 1")
assert(type(BC.marker_offset) == "number" and BC.marker_offset >= 0 and BC.marker_offset <= 4095,
    "BCDUMP marker_offset must be 0 to 4095")
print(string.format("BCDUMP cart %s marker_offset=%d records=%d",
    tostring(BC.cart or "unknown"), BC.marker_offset, BC.records))

-- Palette shadow: last value written to io ports 0 to 7.
local palette = { 0, 0, 0, 0, 0, 0, 0, 0 }
local taps = 0
local tap_ok, tap = pcall(function()
    return io_space:install_write_tap(0x0000, 0xFFFF, "bc-palette", function(offset, data, mask)
        local reg = offset & 0xFF
        if reg < 8 then
            palette[reg + 1] = data & 0xFF
        elseif owner and reg == 0x0b then
            palette[((offset >> 8) & 7) + 1] = data & 0xFF
        elseif owner and reg == 0x0c then
            control = data & 0xff
            controls = controls + 1
            if (control & 4) ~= 0 then rotates = rotates + 1 end
        end
    end)
end)
if tap_ok and tap then
    BC_TAP_SUB = tap
    taps = taps + 1
else
    print("BCDUMP-NOTE palette-untapped")
end

local trace
if owner then
    assert(tap_ok and tap, "BCDUMP missing owner control tap")
    BC_MAGIC_SUB = assert(cpu.spaces["program"]:install_write_tap(0, 0xfff,
        "bc-magic", function()
            writes = writes + 1
            if (control & 4) ~= 0 then modes = modes | 4
            elseif (control & 3) ~= 0 then modes = modes | 1 end
            if (control & 0x40) ~= 0 then modes = modes | 2 end
        end))
    trace = assert(io.open("mame-magic.txt", "w"))
    assert(trace:write("frame control_writes rotate_bit_writes magic_writes modes\n"))
end

local out = assert(io.open(BC.out_path, "w"))
out:write("format=ballercade-state-dump-1\n")
-- Flush at once: a run that never reaches a block must leave a non-empty
-- file so the comparator, not the harness, decides no-alignment.
out:flush()

local function fnv1a64(bytes)
    local h = -3750763034362895579 -- 0xcbf29ce484222325 as signed 64-bit
    for i = 1, #bytes do
        h = (h ~ bytes[i]) * 0x100000001b3
    end
    return h
end

local written = 0
local last_marker = 0
local finished = false
local frame = 0

local function on_frame()
    if finished then
        return
    end
    frame = frame + 1
    if owner then
        assert(trace:write(string.format("%d %d %d %d %d\n", frame, controls, rotates, writes, modes)))
        controls, rotates, writes, modes = 0, 0, 0, 0
        if not owner_checkpoints[frame] then return end
    end
    local bytes = {}
    for i = 0, 4095 do
        bytes[i + 1] = share:read_u8(i)
    end
    local marker = bytes[BC.marker_offset + 1]
    if owner or (marker ~= 0 and marker ~= last_marker) then
        last_marker = marker
        local hex = {}
        for i = 1, 4096 do
            hex[i] = string.format("%02x", bytes[i])
        end
        local pal = {}
        for i = 1, 8 do
            pal[i] = string.format("%02x", palette[i])
        end
        out:write(string.format("frame=%d\n", owner and frame or screen:frame_number()))
        out:write("screen=" .. table.concat(hex) .. "\n")
        out:write(string.format("screen_fnv1a64=%016x\n", fnv1a64(bytes)))
        out:write("palette=" .. table.concat(pal) .. "\n")
        -- port08 is derived, not observed: the program's own IN consumes the
        -- pending flags and the cart draws nothing after it. The program's
        -- read is evidenced by its stored copy inside the screen bytes.
        out:write("port08=00\n")
        written = written + 1
        out:flush()
        print(string.format("BCDUMP block %d marker=%d frame=%d", written, marker, screen:frame_number()))
        if written >= BC.records then
            finished = true
            out:close()
            if trace then assert(trace:close()) end
            print(string.format("BCDUMP summary blocks=%d taps=%d", written, taps))
            machine:exit()
        end
    end
end

-- Keep the subscriptions in globals: a subscription that is garbage collected
-- silently stops delivering callbacks.
BC_FRAME_SUB = emu.add_machine_frame_notifier(on_frame)
