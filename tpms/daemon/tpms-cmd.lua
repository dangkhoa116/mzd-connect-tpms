--[[
tpms-cmd.lua - saves tyre rotation for the TPMS add-on (CMU150, v74).
Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
SPDX-License-Identifier: MIT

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
              last = "/data_persist/tpms/last", sensors = "/data_persist/tpms/sensors" }
do
    local i = 1
    while arg and arg[i] do
        if (arg[i] == "--map" or arg[i] == "--cfg" or arg[i] == "--request"
            or arg[i] == "--data" or arg[i] == "--log" or arg[i] == "--last"
            or arg[i] == "--sensors") and arg[i + 1] then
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

local function write_file(path, content)
    local tmp = path .. ".tmp"
    local f = io.open(tmp, "w")
    if not f then   -- first save: make the folder
        local dir = path:match("^(.*)/[^/]*$")
        if dir and dir ~= "" then os.execute("mkdir -p " .. dir) end
        f = io.open(tmp, "w")
        if not f then return false end
    end
    f:write(content)
    f:close()
    if not os.rename(tmp, path) then
        os.remove(path)   -- Windows (tests) won't rename over a file; Linux does
        if not os.rename(tmp, path) then return false end
    end
    os.execute("sync")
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

local function handle_learn(query)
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
    if not write_file(opt.sensors, line .. "\n") then return 500, "cannot save" end
    return 200, line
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
    if base == "/last" then return handle_last(query) end
    if base == "/learn" then return handle_learn(query) end
    if base == "/receiver" then
        local id = query:match("^id=(%x+)$")
        if not id or #id ~= 12 then return 400, "bad receiver id" end
        local line = "70mai " .. id:lower()
        if not write_file(opt.sensors, line .. "\n") then return 500, "cannot save" end
        return 200, line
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

local line = opt.request or io.read("*l")
if line then line = line:gsub("\r$", "") end
-- Read the headers up to the blank line before answering: closing the
-- socket with unread request bytes makes the kernel send a reset, and the
-- browser may then drop our reply and report a failed save.
if not opt.request and line then
    for _ = 1, 50 do
        local h = io.read("*l")
        if not h or h:gsub("\r$", "") == "" then break end
    end
end
local code, body, ctype = handle(line)
local reason = ({ [200] = "OK", [400] = "Bad Request", [500] = "Internal Server Error" })[code]
io.write("HTTP/1.0 ", code, " ", reason, "\r\n",
    "Content-Type: ", ctype or "text/plain", "\r\n",
    "Access-Control-Allow-Origin: *\r\n",
    "Cache-Control: no-store\r\n",
    "Content-Length: ", #body, "\r\n\r\n", body)
io.flush()
