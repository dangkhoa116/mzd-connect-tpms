"""Focus recovery with the unmodified private firmware Multicontroller.

Run with Playwright/Edge; set TPMS_MULTICONTROLLER to the local firmware file.
No firmware is bundled. --source-ref de3371d reproduces the missed retry.
The full GUI simulator suite remains sim_check_frames.py all.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
from urllib.parse import urlsplit

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[2]
HMI = ROOT / "tpms/hmi"
EXPECT = ["cw", "ccw", "selectStart", "select", "goBack", "leftStart", "left",
          "upStart", "up", "rightStart", "right", "downStart", "down"]
KEYS = [(77, "m"), (78, "n"), (13, "Enter"), (8, "Backspace"), (37, "ArrowLeft"),
        (38, "ArrowUp"), (39, "ArrowRight"), (40, "ArrowDown")]
MC_DEFAULT = "C:/work/mazda/work/firmware/rootfs/jci/gui/common/js/Multicontroller.js"
PAGE = """<!doctype html><meta charset="utf-8"><style>body{margin:0;width:800px;height:480px}</style>
<script>
window.ctx='system/HomeScreen';window.actions=[];window.seen=[];
window.framework={getCurrentApp:function(){return ctx.split('/')[0]},
 getCurrCtxtId:function(){return ctx.split('/')[1]},getInputEnabled:function(){return true},
 getAppInstance:function(){return null},common:{beep:function(){},activityDetected:function(){},
 handleControllerEvent:function(){}},localize:{getTimeFormat:function(){return '24hrs'}}};
window.log={addSrcFile:function(){},debug:function(){}};window.guiConfig={debugPanelEnabled:false};
window.TPMS_BASE='/hmi/';window.TPMS_DATA='/data';window.TPMS_NATIVE=false;
window.testFrames=function(){var out={},fs=document.querySelectorAll('iframe'),i,d;
 for(i=0;i<fs.length;i++){d=fs[i].contentDocument;if(d&&d.querySelector('.tpmsHome'))out.home=fs[i];
 if(d&&d.querySelector('.tpmsCp'))out.cp=fs[i]}return out};
document.addEventListener('keydown',function(e){seen.push([e.type,e.simulation,e.which,e.keyCode,e.shiftKey])},true);
document.addEventListener('keyup',function(e){seen.push([e.type,e.simulation,e.which,e.keyCode,e.shiftKey])},true);
</script><link rel="stylesheet" href="/hmi/tpms.css"><script src="/hmi/tpms.js"></script>"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-ref")
    args = ap.parse_args()
    mc = Path(os.environ.get("TPMS_MULTICONTROLLER", MC_DEFAULT))
    if not mc.is_file():
        raise SystemExit("Set TPMS_MULTICONTROLLER to private firmware Multicontroller.js")
    source = (subprocess.check_output(["git", "show", args.source_ref + ":tpms/hmi/tpms.js"], cwd=ROOT)
              if args.source_ref else (HMI / "tpms.js").read_bytes())
    sockets = []; results = []; seq = 0

    def check(name, good, detail=None):
        results.append(bool(good))
        print(("PASS " if good else "FAIL ") + name + (" " + repr(detail) if not good else ""), flush=True)
        assert good, name

    def data(home=True):
        nonlocal seq
        seq += 1
        return dict(connected=True, seq=seq, age=0, cfg=dict(home=home, cp="on", lang="en", notify=False),
                    tyres={k: dict(p=2.2 + (seq % 3)/10, temp=30, age=0) for k in ("fl", "fr", "rl", "rr")})

    def route(r):
        path = urlsplit(r.request.url).path
        if path == "/": return r.fulfill(body=PAGE, content_type="text/html")
        if path == "/hmi/tpms.js": return r.fulfill(body=source, content_type="application/javascript")
        if path == "/cfg.js": return r.fulfill(body="", content_type="application/javascript")
        if path.startswith("/hmi/"):
            p = HMI / path.rsplit("/", 1)[-1]
            if p.is_file(): return r.fulfill(body=p.read_bytes(), content_type="text/css" if p.suffix==".css" else "image/png")
        return r.fulfill(body="", status=404)

    with sync_playwright() as pw:
        browser = pw.chromium.launch(channel="msedge", headless=True)
        page = browser.new_page(viewport=dict(width=800, height=480))
        page.clock.install(time=1000000)
        page.route("http://tpms.test/**", route)
        page.route("http://127.0.0.1:8766/**", lambda r: r.fulfill(body="ok", headers={"Access-Control-Allow-Origin":"*"}))
        page.route_web_socket("ws://127.0.0.1:8766/ws", lambda ws: (sockets.append(ws), ws.send(json.dumps(data()))))
        errors=[]; page.on("pageerror", lambda e: errors.append(str(e)))
        page.goto("http://tpms.test/")
        page.wait_for_timeout(100);page.clock.run_for(1000)
        page.add_script_tag(content=mc.read_text(encoding="utf-8"))
        page.evaluate("window.mc=new Multicontroller(function(n){actions.push(n)})")
        check("both widget frames created", page.evaluate("!!testFrames().home && !!testFrames().cp"))

        def push(home=True):
            sockets[-1].send(json.dumps(data(home)))
            page.wait_for_timeout(30)

        def hold(name):
            page.evaluate("""name=>{window.realFocus=HTMLElement.prototype.focus;
                HTMLElement.prototype.focus=function(){};
                var f=testFrames()[name];f.style.display='block';f.contentWindow.focus()}""", name)
            page.clock.run_for(100)  # deferred return has run, still blocked
            check(name+": failed first return keeps iframe focus", page.evaluate("name=>document.activeElement===testFrames()[name]",name))

        # Deliberately no data, input or second focus event after restoration.
        for name in ("home", "cp"):
            page.evaluate("ctx='carplay/CarPlayUI'");page.clock.run_for(350)
            hold(name)
            page.evaluate("HTMLElement.prototype.focus=realFocus;ctx='system/HomeScreen'")
            page.clock.run_for(350)
            check(name+": watch recovers after CarPlay/Home without data or touch",
                  page.evaluate("name=>document.activeElement!==testFrames()[name]",name))

        for name in ("home", "cp"):
            for event in ("mousedown", "mouseup", "click"):
                hold(name)
                immediate=page.evaluate("""([name,type])=>{HTMLElement.prototype.focus=realFocus;
                  var f=testFrames()[name],d=f.contentDocument,e=d.createEvent('MouseEvents');
                  e.initMouseEvent(type,true,true,f.contentWindow,1,0,0,20,20,false,false,false,false,0,null);
                  d.body.dispatchEvent(e);return {returned:document.activeElement!==f,prevented:e.defaultPrevented}}
                """,[name,event])
                check(name+": "+event+" returns focus synchronously",immediate['returned'],immediate)
                if event=="mousedown":check(name+": mousedown default prevented",immediate['prevented'])
                page.clock.run_for(100)

        # A render returns focus while the frame is still displayed, before
        # the context change hides it. Record the real focus call's ordering.
        for name in ("home","cp"):
            page.evaluate("name=>{ctx=name==='home'?'system/HomeScreen':'carplay/CarPlayUI'}",name)
            push();page.clock.run_for(350);hold(name)
            page.evaluate("""name=>{window.beforeHide=null;window.activeTestFrame=testFrames()[name];
              HTMLElement.prototype.focus=function(){beforeHide=activeTestFrame.style.display;return realFocus.apply(this,arguments)};
              ctx=name==='home'?'carplay/CarPlayUI':'system/HomeScreen'}""",name)
            push();page.clock.run_for(20)
            check(name+": render returns focus before hiding the frame",page.evaluate("beforeHide==='block' && activeTestFrame.style.display==='none'"))
            page.evaluate("HTMLElement.prototype.focus=realFocus;void 0")

        for home in (True,False):
            for fresh in (False,True):
                for name in ("home","cp"):
                    push(home);page.evaluate("ctx='carplay/CarPlayUI'");page.clock.run_for(350)
                    hold(name)
                    # Simulate a frame hidden during a transition retaining focus.
                    page.evaluate("name=>{testFrames()[name].style.display='none';ctx='system/HomeScreen';HTMLElement.prototype.focus=realFocus}",name)
                    if fresh:push(home)
                    page.clock.run_for(350)
                    check("cycle %s home=%s data=%s recovers hidden frame"%(name,home,fresh),
                          page.evaluate("name=>document.activeElement!==testFrames()[name]",name))

        # Keep focus stuck throughout all down/up pairs, including Enter.
        # Dispatch at the frame document: exactly the DOM path of physical keys.
        for name in ("home","cp"):
            hold(name);page.evaluate("actions=[];seen=[]")
            page.evaluate("""([name,keys])=>{var d=testFrames()[name].contentDocument;
              keys.forEach(function(pair){['keydown','keyup'].forEach(function(type){
                var e=d.createEvent('Events');e.initEvent(type,true,true);e.which=pair[0];e.keyCode=pair[0];e.shiftKey=true;d.dispatchEvent(e)
              })})}""",[name,KEYS])
            check(name+": stock commander actions exactly once",page.evaluate("actions")==EXPECT,page.evaluate("actions"))
            seen=page.evaluate("seen")
            check(name+": both key halves preserve simulation/codes/shift",len(seen)==16 and all(e[1] is True and e[2]==e[3] and e[4] is True for e in seen),seen)
            check(name+": stock commander releases every held key",not page.evaluate("mc._btnHeld"))
            page.evaluate("actions=[];seen=[]")
            for code,key in KEYS:page.keyboard.press(key)
            check(name+": focused-frame keyboard down/up reaches stock commander once",page.evaluate("actions")==EXPECT,page.evaluate("actions"))
            check(name+": real keyboard leaves no held key",not page.evaluate("mc._btnHeld"))
            page.evaluate("HTMLElement.prototype.focus=realFocus;void 0");page.clock.run_for(350)

        # A retry must not take focus from the HMI or another add-on.
        push();page.evaluate("ctx='system/HomeScreen'");page.clock.run_for(350)
        page.evaluate("var other=document.createElement('iframe');other.id='other-addon';document.body.appendChild(other);other.contentWindow.focus()")
        page.clock.run_for(2000);push();page.clock.run_for(350)
        check("another add-on retains focus through watch and render",page.evaluate("document.activeElement.id==='other-addon'"))
        page.evaluate("document.activeElement.blur();document.body.setAttribute('tabindex','-1');document.body.focus()")
        page.clock.run_for(350)
        page.evaluate("window.changes=[];window.observer=new MutationObserver(function(a){changes=changes.concat(a)});observer.observe(document.body,{subtree:true,attributes:true,childList:true,characterData:true});window.spanCount=document.querySelectorAll('span').length")
        for _ in range(10):push();page.clock.run_for(350)
        check("ordinary data/watch changes do not write parent DOM",page.evaluate("changes.length===0"),page.evaluate("changes.length"))
        check("focus holder span count stays fixed",page.evaluate("document.querySelectorAll('span').length===spanCount"))
        page.evaluate("observer.disconnect()")
        for _ in range(12):
            hold('home');page.evaluate("HTMLElement.prototype.focus=realFocus;void 0");page.clock.run_for(350)
        check("repeated focus recovery reuses the same holder span",page.evaluate("document.querySelectorAll('span').length===spanCount"))
        check("no browser errors",not errors,errors)
        browser.close()
    print("%d/%d passed"%(sum(results),len(results)))


if __name__=="__main__":main()
