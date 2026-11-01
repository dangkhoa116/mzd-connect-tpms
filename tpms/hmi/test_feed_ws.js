/* The data feed: the WebSocket first, the polls behind it.
 * Run: node tpms/hmi/test_feed_ws.js
 *
 * tpms.js's whole data block (from "---- data" to the screen watcher) runs in
 * a vm with a fake clock, a fake WebSocket, a fake XMLHttpRequest and fake
 * <script> tags, so every case is exact and takes no real time: the socket
 * bringing news (no poll, no <script>), closing, going quiet, stuck
 * connecting, an XHR that never answers, no WebSocket at all, and a late
 * <script> after its poll gave up. */
'use strict';
const fs = require('fs');
const vm = require('vm');

const src = fs.readFileSync(__dirname + '/tpms.js', 'utf8');
const a = src.indexOf('    // ------------------------------------------------------------ data\n');
const b = src.indexOf('    // Close the tyre screen as soon as the HMI leaves');
if (a < 0 || b < a) { throw new Error('data block markers not found in tpms.js'); }
const BLOCK = src.slice(a, b) + '\n;this.__api = { tick: tick, poll: poll, wsTick: wsTick, wsUsable: wsUsable, ws: ws, feed: feed };';

let failed = 0;
function check(name, ok, info) {
    console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok || info === undefined ? '' : '  ' + JSON.stringify(info)));
    if (!ok) { failed++; }
}

function rig(opts) {
    opts = opts || {};
    const clock = { now: 1000000, timers: [], id: 0 };
    function addTimer(fn, ms, every) { const t = { id: ++clock.id, at: clock.now + ms, fn, every }; clock.timers.push(t); return t.id; }
    function clearTimer(id) { clock.timers = clock.timers.filter(t => t.id !== id); }
    function advance(ms) {
        const end = clock.now + ms;
        for (;;) {
            clock.timers.sort((x, y) => x.at - y.at || x.id - y.id);
            const t = clock.timers[0];
            if (!t || t.at > end) { break; }
            clock.now = t.at;
            if (t.every) { t.at += t.every; } else { clock.timers.shift(); }
            t.fn();
        }
        clock.now = end;
    }
    function FakeDate() { return { getTime: () => clock.now }; }
    const log = [], sockets = [], xhrs = [], scripts = [];
    let seq = 0;
    const sample = () => ({ connected: true, seq: ++seq, age: 0.5, tyres: { fl: { p: 2.4 } } });

    function WebSocket(url) {
        if (opts.wsThrows) { throw new Error('no'); }
        this.url = url; this.readyState = 0; this.closed = false;
        sockets.push(this);
    }
    WebSocket.prototype.close = function () { this.closed = true; this.readyState = 3; };
    const ws = {
        open(s) { s.readyState = 1; if (s.onopen) { s.onopen({}); } },
        send(s, d) { if (s.onmessage) { s.onmessage({ data: JSON.stringify(d || sample()) }); } },
        drop(s) { s.readyState = 3; if (s.onclose) { s.onclose({}); } }
    };

    function XMLHttpRequest() { this.readyState = 0; this.aborted = false; this.sent = false; xhrs.push(this); }
    XMLHttpRequest.prototype.open = function (m, url) { this.url = url; this.readyState = 1; };
    XMLHttpRequest.prototype.send = function () { this.sent = true; };
    XMLHttpRequest.prototype.abort = function () { this.aborted = true; this.readyState = 4; };
    const xhr = {
        reply(x, d) { x.readyState = 4; x.status = 200; x.responseText = JSON.stringify(d || sample()); if (x.onreadystatechange) { x.onreadystatechange(); } },
        open() { return xhrs.filter(x => x.sent && !x.aborted && x.readyState !== 4).length; }
    };

    const head = {
        appendChild(s) { s.parentNode = head; scripts.push(s); },
        removeChild(s) { s.parentNode = null; }
    };
    const document = {
        createElement() { return { parentNode: null }; },
        getElementsByTagName() { return [head]; }
    };
    function Image() {}
    Object.defineProperty(Image.prototype, 'src', {
        set(v) { const m = /log\?m=([^&]*)/.exec(v); if (m) { log.push(decodeURIComponent(m[1])); } }
    });

    const ctx = {
        Date: FakeDate, JSON, Math, String, Object, Array, encodeURIComponent,
        setTimeout: (fn, ms) => addTimer(fn, ms), clearTimeout: clearTimer,
        setInterval: (fn, ms) => addTimer(fn, ms, ms), clearInterval: clearTimer,
        XMLHttpRequest, document, Image,
        DATA: '../../tmp/tpms/data.json', CMD: 'http://127.0.0.1:8766/', POLL_MS: 2000,
        state: { data: null, seq: null, seqAt: 0, fails: 0, open: true, rotating: false, panel: null, probs: [], feed: '' },
        nat: { layer: null }, CP: 'off', CP_CTX: {}, where: () => 'system/Applications', homeWanted: () => false,
        fresh: d => !!(d && d.connected), keepLive() {}, adoptCfg() {}, rotationRead() {},
        renders: 0
    };
    ctx.render = () => { ctx.renders++; };
    if (!opts.noWebSocket) { ctx.WebSocket = WebSocket; }
    if (opts.feeds) { ctx.TPMS_FEEDS = opts.feeds; }
    if (opts.wsOff) { ctx.TPMS_WS = false; }
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(BLOCK, ctx);
    const api = ctx.__api;
    // tpms.js's start(): the socket first if there is one, else a poll now
    function start() {
        if (api.wsUsable()) { api.wsTick(clock.now); } else { api.poll(); }
        addTimer(api.tick, 2000, 2000);
    }
    const dataReqs = () => xhrs.filter(x => /data/.test(x.url)).length + scripts.length;
    // time going by with every data XHR answered as it goes out
    function served(ms) {
        for (let t = 0; t < ms; t += 100) {
            advance(100);
            xhrs.forEach(x => { if (/data/.test(x.url) && x.sent && !x.aborted && x.readyState !== 4) { xhr.reply(x); } });
        }
    }
    return { clock, advance, served, ctx, api, start, sockets, ws, xhrs, xhr, scripts, log, dataReqs, sample };
}

// 1. the socket brings news: nothing is polled, no <script> in ten minutes
{
    const r = rig();
    r.start();
    check('the socket is opened at start, to tpms-cmd.lua /ws',
          r.sockets.length === 1 && r.sockets[0].url === 'ws://127.0.0.1:8766/ws', r.sockets.map(s => s.url));
    r.advance(300); r.ws.open(r.sockets[0]);
    for (let i = 0; i < 600; i++) { r.ws.send(r.sockets[0]); r.advance(1000); }
    check('ten minutes over the socket: no <script> at all', r.scripts.length === 0, r.scripts.length);
    check('...and no data request of any kind', r.dataReqs() === 0, r.dataReqs());
    check('...the data was taken', r.ctx.state.seq === 600 && r.ctx.state.data.connected === true, r.ctx.state.seq);
    check('...Settings says ws', r.ctx.state.feed === 'ws', r.ctx.state.feed);
    check('...and /log was told once', r.log.filter(l => l === 'feed ws ok').length === 1, r.log);
    check('...drawn about every 2 s, not every frame', r.ctx.renders > 250 && r.ctx.renders < 320, r.ctx.renders);
    const before = r.ctx.renders;
    r.ws.send(r.sockets[0], { connected: false, seq: 9999 }); r.advance(10);
    check('...but a change is drawn at once', r.ctx.renders === before + 1, r.ctx.renders - before);
}

// 2. the socket closes: the polls are back within a tick, then it reconnects
{
    const r = rig();
    r.start(); r.advance(100); r.ws.open(r.sockets[0]);
    for (let i = 0; i < 10; i++) { r.ws.send(r.sockets[0]); r.advance(1000); }
    const s0 = r.sockets[0];
    r.ws.drop(s0);
    const t0 = r.clock.now;
    let firstPoll = -1;
    for (let i = 0; i < 60 && firstPoll < 0; i++) { r.advance(100); if (r.dataReqs() > 0) { firstPoll = r.clock.now - t0; } }
    check('closed: a poll within 2.5 s', firstPoll >= 0 && firstPoll <= 2500, firstPoll);
    check('...its handlers taken off', s0.onmessage === null && s0.onclose === null && s0.onerror === null);
    check('...said once in /log', r.log.filter(l => /^feed ws closed/.test(l)).length === 1, r.log);
    r.advance(6000);
    check('...and a new socket after ~5 s', r.sockets.length === 2, r.sockets.length);
    r.ws.open(r.sockets[1]);
    const n = r.dataReqs();
    for (let i = 0; i < 30; i++) { r.ws.send(r.sockets[1]); r.advance(1000); }
    check('...which brings news: the polls stop again', r.dataReqs() - n <= 1, r.dataReqs() - n);
}

// 3. open but quiet: the polls run beside it until it speaks again
{
    const r = rig();
    r.start(); r.advance(100); r.ws.open(r.sockets[0]);
    for (let i = 0; i < 5; i++) { r.ws.send(r.sockets[0]); r.advance(1000); }
    const n0 = r.dataReqs();
    r.advance(12000);                                  // no frame for 12 s
    check('quiet for more than 5 s: polled again', r.dataReqs() - n0 >= 2, r.dataReqs() - n0);
    check('...the socket kept', r.sockets.length === 1 && r.sockets[0].readyState === 1);
    // answer the poll in flight, if any, then speak again
    r.served(100);
    const n1 = r.dataReqs();
    for (let i = 0; i < 20; i++) { r.ws.send(r.sockets[0]); r.advance(1000); }
    check('...it speaks again: the polls stop', r.dataReqs() - n1 <= 1, r.dataReqs() - n1);
}

// 4. stuck connecting: given up after 10 s, tried again, polled meanwhile
{
    const r = rig();
    r.start();
    r.served(9000);
    check('connecting, not yet 10 s: kept', r.sockets.length === 1 && !r.sockets[0].closed);
    check('...while the polls bring the data', r.dataReqs() >= 3, r.dataReqs());
    r.advance(4000);
    const s0 = r.sockets[0];
    check('stuck more than 10 s: closed and its handlers off', s0.closed && s0.onmessage === null && s0.onclose === null);
    r.advance(7000);
    check('...and tried again', r.sockets.length === 2, r.sockets.length);
}

// 5. an XHR that never answers: one at a time, aborted after 3 s, then the next feed
{
    const r = rig({ wsOff: true });
    r.start();
    let most = 0;
    for (let i = 0; i < 300; i++) { r.advance(100); most = Math.max(most, r.xhr.open()); }
    const xs = r.xhrs.filter(x => /data/.test(x.url));
    check('a hung XHR: never more than one open', most === 1, most);
    check('...each aborted after 3 s, its handler taken off first',
          xs.length >= 3 && xs.slice(0, -1).every(x => x.aborted && x.onreadystatechange === null), xs.map(x => [x.aborted, !!x.onreadystatechange]));
    check('...three misses: over to the next feed (xhr-file)', r.xhrs.some(x => x.url === r.ctx.DATA), r.xhrs.map(x => x.url));
    check('...and /log says why', r.log.some(l => /feed xhr-http gave nothing \(timeout\)/.test(l)), r.log);
}

// 6. no WebSocket in this browser: polled by XHR at once, every 2 s after, never a <script>
{
    const r = rig({ noWebSocket: true });
    r.start();
    const first = r.xhrs.filter(x => /data/.test(x.url));
    check('no WebSocket: polled at once, by XHR from tpms-cmd.lua', first.length === 1 && /8766\/data\?_=/.test(first[0].url), first.map(x => x.url));
    r.served(10000);
    check('...every 2 s after', r.xhrs.filter(x => /data/.test(x.url)).length >= 5, r.xhrs.length);
    check('...Settings says xhr-http', r.ctx.state.feed === 'xhr-http', r.ctx.state.feed);
    check('...and not one <script>', r.scripts.length === 0, r.scripts.length);
    const t = rig({ wsThrows: true });
    let ok = true;
    try { t.start(); t.advance(5000); } catch (e) { ok = false; }
    check('a WebSocket that throws: the polls carry on', ok && t.dataReqs() >= 1, t.dataReqs());
}

// 7. the socket coming and going all drive long: never a <script> either
{
    const r = rig();
    r.start(); r.advance(100);
    for (let k = 0; k < 20; k++) {
        const s = r.sockets[r.sockets.length - 1];
        r.ws.open(s);
        for (let i = 0; i < 20; i++) { r.ws.send(s); r.served(1000); }
        r.ws.drop(s);
        r.served(8000);
    }
    check('20 drops of the socket: polls by XHR between, no <script>', r.scripts.length === 0 && r.xhrs.length > 0,
          [r.scripts.length, r.xhrs.length]);
}

// 8. a poll answered after the socket spoke: the socket's newer sample stays
{
    const r = rig({ feeds: ['xhr-http'] });
    r.start();
    r.advance(2100);                                   // connecting still: a poll goes out
    const x = r.xhrs.filter(q => /data/.test(q.url) && r.xhr.open()).pop();
    check('connecting: a poll is on its way', !!x && r.xhr.open() === 1, r.xhr.open());
    r.ws.open(r.sockets[0]);
    r.ws.send(r.sockets[0], { connected: true, seq: 100, tyres: { fl: { p: 1.4 } } });
    r.xhr.reply(x, { connected: true, seq: 50, tyres: { fl: { p: 2.4 } } });
    check('the late poll does not put 2.4 bar back over the socket\'s 1.4',
          r.ctx.state.data.tyres.fl.p === 1.4 && r.ctx.state.seq === 100, [r.ctx.state.data.tyres.fl.p, r.ctx.state.seq]);
    check('...Settings still says ws', r.ctx.state.feed === 'ws', r.ctx.state.feed);
    // the socket goes: the next poll is taken as before
    r.ws.drop(r.sockets[0]);
    r.advance(2100);
    const y = r.xhrs.filter(q => /data/.test(q.url) && q !== x).pop();
    if (y) { r.xhr.reply(y, { connected: true, seq: 101, tyres: { fl: { p: 1.5 } } }); }
    check('...and with the socket gone the polls are taken again',
          !!y && r.ctx.state.data.tyres.fl.p === 1.5, y ? r.ctx.state.data.tyres.fl.p : 'no poll');
}

console.log(failed ? 'FAILED ' + failed : 'all feed checks passed');
process.exit(failed ? 1 : 0);
