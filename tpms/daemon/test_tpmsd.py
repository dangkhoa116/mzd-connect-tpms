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
from decoder import Decoder, frame  # noqa: E402

SCRIPT = os.path.join(HERE, "tpmsd.lua")
CMD = os.path.join(HERE, "tpms-cmd.lua")


def run_lua(lines, map_file=None, cfg_file=None, last_file=None):
    """tpmsd.lua --once <file> -> parsed JSON."""
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, newline="\n") as f:
        f.write("\n".join(lines) + "\n")
        path = f.name
    try:
        rt = lua51.LuaRuntime()
        out = []
        rt.globals().print = lambda *a: out.append(" ".join(str(x) for x in a))
        args = ["--once", path.replace("\\", "/")]
        args += ["--map", (map_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-map")).replace("\\", "/")]
        args += ["--cfg", (cfg_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-cfg")).replace("\\", "/")]
        args += ["--last", (last_file or os.path.join(tempfile.gettempdir(), "no-such-tpms-last")).replace("\\", "/")]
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

    print("FAILED %d" % failed if failed else "all tests passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
