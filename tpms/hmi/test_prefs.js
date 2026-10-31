/* Saved settings against the browser storage. Run: node tpms/hmi/test_prefs.js
 *
 * The car's Opera can hand back a frozen localStorage: its profile is on the
 * root fs, so what it wrote while an installer had that fs read-write comes
 * back at every start. The saved file (cfg.js / data.json's "cfg") must win
 * over it; only a change made on the screen before that file came keeps its
 * new value. Runs tpms.js's settings block (from "The screen's preferences"
 * to "One request to tpms-cmd.lua") in a vm.
 */
'use strict';
const fs = require('fs');
const vm = require('vm');

const src = fs.readFileSync(__dirname + '/tpms.js', 'utf8');
const a = src.indexOf("    // The screen's preferences");
const b = src.indexOf('    // One request to tpms-cmd.lua');
if (a < 0 || b < a) { console.log('FAIL: the settings block is not where this test looks'); process.exit(1); }
const line = name => (src.match(new RegExp('\\n    function ' + name + '\\(.*\\n')) || [''])[0];
const BLOCK = src.slice(a, b) + line('cfgClear') + line('setSwitch') +
    '\nwindow.__api = { adoptCfg: adoptCfg, cfgLoad: cfgLoad, cfgSave: cfgSave, setSwitch: setSwitch,' +
    ' setCp: setCp, cfgClear: cfgClear, get: function () { return { sw: sw, cfg: cfg, LANG: LANG, UNIT: UNIT,' +
    ' TUNIT: TUNIT, SKIN: SKIN, VIEW: VIEW, CP: CP, CPX: CPX, CPY: CPY }; } };\n';

let failed = 0;
function check(name, ok, info) {
    console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok ? '' : '  ' + JSON.stringify(info)));
    if (!ok) { failed++; }
}

function boot(stored) {
    const store = Object.assign({}, stored), sent = [];
    const ctx = {
        JSON, Math, String, parseInt, parseFloat, isFinite, NaN,
        Date: function () { return { getTime: () => 0 }; },
        TEXT: { en: {}, vi: {} }, LANG: 'en', VIEWS: { top: 1, front: 1 },
        localStorage: {
            getItem: k => (k in store ? store[k] : null),
            setItem: (k, v) => { store[k] = String(v); },
            removeItem: k => { delete store[k]; }
        },
        cmdSend: (p, done) => { sent.push(p); done(true); },
        el: {}, render() {}, note() {}, hmiLog() {}, natBuild() {}
    };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext('var LANG = "en";\n' + BLOCK, ctx);
    const api = ctx.__api;
    api.cfgLoad();
    return { api, store, sent };
}

// what the car's storage froze at: everything on, English, bar, a limit set
const FROZEN = { 'tpms.home': 'on', 'tpms.notify': 'on', 'tpms.lang': 'en', 'tpms.unit': 'bar',
                 'tpms.tunit': 'C', 'tpms.skin': 'simple', 'tpms.view': 'top', 'tpms.cp': 'on',
                 'tpms.cpx': '632', 'tpms.cpy': '70', 'tpms.low': '2.5', 'tpms.temp': '90' };
// what the screen saved since (the cfg file, as tpmsd.lua hands it back)
const SAVED = { low: null, high: 3, temp: 80, home: false, notify: false, lang: 'vi', unit: 'psi',
                tunit: 'F', skin: 'xray', view: 'front', cp: 'warn', cpx: 89, cpy: 92 };

// 1. a frozen storage does not win over the saved file
{
    const r = boot(FROZEN);
    check('before the file comes: the storage is shown (home on)', r.api.get().sw.home === true);
    r.api.adoptCfg(SAVED);
    const g = r.api.get();
    check('Home widget switched off: stays off after a restart', g.sw.home === false, g.sw);
    check('...status-bar notification off: stays off', g.sw.notify === false, g.sw);
    check('...language, units, skin, view: the saved ones',
          g.LANG === 'vi' && g.UNIT === 'psi' && g.TUNIT === 'F' && g.SKIN === 'xray' && g.VIEW === 'front',
          [g.LANG, g.UNIT, g.TUNIT, g.SKIN, g.VIEW]);
    check('...the box over CarPlay and where it sits: the saved ones',
          g.CP === 'warn' && g.CPX === 89 && g.CPY === 92, [g.CP, g.CPX, g.CPY]);
    check('...limits: the saved ones, a cleared one stays cleared',
          g.cfg.low === null && g.cfg.high === 3 && g.cfg.temp === 80, g.cfg);
}

// 2. a change on the screen before the file came keeps its new value, and is saved
{
    const r = boot(FROZEN);
    r.api.setSwitch('notify', true);                  // a tap before the file is back
    check('a tap before the file: no save yet (it would write the defaults)', r.sent.length === 0, r.sent);
    r.api.adoptCfg(SAVED);
    const g = r.api.get();
    check('...the tap keeps its value, the rest come from the file',
          g.sw.notify === true && g.sw.home === false && g.LANG === 'vi', [g.sw, g.LANG]);
    check('...then saved once, with both',
          r.sent.length === 1 && /home=off/.test(r.sent[0]) && /notify=on/.test(r.sent[0]) && /lang=vi/.test(r.sent[0]), r.sent);
}

// 3. no file yet (a first start, or an older one without the switches): the storage stays
{
    const r = boot(FROZEN);
    r.api.adoptCfg({ low: null, high: null, temp: null, home: null, notify: null });
    const g = r.api.get();
    check('no saved file: the storage stays (home on, low 2.5)', g.sw.home === true && g.cfg.low === 2.5, [g.sw, g.cfg]);
}

// 4. after the file came: a change is saved at once, and comes back
{
    const r = boot(FROZEN);
    r.api.adoptCfg(SAVED);
    r.api.setSwitch('home', true);
    r.api.cfgClear('temp');
    const q = r.sent[r.sent.length - 1] || '';
    check('a change after the file came: saved at once', r.sent.length === 2 && /home=on/.test(q) && /temp=-/.test(q), r.sent);
}

console.log(failed ? 'FAILED ' + failed : 'all settings checks passed');
process.exit(failed ? 1 : 0);
