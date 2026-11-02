r"""The home widget and the CarPlay box, each in a frame of their own (1.0.2).

Drives the HMI simulator (fake_mmui.py from mzd-connect-tpms-research, on
127.0.0.1:8800) in headless Edge. This repo's tpms/hmi is served in place of
whatever that simulator has (context.route), the frames' own request for
tpms.css included. "page" then runs the simulator's own check_tpms_home and
check_tpms_carplay with window.TPMS_FRAME = false: the in-page fallback.

    set TPMS_SIM=...\mzd-connect-tpms-research\sim
    python tpms/hmi/sim_check_frames.py [frames|keys|context|native|page|all]

The simulator is Chromium: Opera 12 is the leak harness's job (VALIDATION-OPERA-FRAMES-1.0.2.md).
"""
import json
import mimetypes
import os
import subprocess
import sys
import urllib.request

HMI = os.path.dirname(os.path.abspath(__file__))
SIM = os.environ.get("TPMS_SIM") or os.path.join(HMI, "..", "..", "..", "mzd-connect-tpms-research", "sim")
sys.path.insert(0, SIM)
from playwright.sync_api import sync_playwright  # noqa: E402
from check_tpms_alerts import URL, post, open_tpms  # noqa: E402

OUT = os.environ.get("TPMS_SHOTS", os.path.join(SIM, "out"))
DATA = "http://127.0.0.1:8800/tmp/tpms/data.json"
ALL_OK = "55 AA 00 11 16 16 16 16"
FL_LOW = "55 AA 00 11 0E 16 16 16"
FAILED = []


def check(name, ok, detail=""):
    print("%-58s %s%s" % (name, "ok" if ok else "FAIL", ("  " + repr(detail)[:300]) if not ok else ""))
    if not ok:
        FAILED.append(name)


def cfg():
    return json.load(urllib.request.urlopen(DATA, timeout=5)).get("cfg", {})


def ours(route):
    name = route.request.url.split("/data_persist/tpms/hmi/", 1)[1].split("?")[0]
    path = os.path.join(HMI, name.replace("/", os.sep))
    if not os.path.isfile(path):
        return route.fulfill(status=404, body="")
    with open(path, "rb") as f:
        route.fulfill(status=200, body=f.read(),
                      headers={"Content-Type": mimetypes.guess_type(path)[0] or "application/octet-stream"})


def go(page, uia, ctxt, wait=2000):
    post("goto", {"uia": uia, "ctxt": ctxt})
    page.wait_for_timeout(wait)


# what each frame holds, where it is, and what the HMI page has under a point
FRAMES = """() => {
    const out = {};
    for (const f of document.querySelectorAll('iframe')) {
        const d = f.contentDocument; if (!d) continue;
        const w = d.querySelector('.tpmsHome') ? 'home' : d.querySelector('.tpmsCp') ? 'cp' : null;
        if (!w) continue;
        const r = f.getBoundingClientRect(), b = d.querySelector(w === 'home' ? '.tpmsHome' : '.tpmsCp');
        const br = b.getBoundingClientRect();
        out[w] = {shown: getComputedStyle(f).display !== 'none', x: Math.round(r.left), y: Math.round(r.top),
                  w: Math.round(r.width), h: Math.round(r.height),
                  bx: Math.round(r.left + br.left), by: Math.round(r.top + br.top), bw: Math.round(br.width), bh: Math.round(br.height),
                  cls: b.className, styled: getComputedStyle(b).position === 'absolute',
                  vals: Array.from(d.querySelectorAll(w === 'home' ? '.tpmsHomeVal' : '.tpmsCpVal')).map(e => e.textContent.trim()),
                  bad: d.querySelectorAll('.tpmsBad').length,
                  overlay: !!(f.contentWindow.__vmhud && f.contentWindow.__vmhud.frame === 'tpms'),
                  nodes: d.getElementsByTagName('*').length};
    }
    out.inPage = !!document.querySelector('body > .tpmsHome, body > .tpmsCp');
    return out;
}"""


def frames(page):
    return page.evaluate(FRAMES)


def under(page, x, y):
    return page.evaluate("([x, y]) => { const e = document.elementFromPoint(x, y); return e ? e.tagName + '.' + e.className : null; }", [x, y])


def drag(page, x0, y0, x1, y1):
    page.mouse.move(x0, y0)
    page.mouse.down()
    for i in range(1, 11):
        page.mouse.move(x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10)
    page.mouse.up()
    page.wait_for_timeout(300)


def open_app(page):
    try:
        open_tpms(page)
    except Exception:
        page.screenshot(path=os.path.join(OUT, "fail-open.png"))
        print("open_tpms failed; under (TPMS):", page.evaluate("""() => {
            const els = Array.from(document.querySelectorAll('*')).filter(e => e.children.length === 0 && /\\(TPMS\\)$/.test((e.textContent || '').trim()));
            if (!els.length) return 'no entry';
            const r = els[els.length - 1].getBoundingClientRect(), u = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
            return [r.left, r.top, u && (u.tagName + '.' + u.className + '#' + u.id), framework.getCurrentApp() + '/' + framework.getCurrCtxtId()]; }"""))
        raise


def settings(page):
    page.click(".tpmsSet")
    page.wait_for_selector(".tpmsPanel.tpmsShow", timeout=5000)
    page.wait_for_timeout(400)


def seg(page, text):
    page.locator(".tpmsPCp", has_text=text).click()
    page.wait_for_timeout(600)


def run_frames(page, errors):
    post("tpms", {"frame": ALL_OK})
    # ---- Home
    go(page, "system", "HomeScreen", 3500)
    f = frames(page)
    h = f.get("home") or {}
    check("two frames made, nothing of the widgets in the HMI page", "home" in f and "cp" in f and not f["inPage"], f)
    check("home: frame shown on Home", h.get("shown"), h)
    check("home: the frame where the widget was (16,66), 220 wide", (h.get("x"), h.get("y"), h.get("w")) == (16, 66, 220), h)
    check("home: tpms.css reached the frame (widget styled)", h.get("styled"), h)
    check("home: the widget fills its frame exactly",
          (h.get("bx"), h.get("by"), h.get("bw"), h.get("bh")) == (16, 66, 220, h.get("h")) and h.get("h", 0) > 80, h)
    check("home: four pressures", len(h.get("vals", [])) == 4 and all(v.startswith("2.2") for v in h["vals"]), h.get("vals"))
    check("home: the old overlay told it is loaded in the frame", h.get("overlay"), h)
    page.screenshot(path=os.path.join(OUT, "f1-home.png"))
    x1, y1 = 16 + 220 + 4, 66 + 20
    check("home: a touch just right of it reaches the HMI", not (under(page, x1, y1) or "").startswith("IFRAME"), under(page, x1, y1))
    y2 = 66 + (h.get("h") or 0) + 4
    check("home: a touch just under it reaches the HMI", not (under(page, 60, y2) or "").startswith("IFRAME"), under(page, 60, y2))
    check("home: a touch on it is the frame's", (under(page, 100, 100) or "").startswith("IFRAME"), under(page, 100, 100))
    post("tpms", {"frame": FL_LOW})
    page.wait_for_timeout(3500)
    h = frames(page).get("home") or {}
    check("home: a new reading drawn in the frame (FL 1.4, in red)",
          h.get("vals", ["?"])[0].startswith("1.4") and h.get("bad") == 1, h)
    post("tpms", {"frame": ALL_OK})
    page.wait_for_timeout(3000)
    # its button opens the tyre screen
    btn = page.evaluate("""() => { for (const f of document.querySelectorAll('iframe')) {
        const b = f.contentDocument && f.contentDocument.querySelector('.tpmsHomeBtn'); if (!b) continue;
        const r = f.getBoundingClientRect(), q = b.getBoundingClientRect();
        return {x: r.left + q.left + q.width / 2, y: r.top + q.top + q.height / 2}; } return null; }""")
    page.mouse.move(btn["x"], btn["y"]); page.mouse.down(); page.mouse.up()
    page.wait_for_timeout(1500)
    check("home: its button opens the tyre screen", page.evaluate("() => !!document.querySelector('.tpmsView.tpmsShow')"))
    check("home: frame hidden once the tyre screen is up", not (frames(page).get("home") or {}).get("shown"), frames(page).get("home"))
    page.screenshot(path=os.path.join(OUT, "f2-opened.png"))
    page.keyboard.press("Backspace")
    page.wait_for_timeout(1200)

    # ---- CarPlay
    go(page, "carplay", "CarPlayUI", 2500)
    c = frames(page).get("cp") or {}
    check("cp: frame shown on CarPlay", c.get("shown"), c)
    check("cp: frame = box + 10 px all round, box at its spot (632,70)",
          (c.get("x"), c.get("y"), c.get("w"), c.get("h"), c.get("bx"), c.get("by"), c.get("bw"), c.get("bh")) ==
          (622, 60, 184, 116, 632, 70, 164, 96), c)
    check("cp: four pressures", c.get("vals") and all(v.startswith("2.2") for v in c["vals"]), c.get("vals"))
    check("cp: on top of the HMI there", (under(page, 632 + 82, 70 + 48) or "").startswith("IFRAME"), under(page, 714, 118))
    check("cp: a touch 12 px left of it reaches the HMI", not (under(page, 632 - 12, 100) or "").startswith("IFRAME"), under(page, 620, 100))
    post("tpms", {"frame": FL_LOW})
    page.wait_for_timeout(3500)
    c = frames(page).get("cp") or {}
    check("cp: a low tyre frames the box red", "tpmsCpAlarm" in c.get("cls", "") and c.get("bad") == 1, c)
    page.screenshot(path=os.path.join(OUT, "f3-carplay-alarm.png"))
    post("tpms", {"frame": ALL_OK})
    page.wait_for_timeout(3000)
    go(page, "system", "HomeScreen", 2000)
    check("cp: frame hidden off CarPlay", not (frames(page).get("cp") or {}).get("shown"), frames(page).get("cp"))

    # ---- Move: dragged by a press in the frame, a tap on the layer, Done / Cancel
    open_app(page)
    settings(page)
    seg(page, "Always")
    seg(page, "Move")
    c = frames(page).get("cp") or {}
    check("move: box shown over the layer at its spot", c.get("shown") and (c.get("bx"), c.get("by")) == (632, 70), c)
    drag(page, 632 + 82, 70 + 48, 100, 400)
    c = frames(page).get("cp") or {}
    check("move: a drag from inside the frame carries it (18,352)", (c.get("bx"), c.get("by")) == (18, 352), c)
    check("move: the frame moved with it", (c.get("x"), c.get("y")) == (8, 342), c)
    page.screenshot(path=os.path.join(OUT, "f4-move.png"))
    page.locator(".tpmsCpBtn", has_text="Done").click()
    page.wait_for_timeout(900)
    check("move: Done saves the spot", (cfg().get("cpx"), cfg().get("cpy")) == (18, 352), cfg())
    seg(page, "Move")
    page.mouse.click(400, 100)
    page.wait_for_timeout(300)
    c = frames(page).get("cp") or {}
    check("move: a tap on the layer places it (318,52)", (c.get("bx"), c.get("by")) == (318, 52), c)
    # a drag that ends outside the frame, starting inside: released, not stuck
    drag(page, 318 + 82, 52 + 48, 700, 300)
    c1 = frames(page).get("cp") or {}
    page.mouse.move(200, 200)
    page.wait_for_timeout(200)
    c2 = frames(page).get("cp") or {}
    check("move: let go outside the frame: it stops following", (c1.get("bx"), c1.get("by")) == (c2.get("bx"), c2.get("by")), (c1, c2))
    page.locator(".tpmsCpBtn", has_text="Cancel").click()
    page.wait_for_timeout(700)
    check("move: Cancel keeps the saved spot", (cfg().get("cpx"), cfg().get("cpy")) == (18, 352), cfg())
    page.click(".tpmsPClose")
    go(page, "carplay", "CarPlayUI", 2500)
    c = frames(page).get("cp") or {}
    check("cp: at the moved spot on CarPlay", (c.get("bx"), c.get("by"), c.get("x"), c.get("y")) == (18, 352, 8, 342), c)
    page.screenshot(path=os.path.join(OUT, "f5-moved.png"))
    # put the spot back for the other checks
    open_app(page)
    settings(page)
    seg(page, "Move")
    drag(page, 18 + 82, 352 + 48, 632 + 82, 70 + 48)
    page.locator(".tpmsCpBtn", has_text="Done").click()
    page.wait_for_timeout(800)
    page.click(".tpmsPClose")
    check("move: back to (632,70)", (cfg().get("cpx"), cfg().get("cpy")) == (632, 70), cfg())

    # ---- the home switch off: the frame stays hidden on Home
    open_app(page)
    settings(page)
    page.locator(".tpmsPRow_home .tpmsPSegOff").dispatch_event("click")
    page.wait_for_timeout(600)
    page.click(".tpmsPClose")
    go(page, "system", "HomeScreen", 2500)
    check("home switched off: no frame shown on Home", not (frames(page).get("home") or {}).get("shown"), frames(page).get("home"))
    open_app(page)
    settings(page)
    page.locator(".tpmsPRow_home .tpmsPSeg").first.dispatch_event("click")
    page.wait_for_timeout(600)
    page.click(".tpmsPClose")
    go(page, "system", "HomeScreen", 2500)
    check("home switched on again: frame back", (frames(page).get("home") or {}).get("shown"), frames(page).get("home"))
    check("hmi.log: frames made", any(l.startswith("frame home on") for l in hmilog()) and any(l.startswith("frame cp on") for l in hmilog()), hmilog()[-10:])
    # no WebSocket here: the polls, by XHR (no <script> polls since 1.0.3)
    check("hmi.log: polled by XHR", any(l.startswith("feed xhr-http ok") for l in hmilog()), hmilog()[-10:])
    check("no data <script> anywhere", page.evaluate(
        "() => !Array.from(document.scripts).some(s => /data\\.js/.test(s.src)) && "
        "Array.from(document.querySelectorAll('iframe')).length === 2"))


# The knob after a press in one of our frames (1.0.4): its keys still reach
# the HMI's page, once. Counted on the HMI's window before anything else
# (tpms.js's keys() included), read as Multicontroller.js reads them.
KEYS = """window.__keys = []; function __hk(e) { window.__keys.push(e.type + ':' + (e.simulation ? e.which : e.keyCode)); }
window.addEventListener('keydown', __hk, true); window.addEventListener('keyup', __hk, true);"""


def run_keys(page, errors):
    keys = lambda: page.evaluate("window.__keys.splice(0)")
    focus = lambda: page.evaluate("document.activeElement ? document.activeElement.tagName : null")
    post("tpms", {"frame": ALL_OK})
    go(page, "system", "HomeScreen", 3500)
    keys()
    page.keyboard.press("ArrowDown")
    check("keys: the knob reaches the HMI on Home", keys() == ["keydown:40", "keyup:40"])
    # the Home widget's button: the tyre screen, the knob straight after
    btn = page.evaluate("""() => { for (const f of document.querySelectorAll('iframe')) {
        const b = f.contentDocument && f.contentDocument.querySelector('.tpmsHomeBtn'); if (!b) continue;
        const r = f.getBoundingClientRect(), q = b.getBoundingClientRect();
        return {x: r.left + q.left + q.width / 2, y: r.top + q.top + q.height / 2}; } return null; }""")
    page.mouse.move(btn["x"], btn["y"]); page.mouse.down(); page.mouse.up()
    page.wait_for_timeout(1500)
    check("keys: the widget's button opened the tyre screen", page.evaluate("() => !!document.querySelector('.tpmsView.tpmsShow')"))
    check("keys: ...and the focus is the HMI's again, not the frame's", focus() == "BODY", focus())
    keys()
    page.keyboard.press("ArrowDown")
    k = keys()
    check("keys: ...the knob reaches the HMI, once", k == ["keydown:40", "keyup:40"], k)
    page.keyboard.press("Backspace")
    page.wait_for_timeout(1200)
    # the CarPlay box moved by a drag in its frame, then the knob
    open_app(page)
    settings(page)
    seg(page, "Always")
    seg(page, "Move")
    drag(page, 632 + 82, 70 + 48, 500, 200)
    page.wait_for_timeout(200)
    check("keys: after a drag in the CarPlay box's frame, the focus is the HMI's", focus() == "BODY", focus())
    keys()
    page.keyboard.press("ArrowDown")
    k = keys()
    check("keys: ...the knob reaches the HMI, once", k == ["keydown:40", "keyup:40"], k)
    page.keyboard.press("Backspace")                   # leaves Move like Cancel
    page.wait_for_timeout(700)
    check("keys: ...and Back on the knob still leaves Move", not page.evaluate(
        "() => getComputedStyle(document.querySelector('.tpmsCpEdit')).display !== 'none'"))
    page.click(".tpmsPClose")
    go(page, "system", "HomeScreen", 2500)
    homefr = "Array.from(document.querySelectorAll('iframe')).find(f => f.contentDocument && f.contentDocument.querySelector('.tpmsHome'))"
    # the focus given to the frame: straight back
    page.evaluate("() => { %s.contentWindow.focus(); }" % homefr)
    page.wait_for_timeout(100)
    check("keys: focus given to the home frame comes back to the HMI's body", focus() == "BODY", focus())
    keys()
    page.keyboard.press("Enter")
    k = keys()
    check("keys: ...then the knob reaches the HMI, once", k == ["keydown:13", "keyup:13"], k)
    # the focus kept in the frame (giving it back does nothing): its keys handed on
    page.evaluate("() => { window.__realFocus = HTMLElement.prototype.focus; HTMLElement.prototype.focus = function () {}; %s.contentWindow.focus(); }" % homefr)
    page.wait_for_timeout(100)
    stuck = focus()
    keys()
    page.keyboard.press("ArrowUp")
    k = keys()
    check("keys: focus stuck in the frame: handed on to the HMI, once", stuck == "IFRAME" and k == ["keydown:38", "keyup:38"], [stuck, k])
    page.evaluate("() => { HTMLElement.prototype.focus = window.__realFocus; }")
    page.keyboard.press("ArrowDown")
    page.wait_for_timeout(100)
    k = keys()
    check("keys: the next key in the frame handed on once and the focus back", k == ["keydown:40", "keyup:40"] and focus() == "BODY", [k, focus()])
    page.keyboard.press("ArrowDown")
    k = keys()
    check("keys: then keys go to the HMI itself, once", k == ["keydown:40", "keyup:40"], k)


def hmilog():
    try:
        return post("tpms", {"hmilog": True}).get("log", [])
    except Exception:
        return []


def run_native_keys(page, errors):
    """The actual stock button bar immediately after opening from the frame."""
    from check_tpms_settings import bar
    post("tpms", {"frame": ALL_OK})
    go(page, "system", "HomeScreen", 3500)
    button = page.evaluate("""() => { for (const f of document.querySelectorAll('iframe')) {
        const b=f.contentDocument && f.contentDocument.querySelector('.tpmsHomeBtn'); if (!b) continue;
        const r=f.getBoundingClientRect(),q=b.getBoundingClientRect();
        return {x:r.left+q.left+q.width/2,y:r.top+q.top+q.height/2}; } }""")
    page.mouse.click(button["x"], button["y"])
    page.wait_for_selector(".tpmsUmp .Ump3Ctrl", timeout=6000)
    page.wait_for_timeout(800)
    check("native keys: Home frame button opens tyre screen", page.evaluate("!!document.querySelector('.tpmsView.tpmsShow')"))
    check("native keys: focus belongs to HMI after opening", page.evaluate("document.activeElement.tagName === 'BODY'"))
    page.keyboard.press("Enter")
    page.wait_for_timeout(800)
    check("native keys: immediate knob press opens stock Ump3 bar", bar(page)[0] is True, bar(page))
    page.evaluate("window.__keys=[]")
    page.keyboard.press("m"); page.keyboard.press("n")
    check("native keys: rotation down/up reaches HMI once", page.evaluate("window.__keys") == ["keydown:77","keyup:77","keydown:78","keyup:78"])
    page.screenshot(path=os.path.join(OUT, "native-knob-after-home.png"))
    page.keyboard.press("Backspace")
    page.wait_for_timeout(800)
    check("native keys: Back retracts stock bar", bar(page)[0] is False, bar(page))
    page.keyboard.press("Backspace")
    page.wait_for_timeout(1000)
    check("native keys: next Back closes tyre screen", page.evaluate("!document.querySelector('.tpmsView.tpmsShow')"))


def session(p, init, body):
    errors = []
    b = p.chromium.launch(channel="msedge", headless=True)
    ctx = b.new_context(viewport={"width": 800, "height": 480})
    ctx.route("**/data_persist/tpms/hmi/**", ours)
    page = ctx.new_page()
    # the simulator also loads the overlay HUD, whose widget covers the Applications list
    page.add_init_script("window.TPMS_NATIVE = false; if (window.top === window) window.__vmhud = {loaded: true, sim: 1};" + init)
    page.on("pageerror", lambda e: errors.append("pageerror: %s" % e))
    page.goto(URL)
    page.wait_for_timeout(30000)
    v = page.evaluate("() => { for (const s of document.scripts) if (/tpms\\.js/.test(s.src)) return s.src; return null; }")
    print("tpms.js:", v)
    body(page, errors)
    b.close()
    return errors


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else "all"
    os.makedirs(OUT, exist_ok=True)
    if what in ("context", "all"):
        subprocess.run([sys.executable, os.path.join(HMI, "test_focus_context.py")], check=True)
    if what == "context":
        return 0
    post("tpms", {"reset": True})
    with sync_playwright() as p:
        if what in ("frames", "all"):
            errs = session(p, "", run_frames)
            check("frames: no page errors", not errs, errs[:5])
        if what in ("keys", "all"):
            errs = session(p, "if (window.top === window) {" + KEYS + "}", run_keys)
            check("keys: no page errors", not errs, errs[:5])
        if what in ("native", "all"):
            errs = session(p, "window.TPMS_NATIVE = true; if (window.top === window) {" + KEYS + "}", run_native_keys)
            check("native keys: no page errors", not errs, errs[:5])
        if what in ("page", "all"):
            import check_tpms_carplay as cc
            import check_tpms_home as ch
            for mod in (cc, ch):
                mod.FAILED = 0
                mod.OUT = OUT
                errs = session(p, "window.TPMS_FRAME = false;",
                               (lambda page, e: cc.run(page, e)) if mod is cc else (lambda page, e: ch.run(page)))
                check("page path: %s" % mod.__name__, mod.FAILED == 0 and not errs, (mod.FAILED, errs[:3]))
    post("tpms", {"reset": True})
    print("FAILED %d: %s" % (len(FAILED), ", ".join(FAILED)) if FAILED else "all frame checks passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    raise SystemExit(main())
