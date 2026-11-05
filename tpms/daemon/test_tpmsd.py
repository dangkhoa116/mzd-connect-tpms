"""Check tpmsd.lua against the reference decoder (../decoder.py), under Lua 5.1.

    pip install lupa
    python tpms/daemon/test_tpmsd.py

Runs tpmsd.lua --once on bridge lines and compares its data.json with what
decoder.py makes from the same frames.
"""
import json
import re
import os
import sys
import tempfile

import lupa.lua51 as lua51

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from decoder import Decoder, decode_adv, decode_70mai, frame  # noqa: E402

SCRIPT = os.path.join(HERE, "tpmsd.lua")
CMD = os.path.join(HERE, "tpms-cmd.lua")


def run_lua(lines, map_file=None, cfg_file=None, last_file=None, sensors_file=None, times=None, radio_file=None, br_file=None):
    """tpmsd.lua --once <file> -> parsed JSON."""
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, newline="\n") as f:
        f.write("\n".join(lines) + "\n")
        path = f.name
    try:
        rt = lua51.LuaRuntime()
        if times is not None:
            if len(times) != len(lines):
                raise ValueError("one uptime per input line is required")
            # Drive the real --once loop with a deterministic monotonic clock.
            # Every line advances time; all uptime reads for that line agree.
            rt.globals().test_times = rt.table_from(times)
            rt.execute("""
                local open, lines = io.open, io.lines
                local now = 0
                io.open = function(path, ...)
                    if path == '/proc/uptime' then
                        return {read = function() return now end, close = function() end}
                    end
                    return open(path, ...)
                end
                io.lines = function(path)
                    local next_line, i = lines(path), 0
                    return function()
                        local line = next_line()
                        i = i + 1
                        if line then now = test_times[i] end
                        return line
                    end
                end
            """)
        out = []
        rt.globals().print = lambda *a: out.append(" ".join(str(x) for x in a))
        args = ["--once", path.replace("\\", "/")]
        args += ["--map", (map_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-map")).replace("\\", "/")]
        args += ["--cfg", (cfg_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-cfg")).replace("\\", "/")]
        args += ["--last", (last_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-last")).replace("\\", "/")]
        args += ["--sensors", (sensors_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-sensors")).replace("\\", "/")]
        args += ["--brpsi", (br_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-brpsi")).replace("\\", "/")]
        args += ["--radio", (radio_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-radio")).replace("\\", "/")]
        rt.execute("arg = {...}", *args)
        with open(SCRIPT, encoding="utf-8") as s:
            rt.execute(s.read())
        return json.loads(out[-1])
    finally:
        os.unlink(path)


def run_cmd(map_file, request, cfg_file=None, extra=(), headers=False):
    """tpms-cmd.lua --map FILE --cfg FILE --request LINE -> (status code, body)."""
    rt = lua51.LuaRuntime()
    cfg_file = cfg_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-cfg")
    rt.execute("arg = {...}", "--map", map_file.replace("\\", "/"),
               "--cfg", cfg_file.replace("\\", "/"), "--request", request,
               *[e.replace("\\", "/") for e in extra])
    rt.execute("__buf = {}; io.write = function(...) for i = 1, select('#', ...) do "
               "__buf[#__buf + 1] = tostring((select(i, ...))) end end; io.flush = function() end")
    with open(CMD, encoding="utf-8") as s:
        rt.execute(s.read())
    reply = "".join(rt.globals().__buf.values())
    head, body = reply.split("\r\n\r\n", 1)
    if headers:
        return int(reply.split(" ")[1]), body, head
    return int(reply.split(" ")[1]), body


def data_tests():
    """tpms-cmd.lua hands the screen data.json over HTTP and takes its log lines."""
    failed = 0
    d = tempfile.mkdtemp()
    m, data, log = (os.path.join(d, n) for n in ("map", "data.json", "hmi.log"))
    ex = ("--data", data, "--log", log)

    def check(name, ok, detail=""):
        nonlocal failed
        print("%-22s %s%s" % (name, "ok" if ok else "FAIL", "" if ok else "  " + repr(detail)))
        failed += not ok

    code, body = run_cmd(m, "GET /data HTTP/1.1", extra=ex)
    check("data: none yet", code == 500, body)
    js = '{"connected":true,"seq":7}\n'
    with open(data, "w", newline="\n") as f:
        f.write(js)
    code, body, head = run_cmd(m, "GET /data?_=123 HTTP/1.1\r", extra=ex, headers=True)
    check("data: the json", code == 200 and body == js and "application/json" in head
          and "Access-Control-Allow-Origin: *" in head, (code, body, head))
    code, body, head = run_cmd(m, "GET /data.js?_=124 HTTP/1.1", extra=ex, headers=True)
    check("data.js: a feed call", code == 200 and body == 'TPMS_FEED({"connected":true,"seq":7});\n'
          and "javascript" in head and "no-store" in head, (code, body))
    with open(data, "w") as f:
        f.write("half a fi")
    code, _ = run_cmd(m, "GET /data.js HTTP/1.1", extra=ex)
    check("data: not json", code == 500)
    code, _ = run_cmd(m, "GET /log?m=feed%20script-file%20ok&_=9 HTTP/1.1", extra=ex)
    code2, _ = run_cmd(m, "GET /log?m=a%0Ab%3Cx%3E HTTP/1.1", extra=ex)
    lines = open(log).read().splitlines()
    check("log: two lines", code == 200 and code2 == 200 and len(lines) == 2
          and lines[0].endswith(" feed script-file ok") and lines[1].endswith(" a b<x>"), lines)
    with open(log, "a") as f:
        f.write("x" * 17000 + "\n")
    run_cmd(m, "GET /log?m=more HTTP/1.1", extra=ex)
    new, old = open(log).read(), open(log + ".1").read()
    check("log: full file rolls to .1, newest kept",
          new.endswith(" more\n") and len(new) < 100 and "x" * 17000 in old and "more" not in old,
          (len(new), len(old)))
    run_cmd(m, "GET /log?m=again HTTP/1.1", extra=ex)
    check("log: then appends again", open(log).read().count("\n") == 2)
    check("map untouched", not os.path.exists(m))
    return failed


def rotation_tests():
    """Swap tyres with tpms-cmd.lua, then check tpmsd.lua shows them moved."""
    failed = 0
    d = tempfile.mkdtemp()
    m = os.path.join(d, "map")
    lines = ["F 55AA14110E171617", "H up 100 -60"]   # FL 1.4 bar alarm, FR 2.3, RL 2.2, RR 2.3

    def check(name, ok):
        nonlocal failed
        print("%-22s %s" % (name, "ok" if ok else "FAIL"))
        failed += not ok

    code, body = run_cmd(m, "GET /swap?a=fl&b=rr HTTP/1.1\r")   # as tcpsvd passes it
    got = run_lua(lines, m)
    check("swap fl-rr", code == 200 and body == "rr fr rl fl" and got["map"] == "rr fr rl fl"
          and got["tyres"]["rr"]["p"] == 1.4 and got["tyres"]["rr"]["alarm"] is True
          and got["tyres"]["fl"]["p"] == 2.3 and got["tyres"]["fl"]["alarm"] is False)
    run_cmd(m, "GET /swap?a=fl&b=rl HTTP/1.1")
    got = run_lua(lines, m)
    check("second swap", got["map"] == "rl fr rr fl" and got["tyres"]["fl"]["p"] == 2.2)
    code, _ = run_cmd(m, "GET /swap?a=fl&b=xx HTTP/1.1")
    check("bad request", code == 400 and open(m).read().strip() == "rl fr rr fl")
    code, _ = run_cmd(m, "POST /reset HTTP/1.1")
    check("not GET", code == 400)
    code, body = run_cmd(m, "GET /reset HTTP/1.1")
    got = run_lua(lines, m)
    check("reset", code == 200 and got["map"] == "fl fr rl rr" and got["tyres"]["fl"]["p"] == 1.4)
    with open(m, "w") as f:
        f.write("fl fl rl rr\n")
    got = run_lua(lines, m)
    check("damaged map ignored", got["map"] == "fl fr rl rr" and got["tyres"]["fl"]["p"] == 1.4)
    return failed


def map_tests():
    """Cancel on the screen: tpms-cmd.lua /map puts a whole map back."""
    failed = 0
    d = tempfile.mkdtemp()
    m = os.path.join(d, "map")
    lines = ["F 55AA14110E171617", "H up 100 -60"]   # FL 1.4 bar alarm, FR 2.3, RL 2.2, RR 2.3

    def check(name, ok, detail=""):
        nonlocal failed
        print("%-22s %s%s" % (name, "ok" if ok else "FAIL", "" if ok else "  " + repr(detail)))
        failed += not ok

    run_cmd(m, "GET /swap?a=fl&b=rr HTTP/1.1")
    run_cmd(m, "GET /swap?a=fl&b=rl HTTP/1.1")
    code, body = run_cmd(m, "GET /map?m=rr,fr,rl,fl HTTP/1.1")    # back to after the first swap
    got = run_lua(lines, m)
    check("map put back", code == 200 and body == "rr fr rl fl" and got["map"] == "rr fr rl fl"
          and got["tyres"]["rr"]["p"] == 1.4, (code, body, got["map"]))
    for name, q in [("map: a tyre twice", "fl,fl,rl,rr"), ("map: three", "fl,fr,rl"),
                    ("map: five", "fl,fr,rl,rr,fl"), ("map: unknown", "fl,fr,rl,xx"),
                    ("map: empty", "")]:
        code, _ = run_cmd(m, "GET /map?m=" + q + " HTTP/1.1")
        check(name, code == 400 and open(m).read().strip() == "rr fr rl fl", code)
    code, body = run_cmd(m, "GET /map?m=rl,fr,rr,fl&_=1792253744000 HTTP/1.1")
    check("map: image fallback", code == 200 and body == "rl fr rr fl", (code, body))
    code2, body2 = run_cmd(m, "GET /map?m=rl,fr,rr,fl&_=1792253744001 HTTP/1.1")
    check("map: retry is idempotent", code2 == 200 and body2 == body, (code2, body2))
    code, _ = run_cmd(m, "GET /map?m=fl,fr,rl,rr&extra=1 HTTP/1.1")
    check("map: unexpected query refused", code == 400 and open(m).read().strip() == "rl fr rr fl", code)
    code, body, head = run_cmd(m, "GET /map.js?m=rr,rl,fr,fl&id=7&_=123 HTTP/1.1", headers=True)
    check("map.js: confirms write", code == 200 and "TPMS_MAP(7,true)" in body
          and "javascript" in head and "no-store" in head
          and open(m).read().strip() == "rr rl fr fl", (code, body))
    code, body = run_cmd(m, "GET /map.js?m=fl,fl,rl,rr&id=8 HTTP/1.1")
    check("map.js: refuses bad map", code == 200 and "TPMS_MAP(8,false)" in body
          and open(m).read().strip() == "rr rl fr fl", (code, body))
    code, _ = run_cmd(m, "GET /map.js?m=fl,fr,rl,rr&id=alert(1) HTTP/1.1")
    check("map.js: fixed callback only", code == 400 and open(m).read().strip() == "rr rl fr fl", code)
    return failed


def cfg_tests():
    """Save warn-at values with tpms-cmd.lua, then check tpmsd.lua echoes them."""
    failed = 0
    d = tempfile.mkdtemp()
    m = os.path.join(d, "map")
    c = os.path.join(d, "cfg")
    # limits frame 55AA 97 23 12 20 4B 00: the box's own low 1.8, high 3.2, temp 75
    lines = ["F 55AA972312204B00", "F 55AA001117171617", "H up 100 -60"]

    def check(name, ok):
        nonlocal failed
        print("%-22s %s" % (name, "ok" if ok else "FAIL"))
        failed += not ok

    code, body = run_cmd(m, "GET /cfg?low=2.5&high=-&temp=90 HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("cfg save", code == 200 and body == "low 2.5 high - temp 90"
          and open(c).read() == "low 2.5 high - temp 90\n")
    check("cfg echoed", got["cfg"] == {"low": 2.5, "high": None, "temp": 90, "home": None, "notify": None}
          and got["limits"] == {"low": 1.8, "high": 3.2, "temp": 75})   # box's own kept

    code, _ = run_cmd(m, "GET /cfg?low=-&high=-&temp=- HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("all clear", code == 200 and got["cfg"] == {"low": None, "high": None, "temp": None, "home": None, "notify": None})

    for name, q in [("low out of range", "low=0.5&high=-&temp=-"),
                    ("high out of range", "low=-&high=4.5&temp=-"),
                    ("temp not integer", "low=-&high=-&temp=90.5"),
                    ("unknown key", "low=-&high=-&temp=-&foo=1"),
                    ("missing key", "low=-&temp=-"),
                    ("home not on/off", "low=-&high=-&temp=-&home=1"),
                    ("home, missing key", "low=-&temp=-&home=on")]:
        code, _ = run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
        check(name, code == 400 and open(c).read() == "low - high - temp -\n")

    # the home-screen widget's on/off rides along with the warn-at values
    code, body = run_cmd(m, "GET /cfg?low=2.5&high=-&temp=90&home=off HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("home off saved", code == 200 and body == "low 2.5 high - temp 90 home off"
          and open(c).read() == "low 2.5 high - temp 90 home off\n")
    check("home off echoed", got["cfg"] == {"low": 2.5, "high": None, "temp": 90, "home": False, "notify": None})
    code, _ = run_cmd(m, "GET /cfg?low=2.5&high=-&temp=90&home=on HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("home on echoed", code == 200 and got["cfg"]["home"] is True)

    # and so does the status-bar notification's
    code, body = run_cmd(m, "GET /cfg?low=2.5&high=-&temp=90&home=on&notify=off HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("notify off saved", code == 200 and body == "low 2.5 high - temp 90 home on notify off")
    check("notify off echoed", got["cfg"]["notify"] is False and got["cfg"]["home"] is True)
    code, _ = run_cmd(m, "GET /cfg?low=2.5&high=-&temp=90&notify=on HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("notify alone", code == 200 and got["cfg"]["notify"] is True and got["cfg"]["home"] is None)
    for name, q in [("notify not on/off", "low=-&high=-&temp=-&notify=yes"),
                    ("switch, missing key", "low=-&temp=-&home=on&notify=on")]:
        code, _ = run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
        check(name, code == 400 and open(c).read() == "low 2.5 high - temp 90 notify on\n")

    got = run_lua(lines, m)   # no cfg file at all
    check("no cfg file", got["cfg"] == {"low": None, "high": None, "temp": None, "home": None, "notify": None})
    with open(c, "w") as f:
        f.write("low 9 high - temp\n")
    got = run_lua(lines, m, c)
    check("damaged cfg ignored", got["cfg"] == {"low": None, "high": None, "temp": None, "home": None, "notify": None})
    with open(c, "w") as f:
        f.write("low 2.5 high - temp 90 home maybe\n")
    got = run_lua(lines, m, c)
    check("damaged home ignored", got["cfg"] == {"low": 2.5, "high": None, "temp": 90, "home": None, "notify": None})

    # the screen's preferences: the car's browser storage forgets them
    q = "low=2.5&high=-&temp=90&home=on&notify=on&lang=vi&unit=kPa&tunit=F&skin=xray&view=front"
    code, body = run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("prefs saved", code == 200 and body.endswith("lang vi unit kPa tunit F skin xray view front"))
    check("prefs echoed", got["cfg"].get("lang") == "vi" and got["cfg"].get("unit") == "kPa"
          and got["cfg"].get("tunit") == "F" and got["cfg"].get("skin") == "xray"
          and got["cfg"].get("view") == "front" and got["cfg"]["low"] == 2.5)
    for name, q in [("lang not en/vi", "low=-&high=-&temp=-&lang=fr"),
                    ("view back is gone", "low=-&high=-&temp=-&view=back"),
                    ("unit wrong case", "low=-&high=-&temp=-&unit=KPA")]:
        code, _ = run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
        check(name, code == 400 and "lang vi" in open(c).read())
    with open(c, "w") as f:
        f.write("low - high - temp - lang de view side\n")
    got = run_lua(lines, m, c)
    check("damaged prefs ignored", "lang" not in got["cfg"] and "view" not in got["cfg"])

    # the box over CarPlay: off/warn/on, and where the driver dragged it
    q = "low=-&high=-&temp=-&home=on&notify=on&cp=warn&cpx=688&cpy=8"
    code, body = run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
    got = run_lua(lines, m, c)
    check("carplay box saved", code == 200 and body.endswith("cp warn cpx 688 cpy 8"))
    check("carplay box echoed", got["cfg"].get("cp") == "warn" and got["cfg"].get("cpx") == 688
          and got["cfg"].get("cpy") == 8)
    for name, q in [("cp not a choice", "low=-&high=-&temp=-&cp=maybe"),
                    ("cpx off screen", "low=-&high=-&temp=-&cpx=801"),
                    ("cpy negative", "low=-&high=-&temp=-&cpy=-5"),
                    ("cpx not whole", "low=-&high=-&temp=-&cpx=10.5"),
                    ("cpx repeated", "low=-&high=-&temp=-&cpx=1&cpx=2")]:
        code, _ = run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
        check(name, code == 400 and "cp warn" in open(c).read())
    with open(c, "w") as f:
        f.write("low - high - temp - cp sometimes cpx 9000 cpy x\n")
    got = run_lua(lines, m, c)
    check("damaged carplay box ignored", not any(k in got["cfg"] for k in ("cp", "cpx", "cpy")))

    # cfg.js beside the cfg file: the same "cfg" as a script, for tpms.js's
    # start (before the daemon and the loopback service are up)
    q = "low=2.5&high=-&temp=90&home=on&notify=on&lang=vi&unit=bar&tunit=C&skin=xray&view=front"
    run_cmd(m, "GET /cfg?" + q + " HTTP/1.1", c)
    got = run_lua(lines, m, c)
    js = open(c + ".js").read() if os.path.exists(c + ".js") else ""
    mt = re.match(r"^TPMS_SAVED\((.*)\);\n$", js, re.S)
    check("cfg.js written", mt is not None)
    check("cfg.js = data.json's cfg", mt is not None and json.loads(mt.group(1)) == got["cfg"])
    os.remove(c)
    got = run_lua(lines, m, c)
    js = open(c + ".js").read() if os.path.exists(c + ".js") else ""
    check("cfg.js follows a change", '"skin"' not in js and json.loads(js[len("TPMS_SAVED("):-3]) == got["cfg"])
    return failed


def last_tests():
    """The last values the screen saw, saved by tpms-cmd.lua, echoed by tpmsd.lua."""
    failed = 0
    d = tempfile.mkdtemp()
    m, last = os.path.join(d, "map"), os.path.join(d, "last")
    ex = ("--last", last)
    lines = ["H scan -1 0"]          # a fresh start: the box not found yet

    def check(name, ok, detail=""):
        nonlocal failed
        print("%-22s %s%s" % (name, "ok" if ok else "FAIL", "" if ok else "  " + repr(detail)))
        failed += not ok

    got = run_lua(lines, m, last_file=last)
    check("no last yet", "last" not in got, got)
    code, body = run_cmd(m, "GET /last?t=1791812659&fl=2.4,32&fr=2.4,30&rl=2.4,32&rr=2.3,30&_=5 HTTP/1.1", extra=ex)
    check("last saved", code == 200 and open(last).read()
          == "t 1791812659 fl 2.4 32 fr 2.4 30 rl 2.4 32 rr 2.3 30\n", (code, body))
    got = run_lua(lines, m, last_file=last)
    check("last echoed", got.get("last") == {"t": 1791812659, "fl": [2.4, 32], "fr": [2.4, 30],
                                             "rl": [2.4, 32], "rr": [2.3, 30]}
          and got["connected"] is False, got.get("last"))
    code, _ = run_cmd(m, "GET /last?t=1791812700&fl=2.5,-&fr=-,-&rl=2.4,31&rr=2.3,30 HTTP/1.1", extra=ex)
    got = run_lua(lines, m, last_file=last)
    check("unknown values", code == 200 and got["last"]["fl"] == [2.5, None] and got["last"]["fr"] == [None, None])
    for name, q in [("t from 1970", "t=1000&fl=2.4,30&fr=2.4,30&rl=2.4,30&rr=2.4,30"),
                    ("t not a number", "t=x&fl=2.4,30&fr=2.4,30&rl=2.4,30&rr=2.4,30"),
                    ("pressure too high", "t=1791812659&fl=9,30&fr=2.4,30&rl=2.4,30&rr=2.4,30"),
                    ("tyre missing", "t=1791812659&fl=2.4,30&fr=2.4,30&rl=2.4,30"),
                    ("nothing known", "t=1791812659&fl=-,-&fr=-,-&rl=-,-&rr=-,-")]:
        code, _ = run_cmd(m, "GET /last?" + q + " HTTP/1.1", extra=ex)
        check(name, code == 400 and open(last).read().startswith("t 1791812700 "))
    with open(last, "w") as f:
        f.write("t 1791812659 fl 2.4\n")
    got = run_lua(lines, m, last_file=last)
    check("damaged last ignored", "last" not in got)
    return failed


def run_ref(frames, age):
    d = Decoder()
    for fr in frames:
        d.feed(frame(fr), now=0)
    return d.to_dict(now=age)


def same(a, b, path=""):
    if isinstance(a, dict):
        return all(same(a[k], b[k], path + "." + k) for k in b)   # extra keys in a are allowed
    if isinstance(b, float) or isinstance(a, float):
        ok = a is not None and b is not None and abs(a - b) < 1e-9
    else:
        ok = a == b
    if not ok:
        print("  mismatch at %s: lua=%r ref=%r" % (path, a, b))
    return ok


CASES = [
    ("normal", ["55 AA 00 11 17 17 16 17", "55 AA 77 88 1E 1F 1D 1E",
                "55 AA F9 AC 03 03 02 03", "55 AA 97 23 12 20 4B 00"]),
    ("fl alarm", ["55 AA 14 11 0E 17 16 17"]),
    ("both rears", ["55 AA C4 11 17 17 0E 0E"]),
    ("all four", ["55 AA F4 11 05 06 07 08"]),
    ("status only keeps p", ["55 AA C4 11 17 17 0E 0E", "55 AA 00 00 00 00 00 00"]),
    ("ignored frames", ["55 AA 99 11 00 00 00 00", "12 34", "55 AA F7 01 02 03 04 05"]),
    ("hot tyre", ["55 AA 77 88 50 1A 1C 1B"]),
    ("box heard no sensor yet (trip 14b)", ["55 AA 00 00 FF FF FF FF", "55 AA 77 88 00 00 00 00"]),
    ("one tyre unheard", ["55 AA 00 11 17 FF 16 17", "55 AA 77 88 1E 00 1D 00"]),
]


def real_tests():
    """The bridge's own output from the real box (5 Oct 2026, 2 min, box address
    cut to its last octet), replayed at many points: every one must match
    decoder.py. Its frames are nine bytes - the checksum the app's code hid."""
    failed = 0
    with open(os.path.join(HERE, "testdata", "real-board-20261005.txt"), encoding="utf-8") as f:
        lines = f.read().splitlines()
    cuts = list(range(15, len(lines), 37)) + [len(lines)]
    bad = 0
    for cut in cuts:
        part = lines[:cut]
        got = run_lua(part)
        d, age, st, rssi = Decoder(), None, "absent", None
        for l in part:
            if l.startswith("F "):
                d.feed(bytes.fromhex(l[2:]), now=0)
                age = 0
            elif l.startswith("H "):
                _, st, a, r = l.split()
                age = round(int(a) / 1000, 1) if int(a) >= 0 else None
                rssi = int(r) or None
        ref = d.to_dict(now=age or 0)
        if not (same(got["tyres"], ref["tyres"]) and got["bridge"] == st
                and got["rssi"] == rssi and got["age"] == age):
            bad += 1
    ok = bad == 0 and got["connected"] and got["tyres"]["rr"] ==         {"p": 2.5, "temp": 39, "batt": None, "alarm": False}
    print("%-22s %s" % ("real box, %d points" % len(cuts), "ok" if ok else "FAIL"))
    failed += not ok
    return failed

# Broadcasting sensors (no box): the library's A lines.
TP630 = ("80eaca108a78", "02010613ff000180eaca108a7870820300e60a00005b00")    # 2.3 bar, 27.9 C, 91 %
BR = ("112233445566", "0303a5270308425208ff281d130105a376")                     # 11.6 psi, 19 C, 2.9 V
UNKNOWN = ("aabbccddee02", "050954504d53")                                     # named TPMS, nothing else


def a_line(dev, rssi):
    return "A %s %d %s" % (dev[0].upper(), rssi, dev[1])


def sensor_tests():
    failed = 0
    d = tempfile.mkdtemp()
    sf, m = os.path.join(d, "sensors"), os.path.join(d, "map")

    def check(name, ok, detail=""):
        nonlocal failed
        print("%-22s %s%s" % (name, "ok" if ok else "FAIL", "" if ok else "  " + repr(detail)))
        failed += not ok

    lines = ["H scan -1 0", a_line(TP630, -71), a_line(BR, -66), a_line(UNKNOWN, -80),
             "A 80eaca108a -71 0201", "A zz 1 00"]
    got = run_lua(lines)
    near = {n["id"]: n for n in got.get("near", [])}
    check("near: three sensors", sorted(near) == sorted([TP630[0], BR[0], UNKNOWN[0]]), got.get("near"))
    check("near: loudest first", [n["id"] for n in got.get("near", [])][:1] == [BR[0]], got.get("near"))
    for dev in (TP630, BR):
        brand, ref = decode_adv(bytes.fromhex(dev[1]))
        n = near.get(dev[0], {})
        ok = n.get("brand") == brand and all(n.get(k) == v for k, v in ref.items())
        check("near: " + brand + " as decoder.py", ok, (n, ref))
    got2 = run_lua(["A 4A200000222B -70 0303a52708ff801f1a00921474"])     # upiir's capture, no name
    n2 = got2.get("near", [{}])[0]
    check("near: BR by service, alarm", n2.get("brand") == "BR" and n2.get("alarm") is True
          and n2.get("p") == 0.01 and n2.get("volt") == 3.1 and n2.get("id") == "4a200000222b", n2)
    check("near: unknown kept", near.get(UNKNOWN[0], {}).get("brand") == "?"
          and near[UNKNOWN[0]]["p"] is None, near.get(UNKNOWN[0]))
    check("near: rssi, age, wheel", near[TP630[0]]["rssi"] == -71 and near[TP630[0]]["age"] == 0
          and near[TP630[0]]["wheel"] is None and near[TP630[0]]["slot"] == 1, near[TP630[0]])
    check("nothing learned: box", "src" not in got and got["connected"] is False
          and got["tyres"]["fl"]["p"] is None and got["limits"]["low"] is None, got)

    with open(sf, "w", newline="\n") as f:
        f.write("fl 80EACA108A78 fr - rl - rr 112233445566\n")
    got = run_lua(lines, sensors_file=sf)
    t = got["tyres"]
    check("learned: src sensors", got.get("src") == "sensors" and got["connected"] is True
          and got["age"] == 0, got)
    check("learned: the map", got.get("learned") == {"fl": TP630[0], "fr": None, "rl": None, "rr": BR[0]},
          got.get("learned"))
    check("learned: fl from TP630", t["fl"] == {"p": 2.3, "temp": 27.9, "batt": 91, "alarm": False, "age": 0, "stale": False}, t["fl"])
    check("learned: rr from BR", t["rr"] == {"p": 0.8, "temp": 19, "batt": None, "alarm": False, "estimated": True, "invalid": False, "age": 0, "stale": False, "volt": 2.9}, t["rr"])
    check("learned: fr, rl empty", t["fr"]["p"] is None and t["rl"]["p"] is None, t)
    check("learned: box defaults", got["limits"] == {"low": 1.8, "high": 3.2, "temp": 75}, got["limits"])
    near = {n["id"]: n for n in got.get("near", [])}
    check("learned: wheels on near", near[TP630[0]]["wheel"] == "fl" and near[BR[0]]["wheel"] == "rr"
          and near[UNKNOWN[0]]["wheel"] is None, got.get("near"))
    got = run_lua(["H scan -1 0"], sensors_file=sf)
    check("learned, none heard", got.get("src") == "sensors" and got["connected"] is False
          and got["age"] is None and got["tyres"]["fl"]["p"] is None, got)
    got = run_lua(lines + ["F 55AA9723122A5000"], sensors_file=sf)
    check("box limits win", got["limits"] == {"low": 1.8, "high": 4.2, "temp": 80}, got["limits"])
    with open(m, "w", newline="\n") as f:
        f.write("rr fr rl fl\n")
    got = run_lua(lines, sensors_file=sf, map_file=m)
    check("rotation applies", got["tyres"]["fl"]["p"] == 0.8 and got["tyres"]["rr"]["p"] == 2.3, got["tyres"])
    check("learned follows rotation", got["learned"]["fl"] == BR[0] and got["learned"]["rr"] == TP630[0], got)
    near = {n["id"]: n for n in got["near"]}
    check("near follows rotation", near[TP630[0]]["wheel"] == "rr" and near[BR[0]]["wheel"] == "fl", near)

    timed_lines = [a_line(TP630, -71), a_line(BR, -66)]
    got = run_lua(timed_lines, sensors_file=sf, times=[0, 3600])
    check("retain previous wheel reading", got["connected"] is True and got["age"] == 0
          and got["tyres"]["fl"]["p"] == 2.3 and got["tyres"]["rr"]["p"] == 0.8
          and got["tyres"]["fl"]["stale"] and not got["tyres"]["rr"]["stale"], got)
    got = run_lua(timed_lines + ["H scan -1 0"], sensors_file=sf, times=[0, 1, 3600])
    check("retain readings while disconnected", got["connected"] is False and got["age"] == 3599
          and got["tyres"]["fl"]["p"] == 2.3 and got["tyres"]["rr"]["p"] == 0.8
          and got["tyres"]["fl"]["stale"] and got["tyres"]["rr"]["stale"], got)

    for bad in ("fl 80eaca108a78 fr 80eaca108a78 rl - rr -\n",     # one sensor twice
                "fl 80eaca108a78 fr - rl -\n",                       # a wheel missing
                "fl 80eaca108a7g fr - rl - rr -\n",                  # not hex
                "fl - fr - rl - rr -\n",                             # nothing in it
                "fl 80eaca108a78 fl - rl - rr -\n"):                 # a wheel twice
        with open(sf, "w", newline="\n") as f:
            f.write(bad)
        got = run_lua(lines, sensors_file=sf)
        check("damaged ignored", "src" not in got, (bad, got.get("src")))

    many = ["A %012x -%d 02010613ff00018000000000%02x70820300e60a00005b00" % (0x100000 + i, 50 + i, i)
            for i in range(20)]
    got = run_lua(many)
    check("near: at most 16", len(got.get("near", [])) == 16, len(got.get("near", [])))

    # tpms-cmd.lua /learn writes what the daemon reads
    os.remove(sf)
    os.remove(m)
    ex = ("--sensors", sf)
    code, body = run_cmd(m, "GET /learn?w=fl&id=80EACA108A78 HTTP/1.1", extra=ex)
    check("learn fl", code == 200 and body == "fl 80eaca108a78 fr - rl - rr -"
          and open(sf).read() == body + "\n", (code, body))
    code, body = run_cmd(m, "GET /learn?w=rr&id=112233445566 HTTP/1.1", extra=ex)
    check("learn rr", code == 200 and body == "fl 80eaca108a78 fr - rl - rr 112233445566", body)
    got = run_lua(lines, sensors_file=sf)
    check("daemon reads it", got.get("src") == "sensors" and got["tyres"]["rr"]["p"] == 0.8, got.get("tyres"))
    code, body = run_cmd(m, "GET /learn?w=fr&id=80eaca108a78 HTTP/1.1", extra=ex)
    check("a sensor moves", code == 200 and body == "fl - fr 80eaca108a78 rl - rr 112233445566", body)
    code, body = run_cmd(m, "GET /learn?w=rr&id=- HTTP/1.1", extra=ex)
    check("a wheel freed", code == 200 and body == "fl - fr 80eaca108a78 rl - rr -", body)
    for q in ("/learn?w=xx&id=80eaca108a78", "/learn?w=fl&id=80eaca108a7", "/learn?w=fl&id=80eaca108a7g",
              "/learn?w=fl", "/learn?w=fl&id=-&w=fr", "/learn?clear=2"):
        code, body = run_cmd(m, "GET %s HTTP/1.1" % q, extra=ex)
        check("learn: bad request", code == 400 and open(sf).read() == "fl - fr 80eaca108a78 rl - rr -\n",
              (q, code, body))
    code, body = run_cmd(m, "GET /learn?clear=1 HTTP/1.1", extra=ex)
    check("learn: forget all", code == 200 and body == "fl - fr - rl - rr -", body)
    got = run_lua(lines, sensors_file=sf)
    check("forgotten: box again", "src" not in got, got.get("src"))
    check("map untouched", not os.path.exists(m) or open(m).read() == "rr fr rl fl\n")

    # Learning names the physical wheel even when an old rotation exists.
    # A non-involutive permutation catches using the inverse the wrong way.
    with open(m, "w") as f:
        f.write("fr rr fl rl\n")
    code, _ = run_cmd(m, "GET /learn?w=fl&id=%s HTTP/1.1" % TP630[0], extra=ex)
    got = run_lua(lines, sensors_file=sf, map_file=m)
    check("learn rotated physical wheel", code == 200 and got["learned"]["fl"] == TP630[0]
          and got["tyres"]["fl"]["p"] == 2.3, got)
    code, _ = run_cmd(m, "GET /swap?a=fl&b=rr HTTP/1.1")
    got = run_lua(lines, sensors_file=sf, map_file=m)
    check("rotate learned physical wheel", code == 200 and got["learned"]["rr"] == TP630[0]
          and got["tyres"]["rr"]["p"] == 2.3, got)
    code, _ = run_cmd(m, "GET /learn?w=fl&id=%s HTTP/1.1" % TP630[0], extra=ex)
    got = run_lua(lines, sensors_file=sf, map_file=m)
    check("reassign after rotation", code == 200 and got["learned"]["fl"] == TP630[0]
          and got["learned"]["rr"] is None and got["tyres"]["fl"]["p"] == 2.3, got)
    code, _ = run_cmd(m, "GET /learn?w=fl&id=- HTTP/1.1", extra=ex)
    got = run_lua(lines, sensors_file=sf, map_file=m)
    check("unlearn rotated physical wheel", code == 200 and "src" not in got, got)
    return failed


def receiver_tests():
    """APK-derived synthetic records, not claimed to be a radio capture."""
    failed = 0
    d = tempfile.mkdtemp()
    sf, m = os.path.join(d, "sensors"), os.path.join(d, "map")
    address = "a1b2c3d4e5f6"
    # Company ID is a placeholder; embedded MAC little endian; FL/FR/RR/RL.
    payload = bytes.fromhex("3412f6e5d4c3b2a1 171e0000 18fb0401 19200202 1a210803")
    def adv(p):
        return bytes([len(p) + 1, 0xff]) + p
    data = adv(payload)
    line = "B %s -65 %s" % (address, data.hex())
    def check(name, ok, detail=""):
        nonlocal failed
        print("%-22s %s%s" % (name, "ok" if ok else "FAIL", "" if ok else "  " + repr(detail)))
        failed += not ok

    got = run_lua([line])
    check("70mai discovered, not selected", got["connected"] is False and "src" not in got
          and got["receivers"][0]["id"] == address and "near" not in got, got)
    for query in ("/receiver", "/receiver?id=bad", "/receiver?id=" + address + "&id=" + address):
        code, _ = run_cmd(m, "GET %s HTTP/1.1" % query, extra=("--sensors", sf))
        check("70mai rejects bad selection", code == 400 and not os.path.exists(sf))
    code, body = run_cmd(m, "GET /receiver?id=%s HTTP/1.1" % address.upper(), extra=("--sensors", sf))
    check("70mai selection persisted", code == 200 and body == "70mai " + address
          and open(sf).read() == body + "\n", body)
    got = run_lua([line], sensors_file=sf)
    check("70mai matches reference", got["tyres"] == decode_70mai(data, address)
          and got["src"] == "70mai" and got["receiver"] == address and got["connected"], got)
    check("70mai order, negative temperature", got["tyres"]["rr"]["p"] == 2.5
          and got["tyres"]["fr"]["temp"] == -5 and got["tyres"]["rl"]["p"] is None, got)
    check("70mai low battery not percent", got["tyres"]["fr"]["low_batt"] is True
          and got["tyres"]["fr"]["batt"] is None and got["tyres"]["rr"]["alarm"], got)
    for size in range(24, 28):
        extended = payload + bytes([90, 0x70, 1][:size - 24])
        got = run_lua(["B %s -65 %s" % (address, adv(extended).hex())], sensors_file=sf)
        check("70mai optional receiver fields", got["tyres"] == decode_70mai(adv(extended), address), got)
    for bad in (payload[:23], payload + b"1234", payload[:2] + b"xxxxxx" + payload[8:]):
        got = run_lua(["B %s -65 %s" % (address, adv(bad).hex())], sensors_file=sf)
        check("70mai rejects wrong payload", not got["connected"] and not got["receivers"], got)
    got = run_lua(["B %s -65 1aff00" % address], sensors_file=sf)
    check("70mai rejects truncated AD", not got["connected"], got)
    other = "010203040506"
    got = run_lua([line.replace(address, other)], sensors_file=sf)
    check("70mai rejects wrong MAC", not got["connected"] and not got["receivers"], got)
    other_payload = payload[:2] + bytes.fromhex(other)[::-1] + payload[8:]
    other_line = "B %s -40 %s" % (other, adv(other_payload).hex())
    got = run_lua([other_line], sensors_file=sf)
    check("70mai ignores unselected receiver", not got["connected"] and got["receiver"] == address
          and got["receivers"][0]["id"] == other, got)
    got = run_lua([line, other_line], sensors_file=sf, times=[0, 601])
    check("70mai other receiver cannot refresh selected", not got["connected"] and got["age"] == 601, got)
    got = run_lua([line, "B %s -65 1aff00" % address], sensors_file=sf)
    check("70mai partial frame keeps last result", got["connected"] and got["tyres"]["fl"]["p"] == 2.3, got)
    got = run_lua([line, "H scan -1 0"], sensors_file=sf, times=[0, 601])
    check("70mai retains old readings", not got["connected"] and got["age"] == 601
          and got["tyres"]["fl"]["p"] == 2.3 and not got["receivers"], got)
    got = run_lua(["H scan -1 0"], sensors_file=sf)
    check("70mai selected before wake", not got["connected"] and got["receiver"] == address, got)
    with open(m, "w") as f:
        f.write("rr fr rl fl\n")
    got = run_lua([line, "F 55AA9723122A5000"], sensors_file=sf, map_file=m)
    check("70mai rotates and ignores box limits", got["tyres"]["fl"]["p"] == 2.5
          and got["limits"] == {"low": 1.8, "high": 3.2, "temp": 75}, got)
    code, _ = run_cmd(m, "GET /learn?w=fl&id=%s HTTP/1.1" % TP630[0], extra=("--sensors", sf))
    got = run_lua([line, a_line(TP630, -60)], sensors_file=sf, map_file=m)
    check("70mai switches to learned sensor", code == 200 and got["src"] == "sensors"
          and got["tyres"]["fl"]["p"] == 2.3, got)
    run_cmd(m, "GET /receiver?id=%s HTTP/1.1" % address, extra=("--sensors", sf))
    code, _ = run_cmd(m, "GET /learn?clear=1 HTTP/1.1", extra=("--sensors", sf))
    got = run_lua([line, "H up 0 -60", "F 55AA001117171617"], sensors_file=sf)
    check("70mai switches back to THACO", code == 200 and "src" not in got and got["connected"], got)
    return failed


def main():
    failed = 0
    for name, frames in CASES:
        lines = ["I tpms-bridge 1 ready"]
        lines += ["F " + f.replace(" ", "") for f in frames]
        lines += ["H up 2300 -61"]
        got = run_lua(lines)
        ref = run_ref(frames, 2.3)
        ok = same(got, ref)
        ok = ok and got["bridge"] == "up" and got["rssi"] == -61
        print("%-22s %s" % (name, "ok" if ok else "FAIL"))
        failed += not ok

    # Two frames in one notification, with junk in front.
    got = run_lua(["F 00FF55AA0011171716175" + "5AA77881E1F1D1E", "H up 0 -50"])
    ok = got["tyres"]["rl"]["p"] == 2.2 and got["tyres"]["rr"]["temp"] == 30
    print("%-22s %s" % ("two in one", "ok" if ok else "FAIL"))
    failed += not ok

    # Not connected: bridge still scanning, or no frame yet.
    got = run_lua(["H scan -1 0"])
    ok = got["connected"] is False and got["age"] is None and got["rssi"] is None
    print("%-22s %s" % ("scanning", "ok" if ok else "FAIL"))
    failed += not ok
    got = run_lua(["F 55AA001117171617", "H connect 900 0"])
    ok = got["connected"] is False and got["age"] == 0.9
    print("%-22s %s" % ("link dropped", "ok" if ok else "FAIL"))
    failed += not ok

    failed += real_tests()
    failed += rotation_tests()
    failed += cfg_tests()
    failed += data_tests()
    failed += map_tests()
    failed += last_tests()
    failed += sensor_tests()
    failed += receiver_tests()

    print("FAILED %d" % failed if failed else "all tests passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
