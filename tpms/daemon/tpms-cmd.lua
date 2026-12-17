--[[
tpms-cmd.lua - saves tyre rotation for the TPMS add-on (CMU150, v74).
Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
SPDX-License-Identifier: LicenseRef-Proprietary

The HMI can't write files, so when the driver swaps two tyres on the TPMS
screen or changes the alert settings, tpms.js asks this handler over HTTP on
the loopback interface:

  GET /swap?a=fl&b=rr     swap what is shown at two positions
  GET /reset              back to the receiver's own positions
  GET /map?m=rr,fr,rl,fl  a whole map at once
  GET /map.js?m=rr,fr,rl,fl&id=1
                          save, then TPMS_MAP(1, true/false); Done on the HMI
  GET /cfg?low=2.5&high=-&temp=90&home=off&notify=on[&cp=warn&cpx=688&cpy=8]
                          the values the HMI warns at ("-" = the receiver's
                          own, which the THACO app sets on the box), and
                          the on/off switches (optional): the home-screen
                          widget and the status-bar notification
  GET /data               the daemon's data.json, for tpms.js when the car's
  GET /data.js            Opera will not read it over file:// (12 Oct 2026);
                          the second wrapped as TPMS_FEED({...}); for a <script>
                          (tpms.js before 1.0.3; kept for a screen not yet updated)
  GET /last?t=UNIX&fl=2.4,30&fr=..&rl=..&rr=..
                          the last values the screen saw and when (the screen
                          has the real time), so the next start can show them
  GET /log?m=TEXT         one line from tpms.js into /tmp/tpms/hmi.log (which
                          way its data comes in), capped at 16 kB
  GET /learn?w=fl&id=80eaca108a78
                          a broadcasting sensor (its address) is at that wheel;
                          it leaves any other wheel it was at. id=- frees the
                          wheel. GET /learn?clear=1 forgets them all.
  GET /receiver?id=a1b2c3d4e5f6
                          select an experimental 70mai receiver instead of
                          individual sensors; /learn?clear=1 returns to THACO.
  GET /ble/list           current revision and temporary discovery rows
  POST /ble/scan-now, /ble/scan-next, /ble/select, /ble/profile, /ble/forget, /ble/source
                          software route, guarded by rev and a source lock
  GET /ws (Upgrade: websocket)
                          data.json pushed as a text frame whenever its seq
                          changes, on one connection that stays open: no new
                          <script> or request in Opera per sample (0.9.16).

It runs once per connection under BusyBox tcpsvd, listening on 127.0.0.1 only:

  tcpsvd -E 127.0.0.1 8766 lua /path/tpms-cmd.lua

and keeps the map in /data_persist/tpms/map (one line "fl fr rl rr": the
receiver slot now at FL, FR, RL, RR) and the settings in
/data_persist/tpms/cfg (one line "low 2.5 high - temp 90 home off notify on"), which
tpmsd.lua reads. Plain Lua 5.1.

  lua tpms-cmd.lua --map FILE --cfg FILE --request "GET /swap?a=fl&b=rr HTTP/1.1"   (test)
]]

local opt = { map = "/data_persist/tpms/map", cfg = "/data_persist/tpms/cfg", request = nil,
              data = "/tmp/tpms/data.json", log = "/tmp/tpms/hmi.log",
              last = "/data_persist/tpms/last", sensors = "/data_persist/tpms/sensors",
              disabled = "/data_persist/tpms/disabled", accept = nil }
do
    local i = 1
    while arg and arg[i] do
        if (arg[i] == "--map" or arg[i] == "--cfg" or arg[i] == "--request"
            or arg[i] == "--data" or arg[i] == "--log" or arg[i] == "--last"
            or arg[i] == "--sensors" or arg[i] == "--disabled" or arg[i] == "--accept")
            and arg[i + 1] then
            opt[arg[i]:sub(3)] = arg[i + 1]
            i = i + 2
        else
            io.stderr:write("unknown option: " .. arg[i] .. "\n")
            os.exit(2)
        end
    end
end

local TYRES = { "fl", "fr", "rl", "rr" }
local VALID = { fl = true, fr = true, rl = true, rr = true }

local function read_map()
    local m = { "fl", "fr", "rl", "rr" }
    local f = io.open(opt.map, "r")
    if not f then return m end
    local line = f:read("*l") or ""
    f:close()
    local got, seen = {}, {}
    for w in line:gmatch("%a+") do got[#got + 1] = w end
    if #got ~= 4 then return m end
    for i = 1, 4 do
        if not VALID[got[i]] or seen[got[i]] then return m end
        seen[got[i]] = true
    end
    return got
end

local function write_file(path, content, ram)
    local tmp = path .. ".tmp"
    local f = io.open(tmp, "w")
    if not f then   -- first save: make the folder
        local dir = path:match("^(.*)/[^/]*$")
        if dir and dir ~= "" then os.execute("mkdir -p " .. dir) end
        f = io.open(tmp, "w")
        if not f then return false end
    end
    local wrote = f:write(content)
    if not f:close() or not wrote then os.remove(tmp); return false end
    if not os.rename(tmp, path) then
        if package.config:sub(1,1) ~= "\\" then os.remove(tmp); return false end
        os.remove(path)   -- Windows (tests) won't rename over a file; Linux does
        if not os.rename(tmp, path) then return false end
    end
    if not ram then os.execute("sync") end
    return true
end

local function write_map(m)
    return write_file(opt.map, table.concat(m, " ") .. "\n")
end

local function index_of(k)
    for i, t in ipairs(TYRES) do if t == k then return i end end
end

-- The values the HMI warns at: every value is validated before anything is
-- written, and a bad request leaves the file untouched ("-" = not set, use
-- the receiver's own).
local CFG_LIMITS = { low = { 1.0, 4.0, "%.1f" }, high = { 1.0, 4.0, "%.1f" },
                     temp = { 40, 120, "%d" } }
-- Optional choices, each from a fixed set: the two switches, and the
-- screen's own preferences, kept here because the car's browser storage is on
-- the read-only root fs and forgets them at every start (12 Oct 2026: the
-- language came back English after each drive).
local SWITCHES = { "home", "notify", "lang", "unit", "tunit", "skin", "view", "cp" }
local CHOICES = {
    home = { on = true, off = true }, notify = { on = true, off = true },
    lang = { en = true, vi = true }, unit = { bar = true, psi = true, kPa = true },
    tunit = { C = true, F = true }, skin = { simple = true, xray = true },
    view = { top = true, front = true },
    cp = { off = true, warn = true, on = true },   -- the box over CarPlay / Android Auto
}
-- Where that box sits (its top-left corner, screen px): the driver drags it
-- there. Whole numbers on the 800x480 screen.
local SPOTS = { "cpx", "cpy" }
local SPOT_MAX = { cpx = 800, cpy = 480 }

local function handle_cfg(query)
    local got, n = {}, 0
    for k, v in query:gmatch("([%a]+)=([^&]*)") do
        if got[k] then return 400, "bad request" end   -- repeated key
        got[k] = v
        n = n + 1
    end
    -- exactly low/high/temp, plus any of the choices
    local extra = 0
    for _, k in ipairs(SWITCHES) do
        local v = got[k]
        if v ~= nil then
            if not CHOICES[k][v] then return 400, "bad " .. k end
            extra = extra + 1
        end
    end
    for _, k in ipairs(SPOTS) do
        local v = got[k]
        if v ~= nil then
            local x = tonumber(v)
            if not v:match("^%d+$") or x > SPOT_MAX[k] then return 400, "bad " .. k end
            got[k] = string.format("%d", x)
            extra = extra + 1
        end
    end
    if n ~= 3 + extra then return 400, "bad request" end
    local out = {}
    for k, lim in pairs(CFG_LIMITS) do
        local s = got[k]
        if s ~= "-" then
            local x = tonumber(s)
            if not x or x < lim[1] or x > lim[2] then return 400, "bad " .. k end
            if lim[3] == "%d" and x % 1 ~= 0 then return 400, "bad " .. k end
            s = string.format(lim[3], x)
        end
        out[k] = s
    end
    local line = string.format("low %s high %s temp %s", out.low, out.high, out.temp)
    for _, k in ipairs(SWITCHES) do
        if got[k] then line = line .. " " .. k .. " " .. got[k] end
    end
    for _, k in ipairs(SPOTS) do
        if got[k] then line = line .. " " .. k .. " " .. got[k] end
    end
    if not write_file(opt.cfg, line .. "\n") then return 500, "cannot save" end
    return 200, line
end

local function read_data()
    local f = io.open(opt.data, "r")
    if not f then return nil end
    local s = f:read("*a")
    f:close()
    if not s or not s:match("^%s*{") then return nil end
    return s
end

-- A line from the screen: only plain printable text, one line, bounded. At
-- 16 kB the file becomes hmi.log.1 and a new one starts, so the newest lines
-- (what happened before a freeze) are always kept; /tmp, gone at power-off,
-- and tpms-boot.sh copies both to flash.
local function hmi_log(q)
    local m = (q:match("^m=([^&]*)") or ""):gsub("%%(%x%x)", function (h)
        return string.char(tonumber(h, 16))
    end):gsub("[^%w%s%p]", "?"):gsub("[\r\n]", " "):sub(1, 200)
    local f = io.open(opt.log, "r")
    local size = f and f:seek("end") or 0
    if f then f:close() end
    if size > 16384 then os.rename(opt.log, opt.log .. ".1") end
    f = io.open(opt.log, "a")
    if not f then return 500, "cannot log" end
    local up = io.open("/proc/uptime", "r")
    local t = up and (up:read("*l") or ""):match("^(%S+)") or "-"
    if up then up:close() end
    f:write(t, " ", m, "\n")
    f:close()
    return 200, "ok"
end

-- The last tyre values the screen saw, with the wall-clock time it saw them
-- (the screen has the real time; this system's clock starts at 1970 on every
-- boot). One line, "t 1791812659 fl 2.4 30 fr 2.4 30 rl 2.4 31 rr 2.3 30",
-- "-" for a value not known; tpmsd.lua echoes it as data.json's "last".
local function handle_last(query)
    local got = {}
    for k, v in query:gmatch("([%a]+)=([^&]*)") do
        if got[k] then return 400, "bad request" end
        got[k] = v
    end
    local t = tonumber(got.t)
    if not t or t % 1 ~= 0 or t < 1600000000 or t > 4102444800 then return 400, "bad t" end
    local out = { string.format("t %d", t) }
    local any = false
    for _, k in ipairs(TYRES) do
        local p, c = (got[k] or ""):match("^([^,]+),([^,]+)$")
        if not p then return 400, "bad " .. k end
        local pn, cn = tonumber(p), tonumber(c)
        if p ~= "-" and not (pn and pn >= 0 and pn <= 6) then return 400, "bad " .. k end
        if c ~= "-" and not (cn and cn % 1 == 0 and cn >= -40 and cn <= 150) then return 400, "bad " .. k end
        any = any or pn ~= nil
        out[#out + 1] = string.format("%s %s %s", k, pn and string.format("%.1f", pn) or "-",
                                      cn and string.format("%d", cn) or "-")
    end
    if not any then return 400, "no values" end
    local line = table.concat(out, " ")
    if not write_file(opt.last, line .. "\n") then return 500, "cannot save" end
    return 200, line
end

-- Which broadcasting sensor is at each source slot (before rotation): one line
-- "fl <id> fr <id> rl <id> rr <id>", "-" for none, read by tpmsd.lua. An id
-- is the sensor's address, 12 hex digits. One sensor at one wheel at most.
local function read_sensors()
    local l = { fl = "-", fr = "-", rl = "-", rr = "-" }
    local f = io.open(opt.sensors, "r")
    if not f then return l end
    local line = f:read("*l") or ""
    f:close()
    local w, got = {}, {}
    for t in line:gmatch("%S+") do w[#w + 1] = t end
    if #w ~= 8 then return l end
    for i = 1, 8, 2 do
        local k, v = w[i], w[i + 1]
        if not VALID[k] or got[k] then return l end
        if v ~= "-" and not (#v == 12 and v:match("^%x+$")) then return l end
        got[k] = v:lower()
    end
    return got
end

local function handle_learn(query, preview)
    local got = {}
    for k, v in query:gmatch("([%a]+)=([^&]*)") do
        if got[k] then return 400, "bad request" end
        got[k] = v
    end
    local l
    if got.clear == "1" and not got.w then
        l = { fl = "-", fr = "-", rl = "-", rr = "-" }
    else
        local w, id = got.w, got.id
        if not (w and VALID[w] and id) then return 400, "bad request" end
        if id ~= "-" and not (#id == 12 and id:match("^%x+$")) then return 400, "bad id" end
        id = id:lower()
        l = read_sensors()
        -- The screen names physical wheels; the file uses the same source
        -- slots as the receiver, so later rotations still apply to both.
        local map = read_map()
        w = map[index_of(w)]
        if id ~= "-" then
            for _, k in ipairs(TYRES) do if l[k] == id then l[k] = "-" end end
        end
        l[w] = id
    end
    local line = string.format("fl %s fr %s rl %s rr %s", l.fl, l.fr, l.rl, l.rr)
    if preview then return 200,line end
    if not write_file(opt.sensors, line .. "\n") then return 500, "cannot save" end
    return 200, line
end

-- ---- the data over a WebSocket (0.9.16)
-- Every poll used to be a <script> or an XHR in Opera and a Lua start here.
-- The overlay HUD on this car (30 Oct 2026) grew Opera by about 2 MB a
-- minute with a <script> a second, until it died: a black screen with
-- wireless CarPlay, a restart without. One connection that stays open
-- creates nothing per sample. Taken from mzd-connect-overlay-hud 1.3.8
-- (vmhud_prefs.lua), with its two review fixes: the ping, and the exit on a
-- failed write.

-- SHA-1 and base64 for the handshake, plain Lua 5.1: numbers are doubles,
-- so 32-bit words, and bit operations a nibble at a time from tables.
local B32 = 4294967296
local NIB = {}
for _, op in ipairs({ "and", "or", "xor" }) do
    local t = {}
    for a = 0, 15 do
        for b = 0, 15 do
            local r, p, x, y = 0, 1, a, b
            for _ = 1, 4 do
                local i, j = x % 2, y % 2
                local v = (op == "and" and i * j) or (op == "or" and ((i + j > 0) and 1 or 0)) or ((i + j) % 2)
                r = r + v * p; p = p * 2; x = (x - i) / 2; y = (y - j) / 2
            end
            t[a * 16 + b] = r
        end
    end
    NIB[op] = t
end
local function bop(t, a, b)
    local r, p = 0, 1
    for _ = 1, 8 do
        local i, j = a % 16, b % 16
        r = r + t[i * 16 + j] * p
        a = (a - i) / 16; b = (b - j) / 16; p = p * 16
    end
    return r
end
local function band(a, b) return bop(NIB["and"], a, b) end
local function bor(a, b) return bop(NIB["or"], a, b) end
local function bxor(a, b) return bop(NIB.xor, a, b) end
local function bnot(a) return B32 - 1 - a end
local function rol(a, n) local h = 2 ^ (32 - n); local hi = math.floor(a / h); return (a - hi * h) * 2 ^ n + hi end

local function sha1(msg)
    local h0, h1, h2, h3, h4 = 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0
    local ml = #msg * 8
    msg = msg .. "\128" .. string.rep("\0", (55 - #msg) % 64)
    for i = 7, 0, -1 do msg = msg .. string.char(math.floor(ml / 2 ^ (8 * i)) % 256) end
    for chunk = 1, #msg, 64 do
        local w = {}
        for i = 0, 15 do
            local a, b, c, d = msg:byte(chunk + 4 * i, chunk + 4 * i + 3)
            w[i] = ((a * 256 + b) * 256 + c) * 256 + d
        end
        for i = 16, 79 do w[i] = rol(bxor(bxor(w[i - 3], w[i - 8]), bxor(w[i - 14], w[i - 16])), 1) end
        local a, b, c, d, e = h0, h1, h2, h3, h4
        for i = 0, 79 do
            local f, k
            if i < 20 then f, k = bor(band(b, c), band(bnot(b), d)), 0x5A827999
            elseif i < 40 then f, k = bxor(bxor(b, c), d), 0x6ED9EBA1
            elseif i < 60 then f, k = bor(bor(band(b, c), band(b, d)), band(c, d)), 0x8F1BBCDC
            else f, k = bxor(bxor(b, c), d), 0xCA62C1D6 end
            local t = (rol(a, 5) + f + e + k + w[i]) % B32
            e, d, c, b, a = d, c, rol(b, 30), a, t
        end
        h0, h1, h2, h3, h4 = (h0 + a) % B32, (h1 + b) % B32, (h2 + c) % B32, (h3 + d) % B32, (h4 + e) % B32
    end
    local out = {}
    for _, h in ipairs({ h0, h1, h2, h3, h4 }) do
        for i = 3, 0, -1 do out[#out + 1] = string.char(math.floor(h / 2 ^ (8 * i)) % 256) end
    end
    return table.concat(out)
end

local B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
local function base64(s)
    local out = {}
    for i = 1, #s, 3 do
        local a, b, c = s:byte(i, i + 2)
        local n = (a * 256 + (b or 0)) * 256 + (c or 0)
        local q = {}
        for j = 3, 0, -1 do local v = math.floor(n / 64 ^ j) % 64; q[#q + 1] = B64:sub(v + 1, v + 1) end
        if not b then q[3], q[4] = "=", "=" elseif not c then q[4] = "=" end
        out[#out + 1] = table.concat(q)
    end
    return table.concat(out)
end

local function ws_accept(key) return base64(sha1(key .. "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")) end

-- one unmasked text frame, server to client
local function ws_frame(s)
    local n = #s
    if n < 126 then return "\129" .. string.char(n) .. s end
    if n < 65536 then return "\129\126" .. string.char(math.floor(n / 256), n % 256) .. s end
    local h = { "\129\127" }
    for i = 7, 0, -1 do h[#h + 1] = string.char(math.floor(n / 2 ^ (8 * i)) % 256) end
    return table.concat(h) .. s
end

local function be(s)                                   -- big-endian bytes -> number
    local n = 0
    for i = 1, #s do n = n * 256 + s:byte(i) end
    return n
end

-- One frame from the client (masked, RFC 6455 5.3) at the head of buf:
-- its opcode, payload and the bytes after it; nil while buf holds only part
-- of one; false for one we will not hold (too big, a long control frame).
local WS_MAX_IN = 4096
local function ws_parse(buf)
    if #buf < 2 then return nil end
    local op, n, i = buf:byte(1) % 16, buf:byte(2) % 128, 3
    if n == 126 then
        if #buf < 4 then return nil end
        n, i = be(buf:sub(3, 4)), 5
    elseif n == 127 then
        if #buf < 10 then return nil end
        n, i = be(buf:sub(3, 10)), 11
    end
    if n > WS_MAX_IN or (op >= 8 and n > 125) then return false end
    local masked = buf:byte(2) >= 128
    local m = masked and i or nil
    if masked then i = i + 4 end
    if #buf < i + n - 1 then return nil end
    local p = buf:sub(i, i + n - 1)
    if masked then
        local b = {}
        for j = 1, n do b[j] = string.char(bxor(p:byte(j), buf:byte(m + (j - 1) % 4))) end
        p = table.concat(b)
    end
    return op, p, buf:sub(i + n)
end

-- A frame whenever data.json's seq changes (tpmsd.lua moves it at least
-- once a second while the bridge is up), checked every STEP s. When it
-- stands still - the bridge is down - a ping every BEAT s anyway: a write is
-- how a handler learns its client went (the write fails, or SIGPIPE ends
-- us), and tcpsvd takes 30 connections at most. Between checks it waits on
-- stdin (socket.select on fd 0), so a Close from the client is answered and
-- ends the handler at once, a ping gets its pong, and end of file ends it
-- too. It reads only the bytes select says are there, one at a time, never
-- waiting in a read: a client that sends half a frame does not stop the
-- frames out or the disabled check, and is dropped after PART s of it.
-- Ends at the disabled flag, and after LIFE s (the screen reconnects).
local WS_LIFE, WS_STEP, WS_BEAT, WS_PART = 3600, 0.5, 3, 10
local function ws_serve(key)
    io.write("HTTP/1.1 101 Switching Protocols\r\n", "Upgrade: websocket\r\n", "Connection: Upgrade\r\n",
        "Sec-WebSocket-Accept: ", ws_accept(key), "\r\n\r\n")
    if not io.flush() then return end
    local ok, sock = pcall(require, "socket.core")
    sock = ok and type(sock) == "table" and sock or {}
    local stdin = { getfd = function () return 0 end, dirty = function () return false end }
    local function wait(s)                             -- true: the client sent something
        if sock.select then
            local r = sock.select({ stdin }, nil, s)
            return r and #r > 0
        end
        if sock.sleep then sock.sleep(s)
        else os.execute("usleep " .. math.floor(s * 1e6) .. " 2>/dev/null || sleep 1") end
        return false
    end
    -- what select says is there, into inbuf: false when the client went or
    -- sent more than a frame we would hold
    local inbuf, partAt = "", nil
    local function pump()
        repeat
            local c = io.read(1)
            if not c then return false end
            inbuf = inbuf .. c
            if #inbuf > WS_MAX_IN + 14 then return false end
        until not (sock.select and #(sock.select({ stdin }, nil, 0) or {}) > 0)
        return true
    end
    local last, t0, sent = nil, os.time(), os.time()
    while os.time() - t0 < WS_LIFE do
        local f = io.open(opt.disabled, "r")
        if f then f:close(); break end
        local d = read_data()
        local seq = d and d:match('"seq"%s*:%s*(%d+)')
        local out
        if d and seq ~= last then
            last = seq
            out = ws_frame((d:gsub("%s+$", "")))
        elseif os.time() - sent >= WS_BEAT then
            out = "\137\0"                                  -- ping, no payload
        end
        if out then
            if not io.write(out) or not io.flush() then return end   -- the client went
            sent = os.time()
        end
        if wait(WS_STEP) then
            if not pump() then return end                   -- the client went
            while true do
                local op, p, rest = ws_parse(inbuf)
                if op == false then return end              -- nothing we will hold
                if not op then break end                    -- only part of one: wait for the rest
                inbuf = rest
                if op == 8 then io.write("\136\0"); io.flush(); return end   -- Close: ours back, and done
                if op == 9 then                             -- ping: pong, the same payload
                    if not io.write("\138", string.char(#p), p) or not io.flush() then return end
                end
            end
        end
        if inbuf == "" then partAt = nil
        elseif not partAt then partAt = os.time()
        elseif os.time() - partAt > WS_PART then return end   -- half a frame, and no more of it
    end
    io.write("\136\0")                                      -- close
    io.flush()
end

-- The BLE API is separate from the legacy GET/image commands. A list
-- row is an ephemeral capability within this daemon session, never a MAC
-- supplied by the browser. Only the wrapper can activate a link on boot.
local run = opt.data:match("^(.*)/") or "."
local persist = opt.sensors:match("^(.*)/") or "."
local nextfile = persist.."/scan-next"
local function first(path)
    local f=io.open(path,"r")
    if not f then return nil end
    local s=f:read("*l")
    f:close()
    return s or ""
end
local function boot_state()
    return first(run.."/ble-boot")
end
local control=run.."/ble-control"
local function runtime()
    local request=first(control)
    local want,mode=(request or "0000000000000000 init"):match("^(%x+) (%w+)$")
    local ack=first(run.."/ble-live")
    local id,phase,t=(ack or ""):match("^(%x+) (%a+) ([%d.]+)$")
    local now=tonumber((first("/proc/uptime") or ""):match("^[%d.]+"))
    t=tonumber(t)
    local ready=id and #id==16 and (phase=="live" or phase=="back") and
        now and t and now>=t and now-t<=15 and want~=nil
    local pending=ready and id~=want
    local temp=ready and mode:sub(1,1)=="d" and (pending or phase=="live")
    return {live=not not ready,pending=not not pending,temp=not not temp,
        scan=not not ((temp and not pending) or (not request and boot_state()=="discovery" and (not ack or ready))),
        token=temp and id or nil}
end
local function radio_mode(line)
    if line=="" or line=="fl - fr - rl - rr -" then return "a" end
    local mac=line:match("^70mai (%x+)$")
    if mac and #mac==12 then return "m" end
    local typ,addr,name=line:match("^gatt (%a+) ([0-9a-f]+) (%w+)$")
    local p=({auto="a",icar="i",thaco="t",tw50="v"})[name]
    if p and #addr==12 then
        if typ=="public" then return "0"..p..addr end
        if typ=="static" and addr:match("^[c-f]") then return "1"..p..addr end
    end
    local a,b,c,d=line:match("^fl ([%x%-]+) fr ([%x%-]+) rl ([%x%-]+) rr ([%x%-]+)$")
    if not a then return end
    local seen={}
    for _,v in ipairs({a,b,c,d}) do
        if v~="-" then
            if #v~=12 or not v:match("^%x+$") or seen[v:lower()] then return end
            seen[v:lower()]=true
        end
    end
    return "s"
end
local function protected()
    return first(nextfile) or first(control) or first(run.."/ble-live") or boot_state()=="discovery" or
           (boot_state() or ""):match("^gatt") or (first(opt.sensors) or ""):match("^%s*gatt")
end

-- Only real instances on the software route use the cross-process lock.
local function source_change(fn)
    if not boot_state() then return fn() end
    local lock=run.."/ble.lock"
    if not lock:match("^[%w/._%-]+$") or os.execute("mkdir "..lock.." 2>/dev/null")~=0 then
        return 409,"busy"
    end
    local ok,a,b,c=pcall(fn)
    os.execute("rmdir "..lock)
    if not ok then return 500,"cannot save" end
    return a,b,c
end
local function revision()
    local bootid=first("/proc/sys/kernel/random/boot_id")
    if not bootid then return nil end
    local hash=sha1(table.concat({bootid,boot_state() or "",first(opt.sensors) or "",
        first(nextfile) or "-",first(control) or ""},"\n"))
    return (hash:gsub(".",function(b) return string.format("%02x",b:byte()) end))
end

local function scan_list(pick)
    local rows,selected,session={},nil,""
    local rt=runtime()
    local f=rt.scan and io.open(run.."/ble-list","r")
    if not f then return session,rows end
    local now=tonumber((first("/proc/uptime") or ""):match("^[%d.]+"))
    local token=f:read("*l") or ""
    if rt.token then token=token:match("^(%x+) "..rt.token.."$") or "" end
    if not now or #token~=32 or not token:match("^%x+$") then f:close(); return session,rows end
    session=token
    for i=1,32 do
        local line=f:read("*l")
        if not line then break end
        local id,typ,addr,at,conn,rssi,hint,uuids,name=line:match(
            "^(%d+) ([01]) (%x+) ([%d.]+) (%-?[%d.]+) (%-?%d+) ([ABST%-]) ([%x,]*) ([%w ._+%-]*)$")
        at,conn=tonumber(at),tonumber(conn)
        if id and #addr==12 and at and conn and now>=at and now-at<=90 then
            local stable=typ=="0" or addr:match("^[c-f]")
            local can=conn>=0 and now>=conn and now-conn<=45
            local save=can and stable and hint~="B" and hint~="S"
            local kind=typ=="0" and "public" or stable and "static" or "private"
            if pick==id and save then selected=kind.." "..addr end
            rows[#rows+1]=string.format(
                '{"id":"%s","name":"%s","suffix":"%s","type":"%s","rssi":%d,"age":%d,"hint":"%s","services":"%s","connectable":%s,"save":%s}',
                id,name,addr:sub(-4),kind,tonumber(rssi),math.floor(now-at),hint,uuids,tostring(can),tostring(not not save))
        end
    end
    f:close()
    return session,rows,selected
end

local profiles={auto=true,thaco=true,icar=true,tw50=true}
local function ble_post(path,body)
    if not boot_state() then return 409,"radio unavailable" end
    local rev,q=body:match("^rev=(%x+)&(.+)$")
    if not rev or rev~=revision() then return 409,"changed" end
    local old=first(opt.sensors) or ""
    local rt=runtime()
    local instant=rt.live and path~="scan-next"
    local start=path=="scan-now" and q=="enable=1"
    local cancel=path=="scan-now" and q=="enable=0"
    if rt.pending and not (cancel and rt.temp) then return 409,"switch in progress" end
    local line
    if path=="scan-next" then
        if rt.temp then return 409,"already scanning" end
        if q=="enable=1" and not rt.scan then
            if not write_file(nextfile,"1\n") then return 500,"cannot schedule" end
        elseif q=="enable=0" then
            if first(nextfile) and not os.remove(nextfile) then return 500,"cannot cancel" end
            os.remove(run.."/ble-error")
        else return 400,"bad schedule" end
    elseif first(nextfile) then return 409,"cancel scan first"
    elseif path=="scan-now" then
        if not instant or not ((start and not rt.scan) or (cancel and rt.temp)) then
            return 409,"scan unavailable"
        end
    elseif path=="select" then
        local sess,id,profile=q:match("^session=(%x+)&id=(%d+)&profile=(%w+)$")
        if not profiles[profile] then return 400,"bad profile" end
        local session,_,target=scan_list(id)
        if not target or sess~=session then return 409,"expired" end
        line="gatt "..target.." "..profile
    elseif path=="profile" then
        local profile=q:match("^profile=(%w+)$")
        local prefix=old:match("^(gatt %a+ %x+ )%w+$")
        if not prefix or not profiles[profile] then return 400,"bad profile" end
        line=prefix..profile
    elseif path=="forget" and q=="confirm=1" then
        line="fl - fr - rl - rr -"
    elseif path=="source" then
        local id=q:match("^receiver=(%x+)$")
        if id and #id==12 then line="70mai "..id:lower()
        elseif q:match("^w=%a+&id=[%x%-]+$") then
            local status
            status,line=handle_learn(q,true)
            if status~=200 then return status,line end
        else return 400,"bad source" end
    else return 400,"bad operation" end
    -- Stage in RAM before saving. The radio sees the new generation only
    -- after the persistent selection has been read back successfully.
    local stage=control..".stage"
    if instant then
        local mode=radio_mode(line or old)
        local id=(first("/proc/sys/kernel/random/uuid") or ""):gsub("-",""):sub(1,16)
        if not mode or #id~=16 or not id:match("^[0-9a-f]+$") then return 409,"invalid source" end
        if not write_file(stage,id.." "..(start and "d" or "")..mode.."\n",true) then return 500,"cannot stage" end
    end
    if line and (not write_file(opt.sensors,line.."\n") or first(opt.sensors)~=line) then
        os.remove(stage)
        return 500,"cannot save"
    end
    if instant and not os.rename(stage,control) then
        os.remove(stage)
        if line then
            if old=="" then os.remove(opt.sensors) else write_file(opt.sensors,old.."\n") end
        end
        return 500,"cannot switch"
    end
    if line then
        -- The old "last" cache has no source identifier. Keep it out of
        -- the next boot even when returning from GATT to automatic mode.
        if old~=line and opt.last==persist.."/last" then os.remove(opt.last) end
    end
    return 200,'{"rev":"'..revision()..'","runtime":'..tostring(instant)..',"scan_next":'..tostring(first(nextfile)=="1")..'}',"application/json"
end

local function ble_api(line,hdr)
    if hdr.host~="127.0.0.1:8766" or
       (hdr.origin and hdr.origin~="null" and hdr.origin~="file://" and
        hdr.origin~="http://127.0.0.1:8800") then return 400,"invalid origin" end
    if line:match("^GET /ble/list HTTP/1%.[01]$") then
        local rev=revision()
        if not boot_state() or not rev then return 409,"radio unavailable" end
        local session,rows=scan_list()
        local rt=runtime()
        return 200,'{"rev":"'..rev..'","session":"'..session..'","runtime":'..tostring(rt.live)..
            ',"temporary":'..tostring(rt.temp)..',"scanning":'..tostring(rt.scan)..
            ',"switching":'..tostring(rt.pending)..',"rows":['..table.concat(rows,",")..']}',
            "application/json"
    end
    local path=line:match("^POST /ble/([%a%-]+) HTTP/1%.[01]$")
    local n=tonumber((hdr["content-length"] or ""):match("^%d+$"))
    if not path or not n or n>192 or n<1 or hdr["transfer-encoding"] then return 400,"bad request" end
    local body=io.read(n)
    if not body or #body~=n then return 400,"short request" end
    return source_change(function() return ble_post(path,body) end)
end

-- One request line -> status code, body and (optionally) its content type.
local function handle(line)
    local path = line and line:match("^GET (%S+)")
    if not path then return 400, "bad request" end
    -- cmdSend's image fallback appends this cache buster. Keep the strict
    -- command validation below, but accept the same operation via an image.
    path = path:gsub("[?&]_=%d+$", "")
    local base, query = path:match("^([^?]*)%??(.*)$")
    if base == "/data" or base == "/data.js" then
        local d = read_data()
        if not d then return 500, "no data" end
        if base == "/data" then return 200, d, "application/json" end
        return 200, "TPMS_FEED(" .. d:gsub("%s+$", "") .. ");\n", "application/javascript"
    end
    if base == "/log" then return hmi_log(query) end
    if base == "/last" then
        local boot=boot_state()
        local rt=runtime()
        if rt.pending or rt.temp then return 409,"source changed" end
        if boot and ((not rt.live and (boot=="discovery" or boot=="invalid" or boot:match("^gatt"))) or
                (first(opt.sensors) or ""):match("^%s*gatt")) then return 409,"source changed" end
        return handle_last(query)
    end
    if base == "/learn" or base == "/receiver" then
        return source_change(function()
        if protected() then return 409,"use BLE settings" end
        if base == "/learn" then return handle_learn(query) end
        local id = query:match("^id=(%x+)$")
        if not id or #id ~= 12 then return 400, "bad receiver id" end
        local line = "70mai " .. id:lower()
        if not write_file(opt.sensors, line .. "\n") then return 500, "cannot save" end
        return 200, line
        end)
    end
    local cfgq = path:match("^/cfg%?(.*)$")
    if cfgq then return handle_cfg(cfgq) end
    -- a whole map at once: Cancel on the screen puts back the one a round
    -- of swaps started from. It must name each tyre exactly once.
    local mq = path:match("^/map%?m=([%a,]+)$")
    local jsmap, id = query:match("^m=([%a,]+)&id=(%d+)$")
    if mq or (base == "/map.js" and jsmap and id) then
        if base == "/map.js" then mq = jsmap end
        local function reply(code, body)
            if base ~= "/map.js" then return code, body end
            -- A fixed callback and digits-only id; never execute supplied JS.
            -- The reply follows the atomic write, so the HMI can confirm a
            -- save without waiting for the daemon's next map refresh.
            return 200, 'if(typeof TPMS_MAP==="function"){TPMS_MAP(' .. id .. ',' ..
                (code == 200 and "true" or "false") .. ');}\n', "application/javascript"
        end
        local m, seen = {}, {}
        for w in mq:gmatch("[^,]+") do
            if not VALID[w] or seen[w] then return reply(400, "bad map") end
            seen[w] = true
            m[#m + 1] = w
        end
        if #m ~= 4 then return reply(400, "bad map") end
        return reply(write_map(m) and 200 or 500, table.concat(m, " "))
    end
    if path == "/reset" then
        return write_map({ "fl", "fr", "rl", "rr" }) and 200 or 500, "fl fr rl rr"
    end
    local a, b = path:match("^/swap%?a=(%a%a)&b=(%a%a)$")
    if not (a and b and VALID[a] and VALID[b]) then return 400, "bad request" end
    local m = read_map()
    if a ~= b then
        local i, j = index_of(a), index_of(b)
        m[i], m[j] = m[j], m[i]
        if not write_map(m) then return 500, "cannot save" end
    end
    return 200, table.concat(m, " ")
end

if opt.accept then print(ws_accept(opt.accept)); os.exit(0) end   -- (test)
-- Unbuffered: what a WebSocket client sends after its headers must stay in
-- the socket, where select() sees it, not in stdio's buffer.
io.stdin:setvbuf("no")
local line = opt.request or io.read("*l")
if line then line = line:gsub("\r$", "") end
-- Read the headers up to the blank line before answering: closing the
-- socket with unread request bytes makes the kernel send a reset, and the
-- browser may then drop our reply and report a failed save. /ws needs two
-- of them.
local hdr = {}
if not opt.request and line then
    for _ = 1, 50 do
        local h = io.read("*l")
        if not h then break end
        h = h:gsub("\r$", "")
        if h == "" then break end
        local k, v = h:match("^([%w%-]+):%s*(.-)%s*$")
        if k then hdr[k:lower()] = v end
    end
end
local code, body, ctype
local cors="Access-Control-Allow-Origin: *\r\n"
if line and line:match("^%u+ /ble/") then
    code,body,ctype=ble_api(line,hdr)
    cors=(hdr.origin=="null" or hdr.origin=="file://" or hdr.origin=="http://127.0.0.1:8800")
        and ("Access-Control-Allow-Origin: "..hdr.origin.."\r\n") or ""
elseif line and line:match("^GET /ws[%?% ]") then
    -- Only 127.0.0.1 can reach us, so a key and the upgrade are all it takes
    -- (no Origin or subprotocol check, as the overlay's).
    local key = hdr["sec-websocket-key"]
    if key and key:match("^[%w%+/=]+$") and (hdr.upgrade or ""):lower() == "websocket" then
        ws_serve(key)
        os.exit(0)
    end
    code, body = 400, "bad request"
else
    code, body, ctype = handle(line)
end
local reason = ({ [200] = "OK", [400] = "Bad Request", [409] = "Conflict", [500] = "Internal Server Error" })[code]
io.write("HTTP/1.0 ", code, " ", reason, "\r\n",
    "Content-Type: ", ctype or "text/plain", "\r\n",
    cors,
    "Cache-Control: no-store\r\n",
    "Content-Length: ", #body, "\r\n\r\n", body)
io.flush()
