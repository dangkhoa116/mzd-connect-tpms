--[[
tpmsd.lua - TPMS daemon for Mazda Connect (CMU150, v74).
Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
SPDX-License-Identifier: LicenseRef-Proprietary

Keeps /tmp/tpms/data.json current for the HMI add-on (tpms.js). The JSON
matches ../decoder.py, which is the reference for the frame decoding.

It reads the same lines from either source, because both speak the bridge's
protocol:
  - the ESP32 bridge on a serial port (/dev/ttyACM0), or
  - the software-only route, where libtpms-v3 inside bds talks to the box
    over the car's own Bluetooth and writes the lines to a FIFO
    (/tmp/tpms/tpms.fifo). See ../v3/README.md.

Lines (see ../v3/v3.c):
  F <hex>                      one BLE notification from the THACO box
  C <hex>                      ICAR FFE4 notification (experimental FC protocol)
  V <hex>                      VIETMAP TW50 FFE2 notification (experimental,
                               ../TW50.md)
  H <state> <age_ms> <rssi>    heartbeat, once a second
  I <text>                     information, copied to the log
  A <addr> <rssi> <hex ad>     the advertising data of a TPMS sensor that
                               broadcasts its own readings (no box)
  B <addr> <rssi> <hex ad>     candidate 70mai receiver advertising (four wheels)
  D <round> <type> <addr> <event> <rssi> <hint> <ad>  discovery
  R <id> <live|back|off>     radio acknowledgement on the software route
  X <id> <live|back> <line>  generation envelope for all other messages
  J <active|passive> <rounds>  scan status
  K <epoch> <F|C|V> <hex>     pinned connection only
  K <epoch> <phase> H ...     pinned heartbeat and connection state

Plain Lua 5.1 (the CMU's /usr/bin/lua): no C modules, no bit library.

  lua tpmsd.lua                          run on the car
  lua tpmsd.lua --dev /dev/ttyACM0 --out /tmp/tpms/data.json
  lua tpmsd.lua --once lines.txt         decode a file of bridge lines, print the JSON
  lua tpmsd.lua --map /data_persist/tpms/map --cfg /data_persist/tpms/cfg

Besides decoder.py's keys, data.json carries "seq", a counter that goes up on
every write (at least once a second while the bridge is up, from its
heartbeat). tpms.js treats the data as stale when seq stops changing, which
catches a hung daemon or bridge that "connected" and "age" alone would not.

Tyre rotation: the receiver keeps reporting a sensor at the position it was
learnt at. The map file (written by tpms-cmd.lua when the driver swaps two
tyres on the screen) says which receiver slot is now at each position:
one line "fl fr rl rr" = the slots at FL, FR, RL, RR. No file = not rotated.

Alert settings: the cfg file (same writer) is one line
"low 2.5 high - temp 90 home off notify on"; "-" = not set. data.json echoes it as
"cfg", and the HMI warns below "low"/above "high" bar and above "temp" °C.
"limits" stays the receiver's own (the THACO app sets those on the box), so
the HMI can show both. "home" and "notify" (true/false, null = not set) are
the on/off switches for the home-screen widget and the status-bar notification.
The same "cfg" also goes to cfg.js beside the cfg file (TPMS_SAVED({...});),
rewritten only when it changes. tpms.js loads it over file:// as it starts,
the way MMUI hands the stock HMI its settings at every start, so the saved
skin and language are there before this daemon or the loopback service are.

Sensors with no box (16 Oct 2026): A lines are decoded by brand (BRANDS
below). What was heard lately goes into data.json as "near", for the screen's
Learn sensors page; an advertiser the library let through that no decoder
knows is listed as brand "?" and its raw data kept in unknown-tpms.log, so
the next brand can be added from a real capture. The sensors file (written
by tpms-cmd.lua /learn) is one line "fl <id> fr <id> rl <id> rr <id>", "-"
for none, ids being the sensors' addresses. File keys are source slots;
the learning API and JSON expose physical wheels through the rotation map.
When it names any sensor, the
tyres come from those sensors instead of the box, data.json says
"src":"sensors" and "learned" (wheel -> id, null for none), "age" is the
time since the newest of them was heard. Previous readings are retained
until the sensor reports again. The
"limits" falls back to the THACO box's factory values (1.8 / 3.2 bar, 75 C),
since a sensor has none of its own.
]]

local VERSION = "1"

local opt = {
    dev = "/dev/ttyACM0",
    out = "/tmp/tpms/data.json",
    dir = "/tmp/tpms",
    once = nil,
    map = "/data_persist/tpms/map",
    cfg = "/data_persist/tpms/cfg",
    last = "/data_persist/tpms/last",
    sensors = "/data_persist/tpms/sensors",
    brpsi = "/data_persist/tpms/br-offset-psi",
    radio = nil,
}
do
    local i = 1
    while arg and arg[i] do
        local a = arg[i]
        if a == "--dev" or a == "--out" or a == "--once" or a == "--map" or a == "--cfg"
            or a == "--last" or a == "--sensors" or a == "--brpsi" or a == "--radio" then
            opt[a:sub(3)] = arg[i + 1]
            i = i + 2
        else
            io.stderr:write("unknown option: " .. a .. "\n")
            os.exit(2)
        end
    end
    opt.dir = opt.out:match("^(.*)/[^/]*$") or "."
    opt.radio = opt.radio or (opt.dir .. "/radio-mode")
end

local LOG = opt.dir .. "/tpmsd.log"
local FRAMES = opt.dir .. "/frames.log"
local LOG_MAX, FRAMES_MAX = 64 * 1024, 256 * 1024

-- ------------------------------------------------------------------ state
local TYRES = { "fl", "fr", "rl", "rr" }         -- bytes 4..7
local ALARM_BIT = { fl = 0, fr = 1, rl = 2, rr = 3 }  -- bits of the status high nibble

local S = {
    tyres = {},
    limits = { low = nil, high = nil, temp = nil },
    bridge = "absent",   -- absent | scan | connect | up
    rssi = nil,
    age = nil,           -- seconds since the last notification, from the bridge
    have_frame = false,
    seq = 0,             -- data.json writes, so the HMI can spot a frozen file
}
for _, k in ipairs(TYRES) do
    S.tyres[k] = { p = nil, temp = nil, batt = nil, alarm = false }
end

-- ------------------------------------------------------------------ files
local function file_size(path)
    local f = io.open(path, "rb")
    if not f then return 0 end
    local n = f:seek("end")
    f:close()
    return n or 0
end

-- Append a line, keeping the file under max bytes (one old copy, *.1).
local function append(path, max, line)
    if file_size(path) > max then os.rename(path, path .. ".1") end
    local f = io.open(path, "a")
    if f then f:write(line, "\n"); f:close() end
end

local function uptime()
    local f = io.open("/proc/uptime", "r")
    if not f then return os.time() end
    local u = f:read("*n")
    f:close()
    return u or 0
end

local function log(msg)
    if opt.once then return end
    append(LOG, LOG_MAX, string.format("%.1f %s", uptime(), msg))
end

-- ------------------------------------------------------------------ decode
local function bit(n, i) return math.floor(n / 2 ^ i) % 2 == 1 end

-- One 8-byte frame (bytes b[1..8]). Returns what it was, or nil.
local function decode(b)
    local t2, t3 = b[3], b[4]
    local kind = nil
    if (t3 == 0x11 or t3 == 0x00) and (t2 == 0x00 or t2 % 16 == 4) then
        local hi = math.floor(t2 / 16)
        for _, k in ipairs(TYRES) do S.tyres[k].alarm = bit(hi, ALARM_BIT[k]) end
        if t3 == 0x11 then   -- the app only stores pressures then
            for i, k in ipairs(TYRES) do
                -- 0xFF: no reading for that tyre (25.5 bar is not a tyre)
                if b[4 + i] == 0xFF then S.tyres[k].p = nil else S.tyres[k].p = b[4 + i] / 10 end
            end
            kind = "pressure"
        else
            kind = "status"  -- alarms only, no reading
        end
    elseif t2 == 0x77 and t3 == 0x88 then
        -- trip 14b: a box that has heard no sensor sends 00 00 FF FF FF FF and
        -- 77 88 00 00 00 00. All four 0 is that frame, not four tyres at 0
        -- degC; a 0 for a tyre with no pressure is no reading either.
        if b[5] + b[6] + b[7] + b[8] == 0 then
            kind = "status"
        else
            for i, k in ipairs(TYRES) do
                local t = b[4 + i]
                if t == 0 and S.tyres[k].p == nil then S.tyres[k].temp = nil else S.tyres[k].temp = t end
            end
            kind = "temperature"
        end
    elseif t2 == 0xF9 and t3 == 0xAC then
        for i, k in ipairs(TYRES) do S.tyres[k].batt = b[4 + i] end
        kind = "battery"
    elseif t2 == 0x97 and t3 == 0x23 then
        S.limits = { low = b[5] / 10, high = b[6] / 10, temp = b[7] }
        kind = "limits"
    end
    if kind then S.have_frame = true end
    return kind
end

local function hex_bytes(hex)
    local b = {}
    for h in hex:gmatch("%x%x") do b[#b + 1] = tonumber(h, 16) end
    return b
end

-- The box's ninth byte (../PROTOCOL.md, "Checksum"): bytes 2..7 + 0xEA,
-- modulo 255, inverted. Every frame of the 5 Oct capture checks out.
local function checksum(f)
    local s = 234
    for j = 3, 8 do s = s + f[j] end
    while s > 255 do s = s - 255 end
    return 255 - s
end

-- A notification can carry more than one frame, or a frame with trailing
-- bytes. Take every frame that starts with 55 AA. A frame of the box is
-- nine bytes and its checksum must hold. Eight bytes with nothing after
-- them, or followed by the next 55 AA, are the old fixtures' frames
-- without a checksum: still taken, as before.
local function feed(bytes)
    local n, i, kinds = #bytes, 1, {}
    while i + 7 <= n do
        if bytes[i] == 0x55 and bytes[i + 1] == 0xAA then
            local f = {}
            for j = 0, 7 do f[j + 1] = bytes[i + j] end
            local c = bytes[i + 8]
            if c == nil or (c == 0x55 and bytes[i + 9] == 0xAA) then
                local k = decode(f)
                if k then kinds[#kinds + 1] = k end
                i = i + 8
            elseif c == checksum(f) then
                local k = decode(f)
                if k then kinds[#kinds + 1] = k end
                i = i + 9
            else
                i = i + 1 -- a bad checksum: look for the next 55 AA
            end
        else
            i = i + 1
        end
    end
    return kinds
end

-- ------------------------------------------------------------------ rotation
-- position -> receiver slot. Read again every few seconds, so a swap on the
-- screen shows up without restarting the daemon.
local MAP = { fl = "fl", fr = "fr", rl = "rl", rr = "rr" }
local map_read_at = nil

local function read_map()
    local m = { fl = "fl", fr = "fr", rl = "rl", rr = "rr" }
    local f = opt.map and io.open(opt.map, "r")
    if f then
        local line = f:read("*l") or ""
        f:close()
        local got, seen, n = {}, {}, 0
        for w in line:gmatch("%a+") do
            n = n + 1
            got[n] = w
        end
        local ok = n == 4
        for i = 1, 4 do
            local w = got[i]
            if not (w and ALARM_BIT[w] and not seen[w]) then ok = false; break end
            seen[w] = true
        end
        if ok then   -- a damaged file means "not rotated", never a half map
            for i, k in ipairs(TYRES) do m[k] = got[i] end
        end
    end
    return m
end

local function refresh_map()
    local now = os.time()
    if map_read_at == nil or now - map_read_at >= 3 then
        MAP = read_map()
        map_read_at = now
    end
end

-- ------------------------------------------------------------------ alerts
-- The values the HMI warns at (written by tpms-cmd.lua). Ranges match its
-- checks; a damaged file means "use the receiver's limits", never a half
-- setting. nil low/high/temp = not set.
local CFG_LIMITS = { low = { 1.0, 4.0 }, high = { 1.0, 4.0 }, temp = { 40, 120 } }
local CFG = { low = nil, high = nil, temp = nil, home = nil, notify = nil }
local CFG_CHOICES = {
    lang = { en = true, vi = true }, unit = { bar = true, psi = true, kPa = true },
    tunit = { C = true, F = true }, skin = { simple = true, xray = true },
    view = { top = true, front = true }, cp = { off = true, warn = true, on = true },
}
-- where the CarPlay box sits (screen px, tpms-cmd.lua checks the same)
local CFG_SPOTS = { cpx = 800, cpy = 480 }
local cfg_read_at = nil
local cfgjs_said = nil   -- what cfg.js holds (nil: not written by this start)

local function read_cfg()
    local c = { low = nil, high = nil, temp = nil, home = nil, notify = nil }
    local f = opt.cfg and io.open(opt.cfg, "r")
    if f then
        local line = f:read("*l") or ""
        f:close()
        local got = {}
        for k, v in line:gmatch("(%a+) (%S+)") do got[k] = v end
        for k, lim in pairs(CFG_LIMITS) do
            local x = tonumber(got[k])
            if x and x >= lim[1] and x <= lim[2] and (k ~= "temp" or x % 1 == 0) then
                c[k] = x
            end
        end
        for _, k in ipairs({ "home", "notify" }) do
            if got[k] == "on" then c[k] = true elseif got[k] == "off" then c[k] = false end
        end
        -- the screen's own preferences (the car's browser storage forgets them)
        for k, set in pairs(CFG_CHOICES) do
            if got[k] and set[got[k]] then c[k] = got[k] end
        end
        for k, max in pairs(CFG_SPOTS) do
            local x = got[k] and got[k]:match("^%d+$") and tonumber(got[k])
            if x and x <= max then c[k] = x end
        end
    end
    return c
end

-- The last values the screen saw, and when (wall clock, from the screen):
-- written by tpms-cmd.lua, shown while the receiver is not there yet.
local LAST = nil
local function read_last()
    local f = opt.last and io.open(opt.last, "r")
    if not f then return nil end
    local line = f:read("*l") or ""
    f:close()
    local t = tonumber(line:match("^t (%d+)"))
    if not t then return nil end
    local l = { t = t }
    for _, k in ipairs(TYRES) do
        local p, c = line:match(" " .. k .. " (%S+) (%S+)")
        if not p then return nil end
        l[k] = { tonumber(p), tonumber(c) }
    end
    return l
end

-- the learned sensors are read with the cfg (see "sensors" below)
local LEARN, read_sensors = nil, nil

-- Only the software wrapper writes ble-boot. The immutable boot target
-- and the desired selection can differ even if both radio modes are "all".
local function first(path)
    local f = io.open(path, "r")
    if not f then return nil end
    local line = f:read("*l")
    f:close()
    return line or ""
end
local run = opt.radio:match("^(.*)/") or "."
local persist = opt.sensors:match("^(.*)/") or "."
local function as_pin(s)
    local typ, addr, profile = (s or ""):match("^gatt (%a+) (%x+) (%w+)$")
    if addr and #addr == 12 and (typ == "public" or (typ == "static" and addr:match("^[c-f]")))
        and (profile == "auto" or profile == "icar" or profile == "thaco" or profile == "tw50") then
        return { suffix = addr:sub(-4), profile = profile }
    end
end
local boot = first(run .. "/ble-boot")
local pin = as_pin(boot)
local discovery = boot == "discovery"
local ble = { epoch = -1, phase = "waiting", rows = {}, serial = 0, rounds = 0,
              accepted = 0, rejected = 0 }
-- Count complete measurement records in this generation. Keep only totals,
-- never names, addresses, partial fragments or payloads in diagnostics.
local function measured(ok)
    if not pin then return end
    if ok then ble.accepted=ble.accepted+1 else ble.rejected=ble.rejected+1 end
end
local function ble_refresh()
    if not boot then
        boot=first(run.."/ble-boot")
        if not boot then return end
        pin,discovery=as_pin(boot),boot=="discovery"
    end
    local sel = first(opt.sensors) or ""
    ble.saved = as_pin(sel)
    local schedule=first(persist .. "/scan-next")
    ble.next = schedule=="1"
    ble.bad = first(run .. "/ble-error") ~= nil or (schedule~=nil and not ble.next)
    ble.desired = ble.saved and "gatt" or sel:match("^%s*gatt") and "invalid" or
                  LEARN and (LEARN.receiver and "70mai" or "sensors") or "auto"
    ble.pending = ble.next or discovery or ble.desired=="invalid" or (pin and boot ~= sel) or
                  (not pin and ble.saved ~= nil) or boot == "invalid"
    -- Keep the live source distinct from any pending selection. Do not
    -- publish old wheels under a newly saved address.
    ble.hold = discovery or boot == "invalid" or ble.desired == "invalid" or
               (pin and boot ~= sel) or (not pin and ble.saved ~= nil)
    if ble.runtime then
        ble.pending = ble.next or boot=="invalid" or ble.desired=="invalid"
        ble.hold = ble.hold or ble.switching or (not pin and boot~=ble.desired)
    elseif ble.off then
        ble.hold=true
    end
    -- Keep saved wheel assignments available for editing during discovery,
    -- even though no values from those wheels are presented as live.
    if pin or ble.hold then LAST = nil end
end
local function refresh_cfg()
    local now = os.time()
    if cfg_read_at == nil or now - cfg_read_at >= 3 then
        CFG = read_cfg()
        LAST = read_last()
        LEARN = read_sensors()
        ble_refresh()
        -- Display correction only; never a write to a sensor. Invalid config
        -- falls back to the documented sea-level approximation.
        CFG.brpsi = 14.5
        local f = opt.brpsi and io.open(opt.brpsi, "r")
        if f then
            local x = tonumber(f:read("*l")); f:close()
            if x and x >= 8 and x <= 17 then CFG.brpsi = x end
        end
        cfg_read_at = now
    end
end

-- ------------------------------------------------------------------ JSON
local function num(v)
    if v == nil then return "null" end
    if v == math.floor(v) then return string.format("%d", v) end
    return (string.format("%.2f", v):gsub("0+$", ""))
end

local function bool(v)
    if v == nil then return "null" end
    return v and "true" or "false"
end

-- the screen's preferences, only those that are set (values are from a
-- fixed set of plain words, so no escaping is needed)
local function choices_json()
    local out = {}
    for _, k in ipairs({ "lang", "unit", "tunit", "skin", "view", "cp" }) do
        if CFG[k] then out[#out + 1] = string.format(',"%s":"%s"', k, CFG[k]) end
    end
    for _, k in ipairs({ "cpx", "cpy" }) do
        if CFG[k] then out[#out + 1] = string.format(',"%s":%d', k, CFG[k]) end
    end
    return table.concat(out)
end

local function cfg_json()
    return string.format('{"low":%s,"high":%s,"temp":%s,"home":%s,"notify":%s%s}',
        num(CFG.low), num(CFG.high), num(CFG.temp), bool(CFG.home), bool(CFG.notify), choices_json())
end

-- cfg.js for tpms.js's start (see the top). On flash, so only on a change.
local function write_cfgjs()
    local j = cfg_json()
    if j == cfgjs_said or not opt.cfg then return end
    local js = opt.cfg .. ".js"
    local g = io.open(js .. ".tmp", "w")
    if not g then return end
    g:write("TPMS_SAVED(", j, ");\n")
    g:close()
    if not os.rename(js .. ".tmp", js) then
        os.remove(js)   -- Windows (tests) won't rename over a file; Linux does
        if not os.rename(js .. ".tmp", js) then return end
    end
    cfgjs_said = j
end

-- ,"last":{"t":1791812659,"fl":[2.4,30],...} or nothing
local function last_json()
    if not LAST then return "" end
    local out = {}
    for _, k in ipairs(TYRES) do
        out[#out + 1] = string.format('"%s":[%s,%s]', k, num(LAST[k][1]), num(LAST[k][2]))
    end
    return string.format(',"last":{"t":%d,%s}', LAST.t, table.concat(out, ","))
end

-- ------------------------------------------------------------------ sensors
-- TPMS sensors that broadcast their own readings, as A lines from the
-- library. NEAR = what was heard lately, by id (the sensor's address).
local SENSOR_LIVE = 600     -- s: a learned sensor heard this recently is "there"
local NEAR_SHOW = 600       -- s: how long a sensor stays on the Learn list
local NEAR_MAX = 16
local NEAR = {}
local RECEIVERS = {}
local UNKNOWN = opt.dir .. "/unknown-tpms.log"
-- the THACO box's factory limits: what "Default" means with no box
local SENSOR_LIMITS = { low = 1.8, high = 3.2, temp = 75 }

-- ICAR BT TPMS 4.04.01 APK: FC N ... XOR, total N+2 bytes. Keep the
-- notification stream separate from THACO. Unknown status bytes are NOT
-- interpreted as battery/alarm. No pairing or configuration commands.
local ICAR = { buf = {}, seen = {}, last = nil, active = false }
-- VIETMAP TW50, from the VIETMAP Live app (../TW50.md): one message per
-- notification, no checksum. Same per-wheel freshness as ICAR.
local TW50 = { seen = {}, last = nil, active = false }
-- name: "thaco", "icar" or "tw50" (the library's "I profile" line)
local function box_profile(name)
    ICAR.buf, ICAR.seen, ICAR.last, ICAR.active = {}, {}, nil, name == "icar"
    TW50.seen, TW50.last, TW50.active = {}, nil, name == "tw50"
    S.have_frame, S.age, S.valid_at = false, nil, nil
    S.limits = { low = nil, high = nil, temp = nil }
    for _, k in ipairs(TYRES) do S.tyres[k] = { alarm = false } end
end

local function xor8(a, b)
    local v, p = 0, 1
    for _ = 1, 8 do
        if a % 2 ~= b % 2 then v = v + p end
        a, b, p = math.floor(a / 2), math.floor(b / 2), p * 2
    end
    return v
end

local function icar_feed(bytes)
    if not ICAR.active then box_profile("icar") end
    local b, valid, changed = ICAR.buf, false, false
    for _, v in ipairs(bytes) do b[#b + 1] = v end
    while #b >= 2 do
        local n = b[2]
        if b[1] ~= 0xFC or not (n == 2 or n == 4 or n == 7 or n == 8 or n == 9) then
            table.remove(b, 1)
        elseif #b < n + 2 then
            break
        else
            local sum = 0
            for i = 1, n + 1 do sum = xor8(sum, b[i]) end
            if sum ~= b[n + 2] then
                if n==8 or n==9 then measured(false) end
                table.remove(b, 1) -- resynchronise after noise/corruption
            else
                if (n == 8 or n == 9) and b[4] >= 1 and b[4] <= 4 then
                    local k = TYRES[b[4]]
                    local p, t = b[6] / 10, b[7] ~= 0 and b[7] or b[8]
                    -- vn.icar.tpms 1.01.14 and 1.03.x: FC09 uses BE16/145 bar.
                    if n == 9 then p, t = (b[6] * 256 + b[7]) / 145, b[8] end
                    local fault = n == 8 and b[5] == 3 -- FC08 only, 1.03.x
                    -- Passenger-car display guard, not a protocol sentinel.
                    -- APK's zero-temperature fallback is retained explicitly.
                    local usable = not fault and p <= 6.5 and t <= 125
                    measured(usable)
                    if usable then
                        S.tyres[k] = { p = p, temp = t, alarm = false, low_batt = b[5] == 4 }
                        ICAR.seen[k], ICAR.last = uptime(), uptime()
                        S.have_frame, S.age, valid = true, 0, true
                    else
                        S.tyres[k] = { alarm = false, invalid = true, fault = fault or nil }
                        ICAR.seen[k], ICAR.last = nil, nil
                        for _, at in pairs(ICAR.seen) do ICAR.last = math.max(ICAR.last or at, at) end
                        changed = true -- publish invalidation without refreshing last-valid time
                    end
                end
                if (n==8 or n==9) and (b[4]<1 or b[4]>4) then measured(false) end
                for _ = 1, n + 2 do table.remove(b, 1) end
            end
        end
    end
    return valid or changed
end

-- 80 81..84 = a wheel's event (FL FR RL RR): kPa as LE16 at 2-3, signed
-- C at 4, battery at 5 (the app: low under 10), 6-9 unknown, 10 a warning
-- code the app decodes and then drops. The app drops an event whose battery
-- is 0, and logs read replies (60 30..33) without showing them: so does this.
local function tw50_feed(b)
    if not TW50.active then box_profile("tw50") end
    if #b < 11 or b[1] ~= 0x80 or b[2] < 0x81 or b[2] > 0x84 or b[6] == 0 then
        if b[1]==0x80 then measured(false) end
        return false
    end
    local k = TYRES[b[2] - 0x80]
    local p, t = (b[3] + b[4] * 256) / 100, b[5] >= 128 and b[5] - 256 or b[5]
    -- display guard, as TP630's: the byte is signed, so -128 is possible
    measured(p <= 6.5 and t >= -40 and t <= 125)
    if p > 6.5 or t < -40 or t > 125 then
        S.tyres[k] = { alarm = false, invalid = true }
        return true
    end
    -- the warning code is kept raw (airLeak 0x10, noSignal 0x20 in the app)
    -- and judged by nothing until a capture shows what the receiver sends
    S.tyres[k] = { p = p, temp = t, alarm = false, low_batt = b[6] < 10,
                   warn = b[11] ~= 0 and b[11] or nil }
    TW50.seen[k], TW50.last = uptime(), uptime()
    S.have_frame, S.age = true, 0
    return true
end

local function u32le(b, i) return b[i] + b[i + 1] * 256 + b[i + 2] * 65536 + b[i + 3] * 16777216 end
local function s32le(b, i)
    local v = u32le(b, i)
    if v >= 2147483648 then v = v - 4294967296 end
    return v
end
local function round2(x) return math.floor(x * 100 + 0.5) / 100 end

-- AD structures -> { name, uuid = {[0x27A5] = true}, mfr = {bytes} }
local function ad_parse(b)
    local ad, i = { uuid = {} }, 1
    while i <= #b do
        local len = b[i]
        if len == 0 or i + len > #b then break end
        local t = b[i + 1]
        if t == 0x08 or t == 0x09 then
            local c = {}
            for j = i + 2, i + len do c[#c + 1] = string.char(b[j]) end
            ad.name = table.concat(c)
        elseif t == 0x02 or t == 0x03 then
            for j = i + 2, i + len - 1, 2 do ad.uuid[b[j] + b[j + 1] * 256] = true end
        elseif t == 0x06 or t == 0x07 then
            local base = { 0xFB,0x34,0x9B,0x5F,0x80,0,0,0x80,0,0x10,0,0 }
            for j = i + 2, i + len - 15, 16 do
                local same = b[j + 14] == 0 and b[j + 15] == 0
                for k = 1, 12 do if b[j + k - 1] ~= base[k] then same = false end end
                if same then ad.uuid[b[j + 12] + b[j + 13] * 256] = true end
            end
        elseif t == 0xFF then
            local m = {}
            for j = i + 2, i + len do m[#m + 1] = b[j] end
            ad.mfr = m
        end
        i = i + len + 1
    end
    return ad
end

-- One entry per brand: match the advertising data, decode it. Only formats
-- that are published with a real capture; ../decoder.py has the same.
local BRANDS = {
    -- ZEEPIN / TP630 and the many sensors sold as "BLE TPMS": manufacturer
    -- data 00 01, sensor number 80..83, an id, pressure in Pa (u32 LE),
    -- temperature in 0.01 C (s32 LE), battery %, alarm (00 = ok).
    -- github.com/ra6070/BLE-TPMS; Theengs decoder "TPMS".
    { name = "TP630",
      match = function(ad) local m = ad.mfr; return m and #m == 18 and m[1] == 0x00 and m[2] == 0x01 end,
      decode = function(ad)
          local m = ad.mfr
          local p, t = round2(u32le(m, 9) / 100000), round2(s32le(m, 13) / 100)
          local slot = (m[3] >= 0x80 and m[3] <= 0x83) and (m[3] - 0x7F) or nil
          -- a display guard, not a protocol rule: no tyre is over 6.5 bar or
          -- outside -40..125 C. Such a reading is shown as invalid and does
          -- not count as heard. A battery over 100 % is not shown.
          if p > 6.5 or t < -40 or t > 125 then
              return { alarm = false, invalid = true, slot = slot }
          end
          return { p = p, temp = t, batt = m[17] <= 100 and m[17] or nil, alarm = m[18] ~= 0,
                   slot = slot }
      end },
    -- "BR", service 0x27A5: status (bit 7 = no pressure), battery in 0.1 V,
    -- temperature C, absolute pressure in 0.1 psi (big endian), trailing
    -- check bytes not validated. Gauge pressure is marked estimated; see
    -- BR.md for atmospheric correction/invalid values. github.com/andi38/TPMS
    -- (its example: 26.1 psi absolute
    -- is 11.6 psi on the gauge, so 14.5 is taken off); upiir/arduino_tpms_
    -- tire_pressure's capture of a sensor open to the air reads 14.6 with the
    -- no-pressure bit set. The name may only be in the scan response, which a
    -- passive scan never asks for: the service is enough.
    { name = "BR",
      match = function(ad) local m = ad.mfr; return m and #m == 7 and (ad.name == "BR" or ad.uuid[0x27A5]) end,
      decode = function(ad)
          local m = ad.mfr
          local psi = (m[4] * 256 + m[5]) / 10 - (CFG.brpsi or 14.5)
          local t = m[3]
          if t >= 128 then t = t - 256 end
          return { p = psi >= 0 and round2(psi * 0.0689476) or nil, temp = t, volt = m[2] / 10,
                   alarm = bit(m[1], 7), estimated = true, invalid = psi < 0 }
      end },
    -- VIETMAP BT10 (Malide TPMS SDK inside the VIETMAP Live app; APK-derived,
    -- no capture yet, see VIETMAP.md): an iBeacon, 02 15, proximity UUID
    -- 858c8986-eb10-41b2-b39e-81bf7734b6eb, any company number. Minor byte 1 =
    -- pressure in 2.5 kPa; minor byte 2 = bit 7 part of the sensor's id, bits
    -- 6..0 temperature + 40 C, 7F = no temperature. Major = the rest of the id.
    { name = "VIETMAP",
      match = function(ad)
          local m = ad.mfr
          if not (m and #m == 25 and m[3] == 0x02 and m[4] == 0x15) then return false end
          local uuid = { 0x85,0x8c,0x89,0x86,0xeb,0x10,0x41,0xb2,0xb3,0x9e,0x81,0xbf,0x77,0x34,0xb6,0xeb }
          for k = 1, 16 do if m[4 + k] ~= uuid[k] then return false end end
          return true
      end,
      decode = function(ad)
          local m = ad.mfr
          local t = m[24] % 128
          return { p = round2(m[23] * 2.5 / 100), temp = t ~= 0x7F and t - 40 or nil, alarm = false }
      end },
}

local function near_put(id, e, cache)
    cache = cache or NEAR
    cache[id] = e
    local n, oldest, oid = 0, nil, nil
    for k, v in pairs(cache) do
        n = n + 1
        -- Nearby devices must not evict a sleeping receiver/sensor that the
        -- owner selected. The rest of the cache remains bounded.
        local pinned = LEARN and (LEARN.receiver == k)
        if LEARN and not LEARN.receiver then
            for _, tyre in ipairs(TYRES) do if LEARN[tyre] == k then pinned = true end end
        end
        if not pinned and (not oldest or v.at < oldest) then oldest, oid = v.at, k end
    end
    if n > NEAR_MAX and oid then cache[oid] = nil end
end

-- 70mai T01/T02 receiver format, from the APK; one T01 was captured on a
-- PC (../fixtures/70mai-t01-real-2026-10-27.json), not yet on the car or
-- against the official app. B lines are separate from A-line sensors.
local function receiver_line(rest)
    local id, rssi, hex = rest:match("^(%x+) (%-?%d+) (%x*)$")
    if not id or #id ~= 12 or #hex % 2 ~= 0 then return false end
    id = id:lower()
    local m = ad_parse(hex_bytes(hex)).mfr
    if not m or #m < 24 or #m > 27 then return false end
    local embedded = {}
    for i = 8, 3, -1 do embedded[#embedded + 1] = string.format("%02x", m[i]) end
    if table.concat(embedded) ~= id then return false end
    local e = { tyres = {}, at = uptime(), rssi = tonumber(rssi), company_id = m[1] + m[2] * 256 }
    -- Wire order is FL, FR, RR, RL.
    for i, k in ipairs({ "fl", "fr", "rr", "rl" }) do
        local o = 9 + (i - 1) * 4
        local flags, alarms = m[o + 2], m[o + 3]
        local invalid = bit(flags, 3)
        local t = m[o + 1]
        if t >= 128 then t = t - 256 end
        -- alarm = any of the receiver's flags. leak (byte 3 bit 7) and fault
        -- (byte 2 bit 1) stand apart: the HMI warns of them whatever its own
        -- pressure limits say (the APK's setLeak / setFault).
        e.tyres[k] = { p = not invalid and m[o] / 10 or nil,
            temp = not invalid and t or nil, batt = nil,
            alarm = not invalid and (bit(flags, 1) or bit(alarms, 3) or bit(alarms, 4)
                or bit(alarms, 5) or bit(alarms, 6) or bit(alarms, 7)) or false,
            leak = not invalid and bit(alarms, 7) or false,
            fault = not invalid and bit(flags, 1) or false,
            low_batt = not invalid and bit(flags, 2) or false }
    end
    near_put(id, e, RECEIVERS)
    return true
end

local function sensor_line(rest)
    local id, rssi, hex = rest:match("^(%x+) (%-?%d+) (%x*)$")
    if not id or #id ~= 12 or #hex % 2 ~= 0 then return false end
    id = id:lower()
    local ad, e = ad_parse(hex_bytes(hex)), nil
    for _, b in ipairs(BRANDS) do
        if b.match(ad) then e = b.decode(ad); e.brand = b.name; break end
    end
    if not e then
        -- the library thought it a sensor, no decoder knows it: keep it
        if discovery or pin then return false end
        if not opt.once then append(UNKNOWN, 64 * 1024, string.format("%.1f %s %s %s", uptime(), id, rssi, hex)) end
        e = { brand = "?" }
    end
    e.rssi = tonumber(rssi)
    e.at = uptime()
    near_put(id, e)
    return true
end

-- wheel -> sensor id, or nil when nothing is learned. A damaged file means
-- "nothing learned", never half a set.
read_sensors = function()
    local f = opt.sensors and io.open(opt.sensors, "r")
    if not f then return nil end
    local line = f:read("*l") or ""
    f:close()
    local receiver = line:match("^70mai (%x+)$")
    if receiver and #receiver == 12 then return { receiver = receiver:lower() } end
    local w, l, seen, any, n = {}, {}, {}, false, 0
    for t in line:gmatch("%S+") do w[#w + 1] = t end
    if #w ~= 8 then return nil end
    for i = 1, 8, 2 do
        local k, v = w[i], w[i + 1]
        if not ALARM_BIT[k] or l[k] ~= nil then return nil end
        if v == "-" then
            l[k] = false
        elseif #v == 12 and v:match("^%x+$") and not seen[v:lower()] then
            v = v:lower()
            l[k], seen[v], any = v, true, true
        else
            return nil
        end
        n = n + 1
    end
    if n ~= 4 or not any then return nil end
    return l
end

-- ,"near":[...] newest-heard sensors first, or nothing
local function near_json(now)
    local list = {}
    for id, e in pairs(NEAR) do
        if now - e.at <= NEAR_SHOW then list[#list + 1] = { id = id, e = e } end
    end
    if #list == 0 then return "" end
    table.sort(list, function(a, b) return (a.e.rssi or -999) > (b.e.rssi or -999) end)
    local wheel = {}
    if LEARN and not LEARN.receiver then
        for _, k in ipairs(TYRES) do
            local id = LEARN[MAP[k]]
            if id then wheel[id] = k end
        end
    end
    local out = {}
    for _, x in ipairs(list) do
        local e = x.e
        out[#out + 1] = string.format(
            '{"id":"%s","brand":"%s","p":%s,"temp":%s,"batt":%s,"volt":%s,"alarm":%s,"rssi":%s,"age":%s,"slot":%s,"wheel":%s%s}',
            x.id, e.brand, num(e.p), num(e.temp), num(e.batt), num(e.volt), bool(e.alarm), num(e.rssi),
            num(math.floor((now - e.at) + 0.5)), num(e.slot), wheel[x.id] and ('"' .. wheel[x.id] .. '"') or "null",
            e.estimated and (',"estimated":true,"invalid":' .. bool(e.invalid)) or "")
    end
    return ',"near":[' .. table.concat(out, ",") .. "]"
end

local function receivers_json(now)
    local out, ids = {}, {}
    for id, e in pairs(RECEIVERS) do
        if now - e.at <= NEAR_SHOW then ids[#ids + 1] = id end
    end
    table.sort(ids)
    for _, id in ipairs(ids) do
        local e = RECEIVERS[id]
        out[#out + 1] = string.format('{"id":"%s","brand":"70mai","age":%s,"rssi":%s,"company_id":%s,"experimental":true}',
            id, num(math.floor(now - e.at)), num(e.rssi), num(e.company_id))
    end
    return ',"receivers":[' .. table.concat(out, ",") .. "]"
end

-- Discovery rows are private to the loopback handler. Never put the
-- advertiser list, full address or raw AD bytes into the regular feed.
local function scan_ad(rest)
    local round, typ, addr, event, rssi, hint, hex =
        rest:match("^(%d+) ([01]) (%x+) ([0-4]) (%-?%d+) ([ABT%-]) (%x*)$")
    if not round or #addr ~= 12 or #hex > 62 or #hex%2 ~= 0 then return end
    rssi = tonumber(rssi)
    if rssi < -127 or rssi > 127 then return end
    local now, key = uptime(), typ .. addr
    local ad = hex:gsub("..", function(v) return string.char(tonumber(v,16)) end)
    local i, name, full, services = 1, nil, false, {}
    while i <= #ad do
        local n, k = ad:byte(i,i+1)
        if n == 0 then break end
        if i+n > #ad then return end
        local v = ad:sub(i+2,i+n)
        if k == 9 or (k == 8 and not full) then
            -- Device names sometimes embed a full address (including separators).
            local clean = v:gsub("[^%w ._+%-]", ".")
            if clean:lower():gsub("[^%x]", ""):find(addr,1,true) then clean = "" end
            name, full = clean:sub(1,24), k == 9
        elseif k >= 2 and k <= 7 then
            local width = k < 4 and 2 or k < 6 and 4 or 16
            if #v%width ~= 0 then return end
            for j=1,#v,width do
                local uuid = v:sub(j,j+width-1):reverse():gsub(".",function(b) return string.format("%02X",b:byte()) end)
                services[uuid] = true
            end
        end
        i=i+n+1
    end
    local e = ble.rows[key]
    if not e or now-e.at > 90 then
        local count, oldest = 0, nil
        for k,x in pairs(ble.rows) do
            count=count+1
            if not oldest or x.at < ble.rows[oldest].at then oldest=k end
        end
        if not e and count >= 32 then
            if now-ble.rows[oldest].at <= 45 then return end
            ble.rows[oldest]=nil
        end
        ble.serial=ble.serial+1
        e={ id=ble.serial, addr=addr, typ=typ, hint="-" }
        ble.rows[key]=e
    end
    if e.round ~= round then
        e.round,e.uuids,e.full,e.name,e.conn = round,{},false,nil,nil
    end
    e.at,e.rssi=now,rssi
    if event=="0" or event=="1" then e.conn=now end
    if name and (full or not e.full) then e.name,e.full=name,full end
    if hint=="B" or (e.hint~="B" and hint~="-") then e.hint=hint end
    -- Bound even rotating lists from a single advertiser in the same round.
    local total = 0
    for _ in pairs(e.uuids) do total=total+1 end
    for uuid in pairs(services) do
        if total<28 and not e.uuids[uuid] then e.uuids[uuid],total=true,total+1 end
    end
end

local function scan_snapshot(now)
    if not discovery or ble.off or ble.switching or (ble.written and now-ble.written < 1) then return end
    ble.written=now
    if not ble.session then
        local uuid=first("/proc/sys/kernel/random/uuid")
        if not uuid then return end
        ble.session=uuid:gsub("-","")
    end
    local path=run.."/ble-list"
    local f=io.open(path..".tmp","w")
    if not f then return end
    f:write(ble.session,ble.temporary and (" "..ble.id) or "","\n")
    for k,e in pairs(ble.rows) do
        if now-e.at>90 then ble.rows[k]=nil
        else
            local ids={}
            for id in pairs(e.uuids) do ids[#ids+1]=id end
            table.sort(ids)
            local kind=e.hint
            if NEAR[e.addr] and NEAR[e.addr].brand~="?" then kind="S" end
            f:write(string.format("%d %s %s %.2f %.2f %d %s %s %s\n", e.id,e.typ,e.addr,e.at,
                e.conn or -1,e.rssi,kind,table.concat(ids,","),e.name or ""))
        end
    end
    if f:close() then os.rename(path..".tmp",path) end
end

local function ble_json(now, count, connected)
    if not boot then return "" end
    scan_snapshot(now)
    local active = pin and "gatt" or (not ble.runtime and boot=="auto" and LEARN and not LEARN.receiver and "sensors") or boot
    if active~="auto" and active~="discovery" and active~="gatt" and active~="sensors" and active~="70mai" then active="unknown" end
    local state = ble.bad and "error" or (boot=="invalid" or ble.desired=="invalid") and "invalid" or
        (ble.phase=="ambiguous" or ble.phase=="service" or ble.phase=="profile" or
         ble.phase=="descriptor" or ble.phase=="range" or ble.phase=="discovery" or ble.phase=="error") and ble.phase or
        S.bridge=="absent" and "offline" or discovery and "scanning" or
        connected and count>0 and "live" or ble.phase
    local saved = ble.saved and string.format('{"suffix":"%s","profile":"%s"}',ble.saved.suffix,ble.saved.profile) or "null"
    return string.format(',"ble":{"runtime":%s,"temporary":%s,"switching":%s,"generation":"%s","active":"%s","desired":"%s","scan_next":%s,"saved":%s,"state":"%s","valid_wheels":%d,"scan":"%s","rounds":%d,"hold":%s,"wait":%d,"accepted":%d,"rejected":%d}',
        bool(ble.runtime or false),bool(ble.temporary or false),bool(ble.switching or false),ble.id or "",
        active,ble.desired,bool(ble.next),saved,state,connected and count or 0,ble.scan or "unknown",ble.rounds,
        bool(ble.hold or false),ble.wait and math.floor(now-ble.wait) or 0,ble.accepted,ble.rejected)
end

local function to_json()
    refresh_map()
    refresh_cfg()
    write_cfgjs()
    local now = uptime()
    local tyres, limits, extra = S.tyres, S.limits, ""
    local connected = S.bridge == "up" and S.have_frame
    -- no age before a reading: status frames alone are not data
    local age = S.have_frame and S.valid_at and S.age or nil
    -- the heartbeat's age counts any notification; the data is only as new
    -- as the last frame that decoded
    if age and S.valid_at and now - S.valid_at > age then
        age = math.floor((now - S.valid_at) * 10 + 0.5) / 10
    end
    local box = ICAR.active and ICAR or (TW50.active and TW50)
    if box then
        tyres = {}
        for _, k in ipairs(TYRES) do
            local a = box.seen[k] and math.max(0, now - box.seen[k]) or nil
            tyres[k] = S.tyres[k].invalid and S.tyres[k]
                or (a and a <= SENSOR_LIVE and S.tyres[k] or { alarm = false, stale = a ~= nil, age = a })
        end
        age = box.last and math.max(0, now - box.last) or nil
        connected = S.bridge == "up" and age ~= nil and age <= SENSOR_LIVE
        limits = SENSOR_LIMITS
        extra = ',"src":"' .. (box == ICAR and "icar" or "tw50") .. '","experimental":true'
    end
    if LEARN and LEARN.receiver then
        local e = RECEIVERS[LEARN.receiver]
        tyres = {}
        for _, k in ipairs(TYRES) do
            tyres[k] = e and e.tyres[k] or { alarm = false }
        end
        age = e and math.floor((now - e.at) * 10 + 0.5) / 10 or nil
        connected = age ~= nil and age <= SENSOR_LIVE
        local usable = false
        for _, k in ipairs(TYRES) do if tyres[k].p ~= nil or tyres[k].temp ~= nil then usable = true end end
        connected = connected and usable
        limits = SENSOR_LIMITS
        extra = ',"src":"70mai","experimental":true,"receiver":"' .. LEARN.receiver .. '"'
    elseif LEARN then
        local newest = nil
        tyres = {}
        for _, k in ipairs(TYRES) do
            local e = LEARN[k] and NEAR[LEARN[k]]
            if e and e.brand ~= "?" then
                local a = math.max(0, now - e.at)
                tyres[k] = { p = e.p, temp = e.temp, batt = e.batt, volt = e.volt, alarm = e.alarm and true or false,
                    age = a, stale = a > SENSOR_LIVE, estimated = e.estimated, invalid = e.invalid }
                if not e.invalid and (not newest or e.at > newest) then newest = e.at end
            else
                tyres[k] = { p = nil, temp = nil, batt = nil, alarm = false }
            end
        end
        age = newest and math.floor((now - newest) * 10 + 0.5) / 10 or nil
        connected = age ~= nil and age <= SENSOR_LIVE
        if limits.low == nil and limits.high == nil and limits.temp == nil then limits = SENSOR_LIMITS end
        local lj = {}
        for _, k in ipairs(TYRES) do
            local id = LEARN[MAP[k]]
            lj[#lj + 1] = string.format('"%s":%s', k, id and ('"' .. id .. '"') or "null")
        end
        extra = ',"src":"sensors","learned":{' .. table.concat(lj, ",") .. "}"
    end
    if ble.hold then
        connected,age,tyres,limits=false,nil,{},SENSOR_LIMITS
        if LEARN then
            extra=extra:gsub(',"src":"%w+"',''):gsub(',"experimental":true','')
        else extra="" end
        for _,k in ipairs(TYRES) do tyres[k]={} end
    end
    local parts, count = {}, 0
    for _, k in ipairs(TYRES) do
        local t = tyres[MAP[k]]
        if t.p ~= nil and not t.invalid and not t.stale then count=count+1 end
        local meta = ""
        for _, name in ipairs({ "estimated", "invalid", "stale", "leak", "fault" }) do
            if t[name] ~= nil then meta = meta .. ',"' .. name .. '":' .. bool(t[name]) end
        end
        if t.age ~= nil then meta = meta .. ',"age":' .. num(t.age) end
        if t.volt ~= nil then meta = meta .. ',"volt":' .. num(t.volt) end
        if t.warn ~= nil then meta = meta .. ',"warn":' .. num(t.warn) end
        parts[#parts + 1] = string.format('"%s":{"p":%s,"temp":%s,"batt":%s,"alarm":%s%s}',
            k, num(t.p), num(t.temp), num(t.batt), t.alarm and "true" or "false",
            (t.low_batt ~= nil and (',"low_batt":' .. bool(t.low_batt)) or "") .. meta)
    end
    local rf = opt.radio and io.open(opt.radio, "r")
    local radio = rf and rf:read("*l") or "unknown"
    if rf then rf:close() end
    if radio ~= "scan" and radio ~= "all" then radio = "unknown" end
    if ble.runtime then radio=(discovery or boot=="sensors" or boot=="70mai") and "scan" or "all" end
    local desired = LEARN and (LEARN.receiver or boot=="sensors") and "scan" or "all"
    local pending = ble.pending or (radio ~= "unknown" and radio ~= desired)
    if ble.runtime then pending=ble.pending end
    if pin and (not age or count==0 or (not box and age>30)) then connected=false end
    extra=extra..ble_json(now,count,connected)
    extra = extra .. ',"radio_mode":"' .. radio .. '","pending_restart":' .. bool(pending)
    return string.format(
        '{"connected":%s,"age":%s,"tyres":{%s},"limits":{"low":%s,"high":%s,"temp":%s},"cfg":%s,"bridge":"%s","rssi":%s,"map":"%s %s %s %s","seq":%d%s%s%s%s}',
        connected and "true" or "false", num(age), table.concat(parts, ","),
        num(limits.low), num(limits.high), num(limits.temp),
        cfg_json(),
        S.bridge, num(S.rssi),
        MAP.fl, MAP.fr, MAP.rl, MAP.rr, S.seq, last_json(), extra, near_json(now), receivers_json(now))
end

-- Write via a temp file and rename, so the HMI never reads half a file.
local function write_json()
    local tmp = opt.out .. ".tmp"
    local f = io.open(tmp, "w")
    if not f then return false end
    S.seq = (S.seq + 1) % 1000000000
    local j = to_json()
    f:write(j)
    f:close()
    local ok = os.rename(tmp, opt.out)
    -- The same data as a script, data.js beside data.json: the car's Opera
    -- would not hand data.json to tpms.js over file:// (12 Oct 2026), and a
    -- <script> it loads from anywhere. tpms.js tries both.
    local js = opt.out:gsub("%.json$", "") .. ".js"
    local g = io.open(js .. ".tmp", "w")
    if g then
        g:write("TPMS_FEED(", j, ");\n")
        g:close()
        os.rename(js .. ".tmp", js)
    end
    return ok
end

-- ------------------------------------------------------------------ lines
local protocol={F="thaco", C="icar", V="tw50"}
-- The radio is the authority on which source is actually running. Each
-- message is tagged too, so a lost ACK cannot mix two generations.
local function radio_ack(rest)
    local id,phase=rest:match("^(%x+) (%a+)$")
    local initial=first(run.."/ble-boot")
    if not initial or not id or #id~=16 or
       (phase~="live" and phase~="back" and phase~="off") then return false end
    local req=first(run.."/ble-control") or "0000000000000000 init"
    local want,mode=req:match("^(%x+) (%w+)$")
    local pending=(id~=want and phase~="off")
    local changed=id~=ble.id or phase~=ble.ack or pending~=ble.switching
    if changed then
        ble.id,ble.ack,ble.switching=id,phase,pending
        ble.off=phase=="off"
        ble.runtime=not ble.off
        ble.temporary=false
        if not pending and not ble.off then
            if mode:sub(1,1)=="d" then
                ble.temporary=phase=="live"
                mode=mode:sub(2)
            end
            local typ,p,addr=mode:match("^([01])([aitv])(%x+)$")
            local profiles={a="auto",i="icar",t="thaco",v="tw50"}
            boot=ble.temporary and "discovery" or
                ({init=initial,a="auto",s="sensors",m="70mai"})[mode] or
                (addr and #addr==12 and ("gatt "..(typ=="0" and "public " or "static ")..addr.." "..profiles[p])) or "invalid"
            pin,discovery=as_pin(boot),boot=="discovery"
        end
        box_profile("thaco")
        S.bridge,S.rssi=ble.off and "absent" or "scan",nil
        ble.epoch,ble.phase,ble.wait,ble.protocol=-1,"waiting",nil,nil
        ble.accepted,ble.rejected=0,0
        ble.rows,ble.serial,ble.session,ble.written,ble.scan,ble.rounds={},0,nil,nil,nil,0
        os.remove(run.."/ble-list")
        if not pending and boot~="sensors" and boot~="70mai" then NEAR,RECEIVERS={},{} end
        cfg_read_at=nil
        refresh_cfg()
    end
    local path=run.."/ble-live"
    local f=io.open(path..".tmp","w")
    if f then
        local ok=f:write(id," ",phase," ",tostring(uptime()),"\n")
        if f:close() and ok then os.rename(path..".tmp",path) end
    end
    return changed or pending or ble.off
end

local function process_line(line)
    refresh_cfg() -- selection must be known before inserting/evicting a device
    line = line:gsub("[\r\n]+$", "")
    local tag, rest = line:match("^(%u) (.*)$")
    if tag=="R" then return radio_ack(rest) end
    if tag=="X" then
        local id,phase,kind,payload=rest:match("^(%x+) (%a+) (%u) (.*)$")
        if not id or id~=ble.id or phase~=ble.ack or ble.switching or ble.off then return false end
        tag,rest=kind,payload
    elseif ble.id then return false end
    if not boot and (tag=="D" or tag=="J" or tag=="K") then ble_refresh() end
    if tag=="D" and discovery then scan_ad(rest); return false end
    if tag=="J" and discovery then
        local mode,rounds=rest:match("^(%a+) (%d+)$")
        if mode=="active" or mode=="passive" then ble.scan,ble.rounds=mode,tonumber(rounds) end
        return false
    end
    if tag=="K" and pin then
        local epoch,payload=rest:match("^(%d+) (.+)$")
        epoch=tonumber(epoch)
        if not epoch or epoch<ble.epoch then return false end
        local phase,hb=payload:match("^(%w+) H (%a+ %-?%d+ %-?%d+)$")
        local kind,hex=payload:match("^([FCV]) (%x+)$")
        if not phase and (not kind or #hex%2~=0 or (kind=="F" and #hex~=18)) then return false end
        local profile=protocol[kind]
        if phase=="icar" or phase=="thaco" or phase=="tw50" then profile=phase end
        if profile and pin.profile~="auto" and pin.profile~=profile then return false end
        if epoch~=ble.epoch then
            box_profile("thaco")
            ble.epoch,ble.wait,S.bridge=epoch,nil,"connect"
            ble.protocol,ble.phase=nil,"gatt"
            ble.accepted,ble.rejected=0,0
        end
        if profile then
            if ble.protocol and ble.protocol~=profile then return false end
            ble.protocol=profile
        end
        if phase then
            tag,rest="H",hb
            ble.phase=phase
            if phase=="icar" or phase=="thaco" or phase=="tw50" then
                ble.wait=ble.wait or uptime()
                ble.phase="waiting"
            else
                box_profile("thaco")
                ble.wait=nil
            end
        else
            tag,rest=kind,hex
        end
    elseif pin then return false
    elseif discovery and tag~="H" and tag~="A" and tag~="B" then return false end
    if tag == "F" then
        if ICAR.active or TW50.active then box_profile("thaco") end
        -- only a reading makes the data new: a notification nothing could be
        -- decoded from, a status, battery or limits frame, or the no-sensor
        -- 77 88 00 00 00 00, leaves the age alone (REVIEW-1.0.9)
        local records = feed(hex_bytes(rest))
        if pin and #records==0 then measured(false) end
        for _, k in ipairs(records) do
            if k == "pressure" or k == "temperature" then
                measured(true)
                S.age, S.valid_at = 0, uptime()
            end
        end
        if not opt.once and not pin then append(FRAMES, FRAMES_MAX, string.format("%.1f %s", uptime(), rest)) end
        return true
    elseif tag == "C" then
        local valid = icar_feed(hex_bytes(rest))
        if not opt.once and not pin then append(FRAMES, FRAMES_MAX, string.format("%.1f C %s", uptime(), rest)) end
        return valid
    elseif tag == "V" then
        local valid = tw50_feed(hex_bytes(rest))
        if not opt.once and not pin then append(FRAMES, FRAMES_MAX, string.format("%.1f V %s", uptime(), rest)) end
        return valid
    elseif tag == "H" then
        local st, age, rssi = rest:match("^(%a+) (%-?%d+) (%-?%d+)")
        if not st then return false end
        S.bridge = st
        if st ~= "up" then ICAR.buf = {} end
        age = tonumber(age)
        S.age = (age and age >= 0) and math.floor(age / 100 + 0.5) / 10 or nil
        rssi = tonumber(rssi)
        S.rssi = (rssi and rssi ~= 0) and rssi or nil
        return true
    elseif tag == "A" then
        return sensor_line(rest)
    elseif tag == "B" then
        return receiver_line(rest)
    elseif tag == "I" then
        local profile = rest:match("^profile (%l[%l%d]*)$")
        if profile == "icar" or profile == "thaco" or profile == "tw50" then
            box_profile(profile)
            return true
        end
        log("bridge: " .. rest)
        return false
    end
    return false
end

-- ------------------------------------------------------------------ main
if opt.once then
    for line in io.lines(opt.once) do process_line(line) end
    print(to_json())
    return
end

os.execute("mkdir -p " .. opt.dir)
log("tpmsd " .. VERSION .. " start, " .. opt.dev)

-- test -c / -p rather than io.open: opening a serial port just to look would
-- toggle DTR/RTS on the bridge, and opening a FIFO for reading would block
-- until a writer turns up.
local function is_tty(path)
    return os.execute("test -c " .. path) == 0
end
local function is_fifo(path)
    return os.execute("test -p " .. path) == 0
end
local function exists(path)
    return is_tty(path) or is_fifo(path)
end

while true do
    if not exists(opt.dev) then
        if S.bridge ~= "absent" then log("bridge gone") end
        S.bridge, S.rssi = "absent", nil
        if pin then box_profile("thaco") else ICAR.buf = {} end
        write_json()
        os.execute("sleep 3")
    else
        log("bridge found")
        -- Raw bytes, no echo back to the bridge, keep DTR up on close. Only
        -- a serial port has line settings; a FIFO has none.
        if is_tty(opt.dev) then
            os.execute("stty -F " .. opt.dev .. " raw -echo -hupcl 2>/dev/null")
        end
        -- Opening a FIFO for reading waits for the writer, which is what we
        -- want: the loop below then blocks on it like a serial port.
        -- Publish the boot mode before a blocking open. Even a controller
        -- that never starts scanning must leave Settings usable.
        if boot and not is_tty(opt.dev) then write_json() end
        local f = io.open(opt.dev, "r")
        if not f then
            log("cannot open " .. opt.dev)
            os.execute("sleep 3")
        else
            while true do
                local line = f:read("*l")
                if not line then break end          -- unplugged or I/O error
                if process_line(line) then write_json() end
            end
            f:close()
            log("bridge closed")
            S.bridge, S.rssi = "absent", nil
            if pin then box_profile("thaco") else ICAR.buf = {} end
            write_json()
            os.execute("sleep 2")
        end
    end
end
