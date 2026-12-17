/*
 * TPMS add-on for the Mazda Connect HMI (CMU150, v74).
 * Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
 *
 * Adds "Tyre pressure (TPMS)" to the Applications list. Selecting it shows the
 * four tyres (pressure and temperature) over the list, under the HMI's own
 * status bar, so Home, Back and the clock keep working. Tyre data comes from
 * /tmp/tpms/data.json, which the tpms daemon keeps current. A new tyre
 * problem pops up as one of the HMI's own status-bar notifications (like the
 * volume bar), which shows over CarPlay and Android Auto too, and the
 * home-screen widget shows all four. There is no banner (owner, 13 Oct 2026).
 * The last values seen are kept, with when (see LAST), and shown greyed until
 * the receiver is back. A small box with the four pressures can also sit
 * over CarPlay and Android Auto (see CARPLAY BOX), where the driver drags it.
 *
 * Tyre rotation: tap two tyres for an immediate preview, Done to save the
 * whole map once, Cancel to discard it. tpms-cmd.lua (127.0.0.1:8766)
 * saves it in /data_persist, and the daemon
 * then reports the tyres at their new positions, so it survives a restart.
 *
 * Alerts: "Alerts" opens a panel with the values to warn at (low/high
 * pressure, high temperature; "–" = the receiver's own limits, which the
 * THACO app sets on the box). The settings go to /data_persist/tpms/cfg the
 * same way, and come back through data.json ("cfg"), so they survive even
 * lost browser storage. The same panel turns the home-screen widget and the
 * status-bar notification on or off, saved the same way. Each notification
 * also beeps twice, through the HMI's own beep (see "notifications").
 *
 * On the car it's loaded by ../install/tpms-loader.js, installed as the HMI's
 * optional /data/integration/developer_mode_GuiConfig.js, so no HMI file is
 * changed. In memory it wraps two things of the system app
 * (the Applications list builder and its select callback); each wrapper falls
 * back to the original if anything goes wrong, so the stock menus keep working.
 *
 * Written for Opera 12 (the CMU's browser): ES5 only, XMLHttpRequest, no
 * flexbox, -o- prefixes next to standard CSS.
 */
(function () {
    "use strict";

    // Equal to tpms/VERSION (build-kit.py refuses a kit where they differ);
    // shown in Settings > About and on the touch installer's dialog.
    var TPMS_VERSION = "1.0.13";

    // Set by the loader (tpms-loader.js) on the car; the defaults are the old
    // index.html layout.
    var BASE = window.TPMS_BASE || "addon/tpms/";
    var DATA = window.TPMS_DATA || BASE + "data.json";
    var POLL_MS = 2000;
    var STALE_S = 30;           // data older than this counts as "no connection"
    var SENSOR_STALE_S = 600;   // the same for sensors that broadcast (tpmsd.lua SENSOR_LIVE)
    var CMD = "http://127.0.0.1:8766/";   // tpms-cmd.lua under tcpsvd
    var LANG = "en";            // default; the button on the tyre screen switches en/vi

    var TEXT = {
        vi: {
            item: "Cảm biến lốp (TPMS)", title: "Cảm biến lốp", other: "English",
            rotate: "Đảo lốp", done: "Xong", pick: "Chọn 2 lốp", pickSave: "Xong để lưu", picked: "Đã chọn", pickNext: "Chọn lốp cần đổi",
            saving: "Đang lưu…", saved: "Đã lưu vị trí lốp", saveUnknown: "Chưa xác nhận được. Nhấn Xong để thử lại",
            swapped: "Đã đổi chỗ", saveFail: "Không lưu được (bộ TPMS chưa chạy?)",
            reset: "Đặt lại", wasReset: "Lốp về vị trí gốc",
            cancel: "Hủy", cancelled: "Đã hủy, lốp về như trước",
            fl: "Trước trái", fr: "Trước phải", rl: "Sau trái", rr: "Sau phải",
            ok: "Đã kết nối", noData: "Chưa kết nối", waiting: "Đang chờ dữ liệu…",
            low: "Áp suất thấp", high: "Áp suất cao", hot: "Nhiệt độ cao", alarm: "Cảnh báo", batt: "Pin cảm biến yếu",
            set: "Cài đặt",
            lowRow: "Ngưỡng áp suất dưới", highRow: "Ngưỡng áp suất trên", tempRow: "Ngưỡng nhiệt độ",
            box: "Mặc định", dashHint: "– = mặc định · chạm số để xóa",
            homeRow: "Hiện ở trang chủ", notifyRow: "Thông báo", on: "Bật", off: "Tắt",
            warnN: "Cảnh báo lốp", tyresN: "lốp",
            homeBtn: "Lốp xe",
            skinSimple: "Đơn giản", skinXray: "Xuyên thấu",
            viewTop: "Trên", viewFront: "Trước",
            updated: "cập nhật", lastAt: "lần cuối",
            cpRow: "Trên CarPlay", cpWarn: "Cảnh báo", cpOn: "Luôn luôn", cpMove: "Di chuyển",
            cpHint: "Kéo ô lốp tới chỗ muốn đặt trên CarPlay",
            langName: "Tiếng Việt", unitRow: "Đơn vị áp suất", tunitRow: "Đơn vị nhiệt độ",
            skinRow: "Giao diện", viewRow: "Góc nhìn", langRow: "Ngôn ngữ", aboutRow: "Thông tin",
            feedRow: "Nguồn dữ liệu", authorRow: "Tác giả", boxRow: "Bộ thu", versionRow: "Phiên bản",
            useBox: "Dùng mặc định", ownVal: "Giá trị", cpMoveRow: "Di chuyển ô lốp",
            defaults: "Đặt lại mặc định", resetAsk: "Đặt lại mọi cài đặt TPMS về mặc định?",
            yes: "Có", no: "Không", hide: "Ẩn nút",
            learnRow: "Thiết bị TPMS", learnNone: "Chưa thấy thiết bị nào khác", unknownB: "Chưa rõ hãng",
            receiverGroup: "Bộ thu · 4 bánh", sensorGroup: "Cảm biến rời · 1 bánh", receiverTrial: "thử nghiệm",
            receiverNone: "Chưa thấy bộ thu 70mai", receiverDefault: "Dùng bộ thu THACO / ICAR / TW50", notUsed: "Không dùng",
            restartRequired: "Áp dụng sau khi khởi động lại xe", connectedLimit: "THACO/ICAR/TW50: kết nối bộ tìm thấy đầu tiên",
            scanHint: "Không thấy cảm biến? Có thể cần quét chủ động", estimatedHint: "BR: dấu ~ là áp suất ước lượng",
            estimated: "Ước lượng", stale: "Dữ liệu cũ", invalid: "Dữ liệu không hợp lệ", pendingRestart: "Đã lưu · cần khởi động lại xe",
            receiverTrialHint: "70mai: thử nghiệm, chưa xác minh bộ thu thật"
        },
        en: {
            item: "Tyre pressure (TPMS)", title: "Tyre pressure", other: "Tiếng Việt",
            rotate: "Rotate tyres", done: "Done", pick: "Choose two tyres", pickSave: "Done to save", picked: "Selected", pickNext: "Choose the other tyre",
            saving: "Saving…", saved: "Tyre positions saved", saveUnknown: "Save not confirmed. Press Done to retry",
            swapped: "Swapped", saveFail: "Could not save (is the TPMS service running?)",
            reset: "Reset", wasReset: "Tyres back to the receiver's positions",
            cancel: "Cancel", cancelled: "Cancelled, tyres as they were",
            fl: "Front left", fr: "Front right", rl: "Rear left", rr: "Rear right",
            ok: "Connected", noData: "Not connected", waiting: "Waiting for data…",
            low: "Low pressure", high: "High pressure", hot: "High temperature", alarm: "Alarm", batt: "Sensor battery low",
            set: "Settings",
            lowRow: "Warn below", highRow: "Warn above", tempRow: "Warn hot above",
            box: "Default", dashHint: "– = default · tap a number to clear",
            homeRow: "Home widget", notifyRow: "Notifications", on: "On", off: "Off",
            warnN: "Tyre warning", tyresN: "tyres",
            homeBtn: "Tyres",
            skinSimple: "Simple", skinXray: "X-ray",
            viewTop: "Top", viewFront: "Front",
            updated: "updated", lastAt: "last",
            cpRow: "On CarPlay", cpWarn: "Warnings", cpOn: "Always", cpMove: "Move",
            cpHint: "Drag the tyre box to where it should sit on CarPlay",
            langName: "English", unitRow: "Pressure unit", tunitRow: "Temperature unit",
            skinRow: "Theme", viewRow: "View", langRow: "Language", aboutRow: "About",
            feedRow: "Data feed", authorRow: "Author", boxRow: "Receiver", versionRow: "Version",
            useBox: "Use the default", ownVal: "Value", cpMoveRow: "Move the box",
            defaults: "Reset to defaults", resetAsk: "Reset all TPMS settings to their defaults?",
            yes: "Yes", no: "No", hide: "Hide buttons",
            learnRow: "TPMS devices", learnNone: "No other devices heard yet", unknownB: "Unknown brand",
            receiverGroup: "Receivers · 4 wheels", sensorGroup: "Individual sensors · 1 wheel", receiverTrial: "experimental",
            receiverNone: "No 70mai receiver heard yet", receiverDefault: "Use THACO / ICAR / TW50 receiver", notUsed: "Not used",
            restartRequired: "Applies after restarting the car", connectedLimit: "THACO/ICAR/TW50: connects to the first receiver found",
            scanHint: "No sensor found? Active scanning may be needed", estimatedHint: "BR: ~ marks estimated gauge pressure",
            estimated: "Estimated", stale: "Old reading", invalid: "Invalid reading", pendingRestart: "Saved · restart the car to apply",
            receiverTrialHint: "70mai: experimental; real receiver unverified"
        }
    };
    var T = TEXT.en;

    // The screen's preferences (language, units, skin, view). The car's
    // browser storage is on the read-only root fs and is gone at the next
    // start (13 Oct 2026: the language came back English after every drive),
    // so each is also saved with the alert settings in /data_persist/tpms/cfg
    // through tpms-cmd.lua, and comes back in cfg.js and data.json's "cfg".
    // The storage is only what to show until then; the saved file wins
    // (adoptCfg). prefLocal marks the ones changed by a tap before it came.
    var prefLocal = { lang: false, unit: false, tunit: false, skin: false, view: false, cp: false, cpos: false };
    try { if (TEXT[window.localStorage.getItem("tpms.lang")]) { LANG = window.localStorage.getItem("tpms.lang"); } } catch (e) { /* default */ }
    function pickText() { return TEXT[LANG] || TEXT.en; }
    function switchLang() { setLang((LANG === "en") ? "vi" : "en"); }
    function setLang(l) {
        LANG = l;
        prefLocal.lang = true;
        try { window.localStorage.setItem("tpms.lang", LANG); } catch (e) { /* this session only */ }
        cfgSave();
        render();
    }
    var TYRES = ["fl", "fr", "rl", "rr"];
    // Short tyre codes for the home widget, per language.
    var HOME_POS = {
        vi: { fl: "TT", fr: "TP", rl: "ST", rr: "SP" },
        en: { fl: "FL", fr: "FR", rl: "RL", rr: "RR" }
    };
    // Car illustration: "simple" (the clean silhouette, the default) or
    // "xray" (2D-but-3D see-through: engine and wheels visible through the
    // body). Chosen in the Alerts panel, kept like the language.
    var SKIN = "simple";
    try { var ss = window.localStorage.getItem("tpms.skin"); if (ss === "xray" || ss === "simple") { SKIN = ss; } } catch (e) { /* default */ }
    // Which way to look at the x-ray car: top (the classic TPMS view) or
    // front (the owner kept these two, 13 Oct 2026; back and side are gone). Wheel/glow/line/cell positions are measured from the
    // renders; everything is in stage coordinates (720x416). CELLS places each
    // tyre's value panel at the corner nearest its wheel in that view. "tyre"
    // is each tyre's own outline on the render ([left, top, width, height,
    // corner radius]): on the x-ray skin a tyre with a problem lights up
    // amber over that whole shape.
    var CORNER = { TL: [30, 20], TR: [440, 20], BL: [30, 190], BR: [440, 190] };
    var VIEWS = {
        top:   { img: "carx_top.png",   box: [285, 45, 150, 300], glow: 124,
                 wheel: { fl: [303, 111], fr: [417, 111], rl: [303, 280], rr: [417, 280] },
                 cell:  { fl: "TL", fr: "TR", rl: "BL", rr: "BR" },
                 line:  { fl: [236, 104, 54], fr: [430, 104, 54], rl: [236, 273, 54], rr: [430, 273, 54] },
                 tyre:  { fl: [301, 88, 17, 46, 4], fr: [402, 88, 17, 46, 4], rl: [301, 259, 16, 46, 4], rr: [402, 259, 16, 46, 4] } },
        // centred on the stage (13 Oct 2026, on the car: it sat 41px right -
        // the render's own car is centred at x 214 of 422, drawn 210 wide);
        // the lines run 200..520, symmetric about 360 like top's 236..484
        front: { img: "carx_front.png", box: [254, 88, 210, 211], glow: 96,
                 wheel: { fl: [271, 250], fr: [447, 250], rl: [292, 190], rr: [427, 190] },
                 cell:  { rl: "TL", rr: "TR", fl: "BL", fr: "BR" },
                 line:  { rl: [200, 183, 74], rr: [445, 183, 75], fl: [200, 243, 53], fr: [465, 243, 55] },
                 tyre:  { fl: [266, 213, 32, 67, 8], fr: [420, 213, 32, 67, 8], rl: [294, 163, 20, 52, 5], rr: [404, 163, 20, 52, 5] } }
    };
    var VIEW = "top";
    try { var sv = window.localStorage.getItem("tpms.view"); if (VIEWS[sv]) { VIEW = sv; } } catch (e) { /* default */ }
    function setSkin(s) {
        SKIN = s;
        prefLocal.skin = true;
        try { window.localStorage.setItem("tpms.skin", s); } catch (e) { /* this session only */ }
        cfgSave();
        applySkin();
        render();
    }
    function setView(v) {
        VIEW = v;
        prefLocal.view = true;
        try { window.localStorage.setItem("tpms.view", v); } catch (e) { /* this session only */ }
        cfgSave();
        applyView();
        render();
    }
    function applySkin() {
        if (!el.carImg) { return; }
        applyView();
        if (el.pView) { el.pView.style.display = (SKIN === "xray") ? "block" : "none"; }
    }
    // Places the car image and every glow/tap/line for the current skin+view.
    function applyView() {
        if (!el.carImg) { return; }
        var v = (SKIN === "simple") ? VIEWS.top : (VIEWS[VIEW] || VIEWS.top);
        var k;
        el.carImg.src = BASE + ((SKIN === "simple") ? "car.png" : v.img);
        el.carImg.style.left = v.box[0] + "px";
        el.carImg.style.top = v.box[1] + "px";
        el.carImg.style.width = v.box[2] + "px";
        el.carImg.style.height = v.box[3] + "px";
        for (k in v.wheel) {
            var cx = v.wheel[k][0], cy = v.wheel[k][1];
            var g = el.glow[k];
            if (g) {
                g.style.left = (cx - v.glow / 2) + "px";
                g.style.top = (cy - v.glow / 2) + "px";
                g.style.width = v.glow + "px";
                g.style.height = v.glow + "px";
                g.style.backgroundSize = v.glow + "px " + v.glow + "px";
            }
            if (el.wheel[k]) {
                var tl = (v.tap && v.tap[k]) ? v.tap[k][0] : cx - 16;
                var tt = (v.tap && v.tap[k]) ? v.tap[k][1] : cy - 32;
                el.wheel[k].style.left = tl + "px";
                el.wheel[k].style.top = tt + "px";
            }
            if (el.tyre[k] && v.tyre && v.tyre[k]) {
                var ty = v.tyre[k];
                el.tyre[k].style.left = ty[0] + "px";
                el.tyre[k].style.top = ty[1] + "px";
                el.tyre[k].style.width = ty[2] + "px";
                el.tyre[k].style.height = ty[3] + "px";
                el.tyre[k].style.borderRadius = ty[4] + "px";
            }
            if (el.line[k] && v.line[k]) {
                el.line[k].style.left = v.line[k][0] + "px";
                el.line[k].style.top = v.line[k][1] + "px";
                el.line[k].style.width = v.line[k][2] + "px";
            }
            if (el.cell[k] && v.cell && v.cell[k] && CORNER[v.cell[k]]) {
                // the CSS places _rr/_fr with right:30px; clear it so the
                // inline left wins (left takes the cell in over-constrained
                // boxes, but be explicit anyway)
                el.cell[k].box.style.right = "auto";
                el.cell[k].box.style.left = CORNER[v.cell[k]][0] + "px";
                el.cell[k].box.style.top = CORNER[v.cell[k]][1] + "px";
            }
        }
    }

    // Pressure display unit: bar (default), psi or kPa; temperature in °C or
    // °F - like the phone app. Values are KEPT in bar/°C everywhere (cfg,
    // data.json); only the display converts, so nothing stored changes shape.
    var UNIT = "bar";
    try {
        var su = window.localStorage.getItem("tpms.unit");
        if (su === "psi" || su === "kPa" || su === "bar") { UNIT = su; }
    } catch (e) { /* default */ }
    var TUNIT = "C";
    try { var st = window.localStorage.getItem("tpms.tunit"); if (st === "F" || st === "C") { TUNIT = st; } } catch (e) { /* default */ }
    var PSI = 14.5038;
    function toPU(bar) { return (UNIT === "psi") ? bar * PSI : (UNIT === "kPa") ? bar * 100 : bar; }
    function fromPU(v) { return (UNIT === "psi") ? v / PSI : (UNIT === "kPa") ? v / 100 : v; }
    function fmtPU(p) {
        if (typeof p !== "number") { return "--"; }
        var v = toPU(p);
        return (UNIT === "kPa") ? String(Math.round(v)) : v.toFixed(1);
    }
    function puLabel() { return " " + UNIT; }
    function fmtTD(t) {
        if (typeof t !== "number") { return "--"; }
        return String(Math.round(TUNIT === "F" ? t * 9 / 5 + 32 : t));
    }
    function tuLabel() { return (TUNIT === "F") ? "°F" : "°C"; }
    function setUnit(u) {
        UNIT = u;
        prefLocal.unit = true;
        try { window.localStorage.setItem("tpms.unit", u); } catch (e) { /* this session only */ }
        cfgSave();
        render();
    }
    function setTUnit(u) {
        TUNIT = u;
        prefLocal.tunit = true;
        try { window.localStorage.setItem("tpms.tunit", u); } catch (e) { /* this session only */ }
        cfgSave();
        render();
    }

    // ------------------------------------------------------------ CARPLAY BOX
    // The four pressures over CarPlay and Android Auto (owner, 14 Oct 2026).
    // On those screens the HMI's own layer is still on top, with a fully
    // transparent background (the stock CarPlayUI/AndroidAutoUI contexts use
    // FullTransparent.png), which is how the volume bar and the status bar
    // show over the phone's picture: a box of ours shows the same way. CP:
    // "off", "warn" (only while a tyre has a problem) or "on" (always).
    // CPX/CPY: its top-left corner in screen px, where the driver dragged it
    // ("Move" in Settings). Display only: a touch there may belong to the
    // phone, so the box never acts on one outside of Move.
    var SCREEN_W = 800, SCREEN_H = 480, CP_W = 164, CP_H = 96;
    var CP_CTX = { "carplay/CarPlayUI": true, "androidauto/AndroidAutoUI": true };
    var CPX0 = SCREEN_W - CP_W - 4, CPY0 = 70;            // top-right, under the status bar's notifications
    var CP = "on", CPX = CPX0, CPY = CPY0;
    function cpClampX(x) { return Math.max(0, Math.min(SCREEN_W - CP_W, Math.round(x))); }
    function cpClampY(y) { return Math.max(0, Math.min(SCREEN_H - CP_H, Math.round(y))); }
    try {
        var sc = window.localStorage.getItem("tpms.cp");
        if (sc === "off" || sc === "warn" || sc === "on") { CP = sc; }
        var sx = parseInt(window.localStorage.getItem("tpms.cpx"), 10);
        var sy = parseInt(window.localStorage.getItem("tpms.cpy"), 10);
        if (isFinite(sx) && isFinite(sy)) { CPX = cpClampX(sx); CPY = cpClampY(sy); }
    } catch (e) { /* default */ }
    function setCp(m) {
        CP = m;
        prefLocal.cp = true;
        try { window.localStorage.setItem("tpms.cp", m); } catch (e) { /* this session only */ }
        cfgSave();
        render();
    }

    // ------------------------------------------------------------ alerts
    // The values this screen warns at. low/high/temp = null means: warn at
    // the receiver's own limits (its limits frame; the THACO app sets those
    // on the box). Kept in localStorage for the next boot and in
    // /data_persist/tpms/cfg (through tpms-cmd.lua) so they also come back via
    // data.json's "cfg" if the browser storage is ever lost.
    var CFG_ROWS = ["low", "high", "temp"];
    var CFG_DEFS = {
        low:  { min: 1.5, max: 3.2, step: 0.1, dflt: 2.2, unit: " bar" },
        high: { min: 2.4, max: 3.8, step: 0.1, dflt: 3.2, unit: " bar" },
        temp: { min: 50,  max: 110, step: 5,   dflt: 90,  unit: " °C" }
    };
    var cfg = { low: null, high: null, temp: null };
    var cfgLocal = { low: false, high: false, temp: false };
    var cfgAdopted = false;
    // The car's browser forgets every preference at a restart, so until the
    // saved ones come back with the first data.json the skin, view and
    // language are only the defaults: the tyre screen shows no car or tyres
    // (the ring and the status still show) rather than the red car that
    // turns into the x-ray one a moment later. PREF_WAIT_MS: give up and
    // use the defaults if no data comes at all.
    var PREF_WAIT_MS = window.TPMS_PREF_WAIT_MS || 15000;   // the simulator's check lengthens it
    var startedAt = new Date().getTime();
    function prefsKnown() { return cfgAdopted || new Date().getTime() - startedAt >= PREF_WAIT_MS; }
    // On/off switches, both on by default: the home-screen widget and the
    // status-bar notification. Saved with the values above
    // ("home=on|off&notify=on|off"), so they also survive lost browser storage.
    var SW_ROWS = ["home", "notify"];
    var sw = { home: true, notify: true };
    var swLocal = { home: false, notify: false };

    function cfgLoad() {
        var i, k, s, n;
        for (i = 0; i < CFG_ROWS.length; i++) {
            k = CFG_ROWS[i];
            try {
                s = window.localStorage.getItem("tpms." + k);
                n = (s === null) ? NaN : parseFloat(s);
                if (isFinite(n) && n >= CFG_DEFS[k].min && n <= CFG_DEFS[k].max) {
                    cfg[k] = n;
                }
            } catch (e) { /* this session only */ }
        }
        for (i = 0; i < SW_ROWS.length; i++) {
            k = SW_ROWS[i];
            try {
                s = window.localStorage.getItem("tpms." + k);
                if (s === "on" || s === "off") { sw[k] = (s === "on"); }
            } catch (e) { /* this session only */ }
        }
    }

    // Adopt the persisted settings (cfg.js, else data.json) once. They win
    // over the browser storage, which on the car can hand back a frozen
    // copy: Opera keeps it under /jci/opera/opera_home on the root fs, so
    // what it wrote while an installer had that fs read-write comes back at
    // every start, and the writes since are lost (a Home widget switched
    // off was on again after each restart). Only what was changed on the
    // screen before they came back (the *Local flags) keeps its new value.
    function adoptCfg(c) {
        var i, k;
        if (cfgAdopted || !c) { return; }
        cfgAdopted = true;
        // the file was written by a screen (it always writes the switches):
        // a limit not set there ("-", null) is not set, whatever storage says
        var written = typeof c.home === "boolean";
        for (i = 0; i < CFG_ROWS.length; i++) {
            k = CFG_ROWS[i];
            if (cfgLocal[k]) { continue; }
            if (typeof c[k] === "number" && c[k] >= CFG_DEFS[k].min && c[k] <= CFG_DEFS[k].max) { cfg[k] = c[k]; }
            else if (written && c[k] === null) { cfg[k] = null; }
        }
        for (i = 0; i < SW_ROWS.length; i++) {
            k = SW_ROWS[i];
            if (!swLocal[k] && typeof c[k] === "boolean") { sw[k] = c[k]; }
        }
        if (!prefLocal.lang && TEXT[c.lang]) { LANG = c.lang; }
        if (!prefLocal.unit && (c.unit === "bar" || c.unit === "psi" || c.unit === "kPa")) { UNIT = c.unit; }
        if (!prefLocal.tunit && (c.tunit === "C" || c.tunit === "F")) { TUNIT = c.tunit; }
        if (!prefLocal.skin && (c.skin === "simple" || c.skin === "xray")) { SKIN = c.skin; }
        if (!prefLocal.view && VIEWS[c.view]) { VIEW = c.view; }
        if (!prefLocal.cp && (c.cp === "off" || c.cp === "warn" || c.cp === "on")) { CP = c.cp; }
        if (!prefLocal.cpos && typeof c.cpx === "number" && typeof c.cpy === "number") {
            CPX = cpClampX(c.cpx);
            CPY = cpClampY(c.cpy);
        }
        applySkin();
        if (savePending) { savePending = false; cfgSave(); }
    }

    // A save before the saved settings have come back would overwrite them
    // with this start's defaults: it waits for adoptCfg instead.
    var savePending = false;
    function cfgSave() {
        var i, k, q = "";
        for (i = 0; i < CFG_ROWS.length; i++) {
            k = CFG_ROWS[i];
            if (cfg[k] !== null) {
                try { window.localStorage.setItem("tpms." + k, String(cfg[k])); } catch (e) { /* keep */ }
            } else {
                try { window.localStorage.removeItem("tpms." + k); } catch (e) { /* keep */ }
            }
            q += (i ? "&" : "") + k + "=" + (cfg[k] === null ? "-" : cfg[k]);
        }
        for (i = 0; i < SW_ROWS.length; i++) {
            k = SW_ROWS[i];
            try { window.localStorage.setItem("tpms." + k, sw[k] ? "on" : "off"); } catch (e) { /* keep */ }
            q += "&" + k + "=" + (sw[k] ? "on" : "off");
        }
        if (!cfgAdopted) { savePending = true; return; }
        q += "&lang=" + LANG + "&unit=" + UNIT + "&tunit=" + TUNIT + "&skin=" + SKIN + "&view=" + VIEW +
             "&cp=" + CP + "&cpx=" + CPX + "&cpy=" + CPY;
        cmdSend("cfg?" + q, function (ok) { if (ok === false) { note(T.saveFail); } });
    }

    // One request to tpms-cmd.lua. XHR first (its answer says whether it was
    // saved); if the browser will not make it (a file:// page asking http://
    // is the one path the car never confirmed), the same GET goes out as an
    // image, which needs no CORS - then nobody hears the answer: ok = null,
    // and data.json shows whether it took.
    function cmdSend(path, done) {
        var url = CMD + path, sent = false;
        function viaImage() {
            if (sent) { return; }
            sent = true;
            try {
                new Image().src = url + (url.indexOf("?") < 0 ? "?" : "&") + "_=" + new Date().getTime();
                hmiLog("cmd via image");
                done(null);
            } catch (e) { done(false); }
        }
        var x = new XMLHttpRequest();
        try { x.open("GET", url, true); } catch (e) { viaImage(); return; }
        x.onreadystatechange = function () {
            if (x.readyState !== 4) { return; }
            if (x.status === 200) { sent = true; done(true); }
            else if (x.status === 0) { viaImage(); }
            else { sent = true; done(false); }
        };
        try { x.send(null); } catch (e) { viaImage(); }
    }

    function cfgStep(k, dir) {
        var d = CFG_DEFS[k];
        var v = cfg[k];
        if (v === null) {
            // start from the receiver's own limit if known, else the default
            var r = (state.data && state.data.limits) ? state.data.limits[k] : null;
            v = (typeof r === "number") ? r : d.dflt;
            v = Math.round(v / d.step) * d.step;
        }
        if (k !== "temp" && UNIT === "psi") {
            v = fromPU(Math.round(toPU(v)) + dir);   // whole psi per press
        } else {
            v = v + dir * d.step;
            if (d.step < 1) { v = Math.round(v * 10) / 10; }
        }
        v = Math.round(v * 100) / 100;
        if (v < d.min) { v = d.min; }
        if (v > d.max) { v = d.max; }
        cfg[k] = v;
        cfgLocal[k] = true;
        cfgSave();
        render();
    }

    function cfgClear(k) { cfg[k] = null; cfgLocal[k] = true; cfgSave(); render(); }

    function setSwitch(k, on) { sw[k] = on; swLocal[k] = true; cfgSave(); render(); }

    // The limits the screen warns at: the receiver's own, with the driver's
    // values on top.
    function effLimits(d) {
        var l = (d && d.limits) ? d.limits : {};
        var o = {};
        var i, k;
        for (i = 0; i < CFG_ROWS.length; i++) {
            k = CFG_ROWS[i];
            o[k] = (cfg[k] !== null) ? cfg[k] : ((typeof l[k] === "number") ? l[k] : undefined);
        }
        return o;
    }


    // Settings panel rows (warn-at values, then the switches): px from the
    // panel's top; tpms.css sizes the rows to fit ROW_STEP.
    var ROW_TOP = 78;
    var ROW_STEP = 40;

    // Multicontroller keys (common/js/Multicontroller.js). While the tyre
    // screen is open, only Back (8) reaches the HMI; the rest would move or
    // select the hidden list underneath.
    var KEY_BACK = 8;

    var state = { data: null, fails: 0, seq: null, seqAt: 0, open: false,
                  rotating: false, pick: null, note: "", noteUntil: 0, panel: false, probs: [],
                  placing: false, placeFrom: null };
    var el = {};

    // ------------------------------------------------------------ helpers
    // made in the page it goes into (the HMI's, or one of our frames)
    function make(tag, cls, parent, html) {
        var e = (parent ? parent.ownerDocument : document).createElement(tag);
        if (cls) { e.className = cls; }
        if (html !== undefined) { e.innerHTML = html; }
        if (parent) { parent.appendChild(e); }
        return e;
    }
    // render() runs on every poll for the whole drive: write a node only when
    // what it shows changes. Presto re-parses innerHTML and restyles on every
    // write, even of the same text, and ~60 of them every 2 s is churn the
    // car's browser carries for hours (17 Oct 2026). Only render's own nodes
    // go through putH: nothing else writes them.
    function putH(e, html) {
        if (e._tpmsH !== html) { e.innerHTML = html; e._tpmsH = html; }
    }
    function putC(e, c) {
        if (e.className !== c) { e.className = c; }
    }
    function putD(e, d) {
        if (e.style.display !== d) { e.style.display = d; }
    }

    // A page of our own for what changes all drive long: the home widget and
    // the box over CarPlay (owner's handoff, 1 Nov 2026, as the overlay HUD's
    // 1.3.12). Opera 12 keeps a little memory at every change to a page, the
    // more the more fonts and sizes the page holds, and the HMI's page holds
    // a great many. In the emulator (the car's Opera 12.10 under qemu, 40
    // font sizes in the page, the home widget on, data over the WebSocket)
    // the widget in the page grew Opera by 0.32-0.38 MB a minute, in its
    // frame by 0.005 (VALIDATION-OPERA-FRAMES-1.0.2.md). Each frame is just
    // its widget's size, anything wider would keep touches from the HMI.
    // null: no frame to be had, the widget goes in the HMI's page as before.
    var fr = { home: null, cp: null };
    var HOME_X = 16, HOME_Y = 66, HOME_W = 220;     // .tpmsHome's place and width in tpms.css
    function absUrl(u) { var a = document.createElement("a"); a.href = u; return a.href; }
    function frameMk(name, z) {
        if (window.TPMS_FRAME === false) { return null; }      // the simulator's check of the page path
        try { return frameTry(name, z); } catch (e) {
            hmiLog("frame " + name + " off (" + e + ")");
            return null;
        }
    }
    function frameTry(name, z) {
        var f = document.createElement("iframe"), d = null;
        f.setAttribute("frameborder", "0");
        f.setAttribute("scrolling", "no");
        f.setAttribute("allowtransparency", "true");
        f.style.cssText = "position:absolute;left:-2000px;top:0;width:1px;height:1px;border:0;margin:0;padding:0;" +
                          "background:transparent;overflow:hidden;display:none;z-index:" + z;
        // Opera runs User JavaScript in every page, frames too: the overlay
        // HUD before 1.3.12 does not look whether it is in a frame, and
        // would build a second HUD in ours. It stops where it finds itself
        // loaded already.
        var noOverlay = function () { try { f.contentWindow.__vmhud = { loaded: true, frame: "tpms" }; } catch (e) { /* none */ } };
        document.body.appendChild(f);
        noOverlay();
        try {
            d = f.contentWindow.document;
            d.open();
            d.write('<!DOCTYPE html><html><head><meta charset="utf-8">' +
                    '<link rel="stylesheet" href="' + absUrl(BASE + "tpms.css") + '">' +
                    "<style>html,body{margin:0;padding:0;border:0;background:transparent;overflow:hidden}</style>" +
                    "</head><body></body></html>");
            d.close();
        } catch (e) { d = null; }
        noOverlay();
        if (!d || !d.body) {
            if (f.parentNode) { f.parentNode.removeChild(f); }
            hmiLog("frame " + name + " off");
            return null;
        }
        var focusBack = keysHome(f, d);
        hmiLog("frame " + name + " on");
        return { f: f, doc: d, x: null, y: null, w: null, h: null, keysHome: focusBack };
    }
    // The commander knob comes as key events to the page that has the focus,
    // and the HMI hears them on its own page only (Multicontroller.js). In the
    // car's Opera a press in one of our frames gives the focus to that frame:
    // the knob then did nothing until the screen was touched elsewhere (overlay
    // HUD 1.3.13 on the car, its frame as ours). window.focus() and the
    // frame's blur() do not take it back there; focusing an element of the
    // HMI's page and letting it go does. A key that lands in the frame all
    // the same is handed on to the HMI, as its own debug panel fakes one
    // (simulation, which), once.
    var focusHold = null;
    function keysHome(f, d) {
        function back() {
            try {
                if (document.activeElement !== f) { return; }
                if (!focusHold) {
                    focusHold = document.createElement("span");
                    focusHold.setAttribute("tabindex", "-1");
                    focusHold.style.cssText = "position:absolute;left:-50px;top:0;width:1px;height:1px;overflow:hidden";
                    document.body.appendChild(focusHold);
                }
                focusHold.focus();
                focusHold.blur();
            } catch (e) { /* none */ }
        }
        function pass(e) {
            try {
                var k = document.createEvent("Events");
                k.initEvent(e.type, true, true);
                k.simulation = true;
                k.which = e.which || e.keyCode;
                k.keyCode = e.keyCode;
                k.shiftKey = e.shiftKey;
                document.dispatchEvent(k);
            } catch (x) { /* none */ }
            e.stopPropagation();
            e.preventDefault();
            back();
        }
        try { f.setAttribute("tabindex", "-1"); } catch (e0) { /* none */ }
        try {
            f.contentWindow.addEventListener("focus", function () { setTimeout(back, 0); }, false);
            d.addEventListener("mousedown", function (e) { e.preventDefault(); back(); setTimeout(back, 0); }, true);
            d.addEventListener("mouseup", function () { back(); setTimeout(back, 0); }, true);
            d.addEventListener("click", function () { back(); setTimeout(back, 0); }, true);
            d.addEventListener("keydown", pass, true);
            d.addEventListener("keyup", pass, true);
        } catch (e1) { /* none */ }
        return back;
    }
    // A return attempted during a screen transition may fail without another
    // focus event afterwards. Retry only our widget frames, using the existing
    // watcher even when neither the data nor the widget's visibility changes.
    function framesHome() {
        if (fr.home && fr.home.keysHome) { fr.home.keysHome(); }
        if (fr.cp && fr.cp.keysHome) { fr.cp.keysHome(); }
    }
    // its place and size on the screen, written only when they change
    function frameAt(m, x, y, w, h) {
        var s = m.f.style;
        if (x !== m.x) { m.x = x; s.left = x + "px"; }
        if (y !== m.y) { m.y = y; s.top = y + "px"; }
        if (w !== m.w) { m.w = w; s.width = w + "px"; }
        if (h !== m.h) { m.h = h; s.height = h + "px"; }
    }
    // a touch in a frame: by the frame's place on the screen
    function screenXY(e) {
        var x = e.clientX, y = e.clientY, t = e.target, m = fr.cp;
        if (m && t && (t.ownerDocument || t) === m.doc) { x += m.x; y += m.y; }
        return { x: x, y: y };
    }

    function tap(node, fn) {
        // The CMU delivers touch as mouse events; stop them reaching the HMI below.
        // A press that does something beeps (a handler returns false when it did not).
        node.addEventListener("mousedown", function (e) { e.stopPropagation(); }, false);
        node.addEventListener("mouseup", function (e) { e.stopPropagation(); }, false);
        node.addEventListener("click", function (e) {
            e.stopPropagation();
            if (fn && fn(e) !== false) { keyBeep(); }
        }, false);
    }

    // The add-on's own buttons beep as the HMI's own do (List2Ctrl and
    // ButtonCtrl: a short touch beep through Common.beep, MMUI PlayAudioBeep).
    // Knob presses beep in the commander, as on every stock screen.
    function keyBeep() {
        try { framework.common.beep("Short", "Touch"); } catch (e) { /* no sound, no harm */ }
    }

    // ------------------------------------------------------------ motion
    // Screen changes move the way the stock HMI moves between the same kinds
    // of screen (common/transitions: Transitions.js picks, TransitionsGen.css
    // has the classes, loaded on every screen), with its own classes and
    // timings (owner, 16 Oct 2026: "like Fuel Economy"):
    //   Applications / Home -> tyres   the screen under fades out 0-300 ms,
    //                                  the tyres in 300-600 (List -> Detail
    //                                  with UMP, as Fuel Economy opens)
    //   tyres -> back                  the tyres out 0-300, the list in 200-400
    //   tyres -> Settings              the same, Settings in 200-400
    //   Settings -> tyres              Settings out 0-300, the tyres in 300-600
    //   Settings, a level down / up    the list slides left / right in 400 ms,
    //                                  the Back arc and chrome stay (List ->
    //                                  List, "Slide Left / Right YY")
    //   the yes/no question            fades in and out in 200 ms (Fadeover)
    // A class comes off by a timer, so a change of screen halfway through
    // leaves nothing half done: fxEnd finishes it. With "atEnd" it comes off
    // when the animation really ends (animationend, as Transitions.js
    // cleans up) and the timer is only the watchdog: on the car's CPU an
    // animation can start well after the script that set it, and a timer
    // then ended it halfway - Settings still see-through while the tyre
    // screen under it was already back at full strength, the flash on
    // opening Settings (car, 17 Oct 2026).
    var fxOn = [];
    var FX_EVENTS = ["animationend", "oanimationend", "oAnimationEnd"];
    function fxRun(node, cls, ms, done, atEnd) {
        if (!node) { return; }
        fxEnd(node);
        node.classList.add(cls);
        var f = { node: node, cls: cls, done: done || null };
        if (atEnd) {
            f.ev = function (e) { if (e.target === node) { fxEnd(node); } };
            for (var i = 0; i < FX_EVENTS.length; i++) { node.addEventListener(FX_EVENTS[i], f.ev, false); }
            ms += 600;
        }
        f.t = setTimeout(function () { fxEnd(node); }, ms);
        fxOn.push(f);
    }
    // finish what is running on node ("all": everywhere): class off, then its done
    function fxEnd(node) {
        // taken off the list first: a done may end other nodes' runs
        var ending = [], i, f;
        for (i = fxOn.length - 1; i >= 0; i--) {
            if (node === "all" || fxOn[i].node === node) { ending.push(fxOn.splice(i, 1)[0]); }
        }
        for (i = 0; i < ending.length; i++) {
            f = ending[i];
            clearTimeout(f.t);
            if (f.ev) {
                for (var k = 0; k < FX_EVENTS.length; k++) { f.node.removeEventListener(FX_EVENTS[k], f.ev, false); }
            }
            try { f.node.classList.remove(f.cls); } catch (e) { /* gone */ }
            if (f.done) { try { f.done(); } catch (e2) { /* the rest still ends */ } }
        }
    }
    function reFx(node) {
        for (var i = 0; i < fxOn.length; i++) {
            if (fxOn[i].node === node && !node.classList.contains(fxOn[i].cls)) { node.classList.add(fxOn[i].cls); }
        }
    }
    function fxEndIn(root) {
        var nodes = [], i;
        for (i = 0; i < fxOn.length; i++) { if (fxOn[i].node !== root && root.contains(fxOn[i].node)) { nodes.push(fxOn[i].node); } }
        for (i = 0; i < nodes.length; i++) { fxEnd(nodes[i]); }
    }
    // The template the HMI is showing under the tyre screen (the
    // Applications list, or Home), which the HMI would fade the same way.
    function stockTmplt() {
        try {
            var t = framework._currTmpltInstance;
            return (t && t.divElt && t.divElt.parentNode) ? t.divElt : null;
        } catch (e) { return null; }
    }
    // What makes up the tyre screen on the screen
    function tyreNodes() {
        var n = [el.view, el.title, el.umpShow];
        if (ump.layer) { n.push(ump.layer); }
        if (fromHome()) { n.push(el.back); }
        return n;
    }
    function fxTyres(cls, ms) {
        var n = tyreNodes();
        for (var i = 0; i < n.length; i++) { fxRun(n[i], cls, ms); }
    }
    // Shown, as far as the eye goes: not yet while the screen under fades
    // out, still while the tyres fade out.
    var scr = { hold: false, leaving: false, under: null };
    function onScreen() { return (state.open && !scr.hold) || scr.leaving; }

    function fmtP(p) { return (typeof p === "number") ? p.toFixed(1) : "--"; }
    function fmtT(t) { return (typeof t === "number") ? String(Math.round(t)) : "--"; }
    // A status STATE (connected / waiting / lost) is drawn the way the car
    // draws one: the status bar's own Bluetooth icon (white when there is a
    // link, its greyed _Ds when not; on the car's rootfs, document-relative)
    // and plain Tipperary, the state in white (amber when lost) and the time
    // in the lists' secondary grey, framed in the button bar's own tooltip
    // balloon with its red glow (Ump3 UmpPopupLt/Md/Rt), scaled from 86 to
    // ST_H high. No pill, no coloured dot (owner, 15 Oct 2026: the chip did
    // not look like Mazda Connect). Guidance and notes share this frame,
    // without the Bluetooth icon; the next action uses the secondary grey.
    var ST_ICON = "common/images/icons/IcnSbBluetooth";
    var ST_POP = "common/controls/Ump3/images/", ST_H = 52;
    var ST_L = Math.round(49 * ST_H / 86), ST_R = Math.round(99 * ST_H / 86);
    var ST_PAD = 24;    // .tpmsChip's padding, left and right
    // Ump3Ctrl's own way (_showTooltip): three pieces, the middle one sized
    // to whatever the text leaves between the ends.
    function statusBalloon() {
        var c = el.status.firstChild;
        if (!c || !/tpmsChip/.test(c.className || "")) { return; }
        // a whole number of pixels wide, so the three pieces meet exactly: at
        // a fractional width the middle one overlapped the right one, and
        // their glows drew a line across the frame
        c.style.width = "";
        var w = Math.ceil(c.getBoundingClientRect().width);
        if (!w) { return false; }
        c.style.width = (w - 2 * ST_PAD) + "px";
        var mid = Math.max(0, w - ST_L - ST_R);
        c.style.backgroundImage = "url(" + ST_POP + "UmpPopupLt.png), url(" + ST_POP + "UMPPopupRt.png), url(" +
                                  ST_POP + "UMPPopupMd.png)";
        c.style.backgroundPosition = "left top, right top, " + ST_L + "px 0";
        c.style.backgroundSize = ST_L + "px " + ST_H + "px, " + ST_R + "px " + ST_H + "px, " + mid + "px " + ST_H + "px";
    }
    function statusChip(kind, text, sub, icon) {
        return '<span class="tpmsChip ' + kind + '">' + (icon === false ? '' :
               '<i style="background-image:url(' + ST_ICON + (kind === "tpmsChipOk" ? "" : "_Ds") + '.png)"></i>') + text +
               (sub ? '<em> · ' + sub + '</em>' : '') + '</span>';
    }

    // What's wrong with one tyre, if anything: the limits (Settings', else
    // the receiver's) first, then the receiver's own alarm bit, then a flat
    // sensor battery. The alarm bit is the box judging by ITS limits, so it
    // counts only while there is no low limit to judge the pressure by:
    // otherwise a limit set in Settings changed nothing (owner, 17 Oct
    // 2026: "the low limit seems stuck at 2.1").
    function problem(tyre, limits) {
        if (!tyre || tyre.stale || tyre.invalid) { return null; }
        var judged = !!limits && typeof tyre.p === "number" && typeof limits.low === "number";
        if (limits && typeof tyre.p === "number") {
            if (typeof limits.low === "number" && tyre.p < limits.low) { return "low"; }
            if (typeof limits.high === "number" && tyre.p > limits.high) { return "high"; }
        }
        if (limits && typeof tyre.temp === "number" && typeof limits.temp === "number" && tyre.temp > limits.temp) {
            return "hot";
        }
        // a receiver's leak or fault is not about the limits: always shown
        if (tyre.leak === true || tyre.fault === true) { return "alarm"; }
        if (tyre.alarm && !judged) { return "alarm"; }
        if (tyre.batt === 0 || tyre.low_batt === true) { return "batt"; }
        return null;
    }

    // a receiver on trial, by data.json's "src": its name on the device rows
    function trialName(src) {
        var n = src === "icar" ? "ICAR" : (src === "70mai" ? "70mai" : (src === "tw50" ? "VIETMAP TW50" : ""));
        return n ? n + " (" + T.receiverTrial + ")" : "";
    }

    // "age" comes from the bridge's heartbeat, so a hung daemon or bridge
    // leaves a file that still looks fresh. The daemon's "seq" goes up on
    // every write: if it stops changing, the data is stale too.
    function fresh(d) {
        // sensors that broadcast are heard now and then, not five times a
        // second like the box: the daemon says how old their newest reading is
        var lim = (d && (d.src === "sensors" || d.src === "70mai" || d.src === "icar" || d.src === "tw50")) ? SENSOR_STALE_S : STALE_S;
        if (!(d && d.connected && typeof d.age === "number" && d.age <= lim)) { return false; }
        if (typeof d.seq === "number" && new Date().getTime() - state.seqAt > STALE_S * 1000) { return false; }
        return true;
    }

    function tyreLive(ok, t) {
        return !!(ok && t && !t.stale && !t.invalid);
    }

    function tyrePressure(t) {
        return (t && t.estimated && typeof t.p === "number" ? "~" : "") + fmtPU(t && t.p);
    }

    function readingTyre(ok, d, last, k) {
        var t = d && d.tyres && d.tyres[k];
        if (t && (t.invalid || t.stale)) { return t; }
        return ok ? t : (last && last.tyres ? last.tyres[k] : null);
    }

    function savedPair(t) {
        if (t.estimated || t.stale || t.invalid) { return "-,-"; }
        return (typeof t.p === "number" ? t.p.toFixed(1) : "-") + "," +
            (typeof t.temp === "number" ? String(Math.round(t.temp)) : "-");
    }

    function where() {
        try { return framework.getCurrentApp() + "/" + framework.getCurrCtxtId(); } catch (e) { return null; }
    }

    // ------------------------------------------------------------ notifications
    // A tyre problem also shows as one of the HMI's own status-bar
    // notifications (Common.js startTimedSbn, the same as the volume bar),
    // with the car's own amber TPMS light as the icon. CarPlay and Android
    // Auto keep the status bar, so it shows over them too. Type "typeL":
    // 5 s on screen, outranked only by volume and voice, and it waits up to
    // 60 s behind those instead of being dropped. One notice per new
    // tyre+problem; one still there is repeated every REMIND_MS (a weak
    // sensor battery only once) until the tyre screen is opened. Each one
    // beeps twice with the HMI's own key beep (Common.js beep: MMUI
    // PlayAudioBeep, which the car plays at its beep volume; the stock HMI
    // has no other sound). The Notifications switch turns both off.
    var SBN_ICON = "apps/warnguide/images/IcnWrn23_En.png";   // stock, on the car's rootfs
    var REMIND_MS = window.TPMS_REMIND_MS || 5 * 60 * 1000;   // the simulator's checks shorten it
    var sbnAt = {};     // "fl:low" -> when it was last notified
    var sbnAck = {};    // "fl:low" -> true once the driver has seen it
    var BEEPS = 2, BEEP_GAP_MS = 300;

    function alertBeep() {
        var n = 0;
        function one() {
            try { framework.common.beep("Short", "Touch"); } catch (e) { return; }
            if (++n < BEEPS) { setTimeout(one, BEEP_GAP_MS); }
        }
        one();
    }

    function probValue(p) {
        if (p.bad === "batt" || !p.t) { return ""; }
        if (p.bad === "hot") { return " " + fmtTD(p.t.temp) + " " + tuLabel(); }
        return (typeof p.t.p === "number") ? " " + fmtPU(p.t.p) + puLabel() : "";
    }

    function notifyText(probs) {
        if (probs.length === 1) { return T[probs[0].k] + ": " + T[probs[0].bad] + probValue(probs[0]); }
        var kind = probs[0].bad;
        for (var i = 1; i < probs.length; i++) {
            if (probs[i].bad !== kind) { kind = null; break; }
        }
        return (kind ? T[kind] : T.warnN) + " · " + probs.length + " " + T.tyresN;
    }

    function notify(probs) {
        var now = new Date().getTime();
        var due = false, seen = {}, i, id;
        for (i = 0; i < probs.length; i++) {
            id = probs[i].k + ":" + probs[i].bad;
            seen[id] = true;
            if (sbnAck[id]) { continue; }
            if (sbnAt[id] === undefined || (probs[i].bad !== "batt" && now - sbnAt[id] >= REMIND_MS)) { due = true; }
        }
        for (id in sbnAck) {
            if (sbnAck.hasOwnProperty(id) && !seen[id]) { delete sbnAck[id]; }   // gone: a return is news
        }
        if (!due || state.open || !sw.notify) { return; }
        for (id in seen) {
            if (seen.hasOwnProperty(id)) { sbnAt[id] = now; }
        }
        try {
            framework.common.startTimedSbn("system", "TpmsAlert", "typeL",
                { sbnStyle: "Style02", imagePath1: SBN_ICON, text1: notifyText(probs), appData: "tpms-notice" });
        } catch (e) { /* no notification: the screen and the widget still show it */ }
        alertBeep();
    }

    // The driver has seen the current problems (tyre screen opened).
    function ackProblems() {
        for (var i = 0; i < state.probs.length; i++) { sbnAck[state.probs[i].k + ":" + state.probs[i].bad] = true; }
    }

    // ------------------------------------------------------------ DOM
    function build() {
        var head = document.getElementsByTagName("head")[0];
        var css = make("link", null, null);
        css.rel = "stylesheet";
        css.href = BASE + "tpms.css";
        head.appendChild(css);

        // Title over the status bar's app name while the tyre screen is open.
        el.title = make("div", "tpmsTitle", document.body);

        // Tyre screen: the list area under the status bar, right of the Back arc.
        // Layers, back to front: the stock background, floor, scanning ring
        // (while waiting), wheel glows, the car, tap areas on the wheels, lines
        // to the panels, panels.
        // The motion is CSS (tpms.css): it starts each time the screen shows.
        el.view = make("div", "tpmsView", document.body);
        tap(el.view);
        make("div", "CommonBgImg tpmsViewBg", el.view);
        el.stage = make("div", "tpmsStage", el.view);
        var scan = make("img", "tpmsScan", el.stage);
        scan.src = BASE + "scan.png";
        el.scan = scan;
        el.glow = {};
        var i, k;
        for (i = 0; i < TYRES.length; i++) {
            k = TYRES[i];
            el.glow[k] = make("div", "tpmsGlow tpmsGlow_" + k, el.stage);
        }
        var car = make("img", "tpmsCar", el.stage);
        el.carImg = car;
        // Each tyre's own outline, over the car (shown on the x-ray skin when
        // that tyre has a problem).
        el.tyre = {};
        for (i = 0; i < TYRES.length; i++) {
            k = TYRES[i];
            el.tyre[k] = make("div", "tpmsTyre tpmsTyre_" + k, el.stage);
        }
        // Real 3D (WebGL) stays behind an explicit dev flag (window.TPMS_3D_ENABLE):
        // the shipped views are the two 2D skins above, which run everywhere.
        if (window.WebGLRenderingContext && window.TPMS_3D_ENABLE && !window.TPMS_NO3D) {
            var s3 = document.createElement("script");
            s3.src = BASE + "3d/tpms3d.js";
            (document.body || document.getElementsByTagName("head")[0]).appendChild(s3);
        }
        el.wheel = {};
        el.line = {};
        el.cell = {};
        el.last = {};
        for (i = 0; i < TYRES.length; i++) {
            k = TYRES[i];
            el.wheel[k] = make("div", "tpmsWheel tpmsWheel_" + k, el.stage);
            el.line[k] = make("div", "tpmsLine tpmsLine_" + k, el.stage, "<i></i>");
            var c = make("div", "tpmsCell tpmsCell_" + k, el.stage);
            tap(c, pickTyre(k));
            tap(el.wheel[k], pickTyre(k));
            el.cell[k] = {
                box: c,
                name: make("div", "tpmsName", c),
                p: make("div", "tpmsP", c),
                bar: make("div", "tpmsBar", c, "<i></i>"),
                temp: make("div", "tpmsTemp", c)
            };
        }
        applySkin();   // image + glow/tap/line layout (needs the elements above)
        el.status = make("div", "tpmsStatus", el.view);
        el.lang = make("div", "tpmsLang", el.view);
        tap(el.lang, switchLang);
        // While rotating, the language button's place holds Reset: every
        // tyre back where the receiver itself puts it (tpms-cmd.lua /reset).
        el.reset = make("div", "tpmsLang tpmsReset", el.view);
        tap(el.reset, resetMap);
        el.rotate = make("div", "tpmsRotate", el.view);
        tap(el.rotate, toggleRotate);
        // While rotating, Settings' place holds Cancel: every swap of this
        // round undone, back to state.rotFrom (tpms-cmd.lua /map).
        el.cancel = make("div", "tpmsCancel", el.view);
        tap(el.cancel, cancelRotation);
        el.set = make("div", "tpmsSet", el.view);
        var setIcon = make("img", "tpmsSetIcon", el.set);
        setIcon.src = BASE + "gear.png";
        el.setTxt = make("span", "tpmsSetTxt", el.set);
        tap(el.set, function () {
            if (state.panel) { state.panel = false; render(); return; }
            settingsOpen("main");
        });

        // The car's own button bar is hidden until this is pressed, as on the
        // Fuel Economy Monitor: the stock red ^ button, bottom left beside
        // the Back arc, document-relative like BACK_IMG (it is on the car's
        // rootfs). See "the button bar".
        el.umpShow = make("div", "tpmsUmpShow", document.body);
        el.umpShow.style.backgroundImage = "url(" + UMP_SHOW_IMG + ")";
        tap(el.umpShow, function () { ump.up = true; render(); });
        // While rotating: Cancel / Reset / Done, small, under the car, in the
        // stock dialog button's own picture - the bar would cover the rear
        // tyres the driver has to tap (owner, 15 Oct 2026).
        el.rotBar = make("div", "tpmsRotBar", el.view);
        el.rotBtn = {};
        var rb = [["cancel", cancelRotation], ["reset", resetMap], ["done", toggleRotate]];
        for (i = 0; i < rb.length; i++) {
            (function (id, fn) {
                var b = make("div", "tpmsRotBtn", el.rotBar);
                b.style.backgroundImage = "url(" + ROT_IMG + ".png)";
                b.addEventListener("mousedown", function () { if (!rot.saving) { rot.pressed = id; umpRender(); } }, false);
                b.addEventListener("mouseout", function () { if (rot.pressed === id) { rot.pressed = null; umpRender(); } }, false);
                tap(b, function () { rot.pressed = null; var r = fn(); if (r === false) { umpRender(); } return r; });
                el.rotBtn[id] = b;
            })(rb[i][0], rb[i][1]);
        }
        // Stock mouse events do not always announce touchActive. Capture
        // before the native bar's callbacks too, so opening by touch has
        // no commander highlight. Never consume the event.
        document.addEventListener("mousedown", rotationTouch, true);
        document.addEventListener("mouseup", function () {
            if (rot.pressed) { rot.pressed = null; if (state.rotating) { umpRender(); } }
        }, true);

        // Alerts panel, over the stage: the values to warn at.
        el.panel = make("div", "tpmsPanel", el.view);
        tap(el.panel);
        el.pTitle = make("div", "tpmsPTitle", el.panel);
        // Only characters the car's Tipperary font has (sim/check_glyphs.py):
        // U+2715 came out as an empty box on the car (12 Oct 2026).
        var pClose = make("div", "tpmsPClose", el.panel, "×");
        tap(pClose, function () { state.panel = false; render(); });
        el.rowLbl = {};
        el.rowVal = {};
        el.rowBox = {};
        for (var r = 0; r < CFG_ROWS.length; r++) {
            var row = make("div", "tpmsPRow", el.panel);
            row.style.top = (ROW_TOP + r * ROW_STEP) + "px";
            var key = CFG_ROWS[r];
            el.rowLbl[key] = make("div", "tpmsPLbl", row);
            var minus = make("div", "tpmsPStep tpmsMinus", row, "–");
            tap(minus, (function (k) { return function () { cfgStep(k, -1); }; })(key));
            el.rowVal[key] = make("div", "tpmsPVal", row);
            tap(el.rowVal[key], (function (k) { return function () { cfgClear(k); }; })(key));
            var plus = make("div", "tpmsPStep tpmsPlus", row, "+");
            tap(plus, (function (k) { return function () { cfgStep(k, 1); }; })(key));
            el.rowBox[key] = make("div", "tpmsPBox", row);
        }
        // The on/off switches: one row each, two buttons where the steppers are.
        el.swLbl = {};
        el.swOn = {};
        el.swOff = {};
        for (var sr = 0; sr < SW_ROWS.length; sr++) {
            (function (k, top) {
                var srow = make("div", "tpmsPRow tpmsPRow_" + k, el.panel);
                srow.style.top = top + "px";
                el.swLbl[k] = make("div", "tpmsPLbl", srow);
                el.swOn[k] = make("div", "tpmsPSeg", srow);
                tap(el.swOn[k], function () { setSwitch(k, true); });
                el.swOff[k] = make("div", "tpmsPSeg tpmsPSegOff", srow);
                tap(el.swOff[k], function () { setSwitch(k, false); });
            })(SW_ROWS[sr], ROW_TOP + (CFG_ROWS.length + sr) * ROW_STEP);
        }
        // Over CarPlay: Off / Warnings / Always, and Move (drag it into place).
        var cprow = make("div", "tpmsPRow tpmsPRow_cp", el.panel);
        cprow.style.top = (ROW_TOP + (CFG_ROWS.length + SW_ROWS.length) * ROW_STEP) + "px";
        el.cpLbl = make("div", "tpmsPLbl tpmsPLblCp", cprow);
        el.cpSeg = {};
        var cpopts = ["off", "warn", "on"];
        for (var co = 0; co < cpopts.length; co++) {
            (function (m, i) {
                el.cpSeg[m] = make("div", "tpmsPSeg tpmsPCp", cprow);
                el.cpSeg[m].style.left = (172 + i * 102) + "px";
                tap(el.cpSeg[m], function () { setCp(m); });
            })(cpopts[co], co);
        }
        el.cpMove = make("div", "tpmsPSeg tpmsPCp tpmsPCpMove", cprow);
        el.cpMove.style.left = (172 + 3 * 102) + "px";
        tap(el.cpMove, placeStart);
        el.pFoot = make("div", "tpmsPFoot", el.panel);
        el.pCredit = make("div", "tpmsPCredit", el.panel, "dangkhoa116");
        el.pFeed = make("div", "tpmsPFeed", el.panel);
        // Interface skin, next to the panel title: the simple silhouette
        // (default) or the see-through 2D-but-3D illustration.
        el.pSkin = make("div", "tpmsPUnit tpmsPSkin", el.panel);
        var skSimple = make("span", "tpmsPUnitBtn", el.pSkin);
        tap(skSimple, function () { setSkin("simple"); });
        var skXray = make("span", "tpmsPUnitBtn", el.pSkin);
        tap(skXray, function () { setSkin("xray"); });
        // Viewing direction for the x-ray car, on its own line under the skin.
        el.pView = make("div", "tpmsPUnit tpmsPView", el.panel);
        var vopts = ["top", "front"];
        for (var vo = 0; vo < vopts.length; vo++) {
            (function (vv) {
                var c = make("span", "tpmsPUnitBtn", el.pView);
                c.setAttribute("data-v", vv);
                tap(c, function () { setView(vv); });
            })(vopts[vo]);
        }
        // Units, on the second line: kPa / psi / bar and °C / °F.
        el.pUnit = make("div", "tpmsPUnit", el.panel);
        var uopts = ["kPa", "psi", "bar"];
        for (var q = 0; q < uopts.length; q++) {
            (function (uu) {
                var c = make("span", "tpmsPUnitBtn", el.pUnit, uu);
                tap(c, function () { setUnit(uu); });
            })(uopts[q]);
        }
        make("span", "tpmsPUnitSep", el.pUnit);
        var topts = ["C", "F"];
        for (q = 0; q < topts.length; q++) {
            (function (tu) {
                var c = make("span", "tpmsPUnitBtn", el.pUnit, "\u00b0" + tu);
                tap(c, function () { setTUnit(tu); });
            })(topts[q]);
        }
        // Tapping the stage outside the panel closes it.
        tap(el.stage, function () {
            if (!state.panel) { return false; }
            state.panel = false;
            render();
        });

        // The box over CarPlay, and the layer that moves it (Settings > Move).
        // The layer covers the whole screen; a press anywhere puts the box
        // there, a drag carries it, and Done keeps the spot.
        el.cpEdit = make("div", "tpmsCpEdit", document.body);
        el.cpHint = make("div", "tpmsCpHint", el.cpEdit);
        el.cpDone = make("div", "tpmsCpBtn", el.cpEdit);
        tap(el.cpDone, function () { placeEnd(true); });
        el.cpUndo = make("div", "tpmsCpBtn tpmsCpUndo", el.cpEdit);
        tap(el.cpUndo, function () { placeEnd(false); });
        // Like the home widget, smaller: a title line with the unit, then
        // each tyre's short name, pressure and temperature where it sits.
        // In its frame (above the Move layer), CP_PAD around it for the
        // shadow; the layer stays in the HMI's page.
        fr.cp = frameMk("cp", 10011);
        el.cp = make("div", fr.cp ? "tpmsCp tpmsInFrame" : "tpmsCp", fr.cp ? fr.cp.doc.body : document.body);
        el.cpTitle = make("div", "tpmsCpTitle", el.cp);
        el.cpVal = {};
        el.cpPos = {};
        el.cpCell = {};
        for (i = 0; i < TYRES.length; i++) {
            k = TYRES[i];
            el.cpCell[k] = make("div", "tpmsCpCell tpmsCpCell_" + k, el.cp);
            el.cpPos[k] = make("div", "tpmsCpPos", el.cpCell[k]);
            el.cpVal[k] = make("div", "tpmsCpVal", el.cpCell[k]);
        }
        var nodes = [el.cpEdit, el.cp];
        for (i = 0; i < nodes.length; i++) {
            nodes[i].addEventListener("mousedown", placeDown, false);
            nodes[i].addEventListener("mousemove", placeMove, false);
            nodes[i].addEventListener("mouseup", placeUp, false);
            nodes[i].addEventListener("click", function (e) { if (state.placing) { e.stopPropagation(); } }, false);
        }
        // pressed in the frame, the rest of the drag is heard there
        if (fr.cp) {
            fr.cp.doc.addEventListener("mousemove", placeMove, false);
            fr.cp.doc.addEventListener("mouseup", placeUp, false);
        }

        // Home-screen widget: the four pressures at a glance, top-left of the
        // wheel in the HMI's own card/button style; the button opens the
        // tyre screen. Compact 2x2 grid -- the corner left of the wheel ring
        // is the only clear space on the home screen. In its frame, which
        // sits where the widget did (HOME_X, HOME_Y).
        fr.home = frameMk("home", 10000);
        el.home = make("div", fr.home ? "tpmsHome tpmsInFrame" : "tpmsHome", fr.home ? fr.home.doc.body : document.body);
        el.homeTitle = make("div", "tpmsHomeTitle", el.home, "TPMS");
        el.homeVal = {};
        el.homePos = {};
        for (i = 0; i < TYRES.length; i++) {
            k = TYRES[i];
            var hcell = make("div", "tpmsHomeCell", el.home);
            el.homePos[k] = make("div", "tpmsHomePos", hcell, k.toUpperCase());
            el.homeVal[k] = make("div", "tpmsHomeVal", hcell);
        }
        el.homeBtn = make("div", "tpmsHomeBtn", el.home);
        tap(el.homeBtn, function () { show(true, true); });

        // Home has no Back arc of its own (12 Oct 2026, on the car: opened
        // from the widget, the screen had no way out but the Home key). So a
        // screen opened from Home brings the stock one: the HMI's own button
        // image (LeftBtnCtrl, 94x416 at 0,64), with the view over its right
        // edge exactly as on the Applications list. Document-relative, like
        // SBN_ICON: it is on the car's rootfs, not in the add-on.
        var BACK_IMG = "common/controls/LeftBtn/images/BtnLeft_";
        el.back = make("div", "tpmsBack", document.body);
        el.back.style.backgroundImage = "url(" + BACK_IMG + "En.png)";
        el.back.addEventListener("mousedown", function () {
            el.back.style.backgroundImage = "url(" + BACK_IMG + "Hit.png)";
        }, false);
        el.back.addEventListener("mouseout", function () {
            el.back.style.backgroundImage = "url(" + BACK_IMG + "En.png)";
        }, false);
        tap(el.back, function () {
            el.back.style.backgroundImage = "url(" + BACK_IMG + "En.png)";
            tyreBack();
        });

        // Commander knob: keep it off the hidden list while the screen is open.
        // Back goes on to the HMI, whose "goBack" comes to hookKnob, which
        // closes us (and not the list under us) - except on Home, where it
        // has nowhere to go: there it closes us here.
        function keys(e) {
            if (!state.open || nat.layer) { return; }
            var back = (e.keyCode || e.which) === KEY_BACK;
            if (state.placing) {             // Back leaves Move, as its Cancel
                e.stopPropagation();
                e.preventDefault();
                if (back && e.type === "keyup") { placeEnd(false); }
                return;
            }
            if (umpKnobOn()) { return; }       // Multicontroller.js, then umpKnob
            if (back && !fromHome()) { return; }
            e.stopPropagation();
            e.preventDefault();
            if (back && e.type === "keyup") { tyreBack(); }
        }
        window.addEventListener("keydown", keys, true);
        window.addEventListener("keyup", keys, true);
    }

    // open: true / false; fade: as the HMI changes screens (see "motion"),
    // else at once (the HMI is changing screens itself)
    function show(open, fade) {
        if (state.placing) { placeEnd(false); }
        var was = state.open, under = scr.under;
        natClose();
        fxEnd("all");
        scr.hold = scr.leaving = false;
        scr.under = null;
        state.open = open;
        state.rotating = false;
        state.pick = null;
        state.panel = false;
        if (open) { state.openedAt = where(); ackProblems(); scanStop(); scan.at = new Date().getTime(); }
        ump.up = false;
        if (open && !was && fade) {
            scr.under = stockTmplt();
            if (scr.under) {
                scr.hold = true;
                // under ours from 600 ms on, so it may come back then
                fxRun(scr.under, "Transitions_fadeOut_0_300", 650);
                setTimeout(function () {
                    if (!scr.hold) { return; }
                    scr.hold = false;
                    scan.at = new Date().getTime();
                    render();
                    fxTyres("tpmsFxIn", 300);
                }, 300);
            }
        } else if (!open && was && fade) {
            scr.leaving = true;
            // gone at 300 ms; the classes come off after, while hidden
            fxTyres("Transitions_fadeOut_0_300", 350);
            setTimeout(function () { if (scr.leaving) { scr.leaving = false; render(); } }, 300);
            if (under && under === stockTmplt()) { fxRun(under, "Transitions_fadeIn_200_200", 400); }
        }
        render();
    }
    // Back on the tyre screen (the Back arc, the knob's Back key): the bar
    // down if it is up, out of rotating, else back to where it was opened,
    // as Fuel Economy goes back to the Applications list.
    function tyreBack() {
        if (state.rotating) {
            if (rot.saving) { return false; }
            if (state.pick) { state.pick = null; state.note = ""; state.noteUntil = 0; render(); return; }
            return cancelRotation();
        }
        if (ump.up) { ump.up = false; render(); return; }
        show(false, true);
    }

    // The scanning ring (owner, 13 Oct 2026: keep it, but never let it stop
    // halfway round). It spins while waiting; when the data comes it runs on
    // to the end of the turn it is on, fading over the last FADE_MS, and goes
    // at 0 degrees - where every turn starts. Its CSS animation restarts
    // whenever it, or the screen, is shown again, so that moment is the
    // phase: scan.at.
    var SCAN_MS = 2400, FADE_MS = 300;
    var scan = { on: false, at: 0, timers: [], fading: false };
    function scanClass() {
        putC(el.scan, "tpmsScan" + (scan.on ? " tpmsScanOn" : "") + (scan.fading ? " tpmsScanFade" : ""));
    }
    function scanStop() {
        while (scan.timers.length) { clearTimeout(scan.timers.pop()); }
        scan.fading = false;
    }
    function scanTo(waiting) {
        if (!el.scan) { return; }
        if (!onScreen() || nat.covered) {   // hidden: no spin or run-out timers
            if (scan.on || scan.timers.length) {
                scanStop();
                scan.on = false;
                scanClass();
            }
            return;
        }
        var now = new Date().getTime();
        if (waiting) {
            if (scan.timers.length) { scanStop(); }   // waiting again: keep turning
            if (!scan.on) { scan.on = true; scan.at = now; }
        } else if (scan.on && !scan.timers.length) {
            var left = SCAN_MS - ((now - scan.at) % SCAN_MS);
            if (left < FADE_MS + 50) { left += SCAN_MS; }   // too late in this turn to fade: the next
            scan.timers.push(setTimeout(function () { scan.fading = true; scanClass(); }, left - FADE_MS));
            scan.timers.push(setTimeout(function () {
                scan.timers = [];
                scan.fading = false;
                scan.on = false;
                scanClass();
            }, left));
        }
        scanClass();
    }

    function fromHome() { return (state.open || scr.leaving) && state.openedAt === "system/HomeScreen"; }

    // ------------------------------------------------------------ moving the CarPlay box
    var drag = null;
    function placeStart() {
        state.placeNat = !!nat.layer;        // which settings screen to come back to
        natClose();
        state.placing = true;
        state.placeFrom = [CPX, CPY];
        state.panel = false;
        drag = null;
        render();
    }
    function placeEnd(keep) {
        if (!state.placing) { return; }
        state.placing = false;
        drag = null;
        if (!keep && state.placeFrom) {
            CPX = state.placeFrom[0];
            CPY = state.placeFrom[1];
        } else if (keep) {
            prefLocal.cpos = true;
            try {
                window.localStorage.setItem("tpms.cpx", String(CPX));
                window.localStorage.setItem("tpms.cpy", String(CPY));
            } catch (e) { /* this session only */ }
            cfgSave();
        }
        state.placeFrom = null;
        if (state.open && state.placeNat) {  // back to Settings, on the CarPlay page
            render();
            settingsOpen("cp");
            return;
        }
        state.panel = state.open;
        render();
    }
    // Where the finger is, the box follows: grabbed where it was touched, or
    // centred on a touch outside it.
    function placeAt(e, start) {
        var p = screenXY(e), x = p.x, y = p.y;
        if (start) {
            var inside = x >= CPX && x < CPX + CP_W && y >= CPY && y < CPY + CP_H;
            drag = inside ? { dx: x - CPX, dy: y - CPY } : { dx: CP_W / 2, dy: CP_H / 2 };
        }
        if (!drag) { return; }
        CPX = cpClampX(x - drag.dx);
        CPY = cpClampY(y - drag.dy);
        cpPlace();
    }
    // the box where CPX/CPY say: its frame moved, or the box itself
    var CP_PAD = 10;
    function cpPlace() {
        if (fr.cp) { frameAt(fr.cp, CPX - CP_PAD, CPY - CP_PAD, CP_W + 2 * CP_PAD, CP_H + 2 * CP_PAD); return; }
        if (el.cp.style.left !== CPX + "px") { el.cp.style.left = CPX + "px"; }
        if (el.cp.style.top !== CPY + "px") { el.cp.style.top = CPY + "px"; }
    }
    function placeDown(e) {
        if (!state.placing) { return; }
        e.stopPropagation();
        e.preventDefault();
        placeAt(e, true);
    }
    function placeMove(e) {
        if (!state.placing || !drag) { return; }
        e.stopPropagation();
        e.preventDefault();
        placeAt(e, false);
    }
    function placeUp(e) {
        if (!state.placing) { return; }
        e.stopPropagation();
        drag = null;
    }

    // ------------------------------------------------------------ settings: the car's own controls
    // Settings as the car's own Settings screens draw theirs (owner, 15 Oct
    // 2026), the way the speedmap add-on does it: the HMI's list (List2Ctrl:
    // rows, two-way buttons, on/off boxes, radio dots, the +/- stepper of
    // Settings > Scheduled Maintenance, scrolling, knob focus), the Back arc
    // (LeftBtnCtrl) and the yes/no question (Dialog3Ctrl). Choices with more
    // than two values open a list one level down. These are new instances in
    // a layer of ours, the knob is routed to them only while it is open, and
    // no HMI object is changed. The panel drawn by this add-on (state.panel)
    // stays as the fallback if a control is missing.
    var LIST_JS = "common/controls/List2/js/List2Ctrl.js", LIST_CSS = "common/controls/List2/css/List2Ctrl.css";
    var nat = { layer: null, box: null, list: null, left: null, dialog: null, ask: null, page: "main",
                last: null, leftFocus: false, from: { row: 0, top: 0 }, loading: false, broken: false };

    // List2Ctrl comes with the first list screen opened since start-up, so
    // on Home it may not be loaded yet: load it the way the framework does.
    function natLoad(done) {
        if (typeof window.List2Ctrl === "function") { done(true); return; }
        var called = false;
        function finish() {
            if (called) { return; }
            called = true;
            done(typeof window.List2Ctrl === "function");
        }
        try {
            utility.loadCss(LIST_CSS);
            utility.loadScript(LIST_JS, null, finish);
        } catch (e) { finish(); return; }
        setTimeout(finish, 4000);
    }

    // The +/- stepper counts in whole steps of what is shown: tenths of a bar
    // (kept as kPa, so bar and kPa share it), whole psi, 5 °C. Back to bar /
    // °C for cfg, as cfgStep did.
    function stepDom(k) {
        var d = CFG_DEFS[k], v = cfg[k], r, mn, mx, s;
        if (v === null) {
            r = (state.data && state.data.limits) ? state.data.limits[k] : null;
            v = (typeof r === "number") ? r : d.dflt;
        }
        if (k === "temp") {
            mn = d.min; mx = d.max; s = Math.round(v / 5) * 5;
        } else if (UNIT === "psi") {
            mn = Math.ceil(d.min * PSI); mx = Math.floor(d.max * PSI); s = Math.round(v * PSI);
        } else {
            mn = Math.round(d.min * 100); mx = Math.round(d.max * 100); s = Math.round(v * 10) * 10;
        }
        s = Math.max(mn, Math.min(mx, s));
        return { v: s, min: mn, max: mx, inc: (k === "temp") ? 5 : (UNIT === "psi") ? 1 : 10,
                 label: fmtThr(k, fromStep(k, s)) };
    }
    function fromStep(k, s) {
        if (k === "temp") { return s; }
        return (UNIT === "psi") ? Math.round(s / PSI * 100) / 100 : s / 100;
    }
    function fmtThr(k, v) {
        if (typeof v !== "number") { return "--"; }
        return (k === "temp") ? fmtTD(v) + " " + tuLabel() : fmtPU(v) + puLabel();
    }
    function boxLimit(k) {
        var r = (state.data && state.data.limits) ? state.data.limits[k] : null;
        return (typeof r === "number") ? r : null;
    }
    function cpText(m) { return (m === "off") ? T.off : (m === "warn") ? T.cpWarn : T.cpOn; }

    // One page of the screen: its title and rows (List2Ctrl data items).
    // ------------------------------------------------------------ learning
    // Sensors that broadcast their own readings (no receiver box): the daemon
    // lists what it heard lately as data.json "near", and which sensor is at
    // each wheel as "learned"; Settings > TPMS devices picks them. A choice
    // shows at once (learnLocal) until the daemon has read it back.
    var TYRE_KEYS = ["fl", "fr", "rl", "rr"];
    var learnLocal = null;      // { map: {fl: id|null, ...}, until: ms }

    function learnedMap() {
        var d = state.data, m = {}, i, k;
        for (i = 0; i < TYRE_KEYS.length; i++) {
            k = TYRE_KEYS[i];
            m[k] = (d && d.learned && typeof d.learned[k] === "string") ? d.learned[k] : null;
        }
        if (learnLocal && new Date().getTime() < learnLocal.until) {
            for (k in learnLocal.map) { if (learnLocal.map.hasOwnProperty(k)) { m[k] = learnLocal.map[k]; } }
        }
        return m;
    }
    function learnWheel(id) {
        var m = learnedMap();
        for (var i = 0; i < TYRE_KEYS.length; i++) { if (m[TYRE_KEYS[i]] === id) { return TYRE_KEYS[i]; } }
        return null;
    }
    function learnFind(id) {
        var n = (state.data && state.data.near) || [];
        for (var i = 0; i < n.length; i++) { if (n[i] && n[i].id === id) { return n[i]; } }
        return null;
    }
    function learnName(o) {
        var tail = String(o.id || "").slice(-4).toUpperCase();
        return ((o.brand && o.brand !== "?") ? o.brand : T.unknownB) + " " + tail;
    }
    // heard ones and learned ones, by id (a steady order: the rows keep
    // their place while the signal levels move)
    function learnRows() {
        var n = (state.data && state.data.near) || [], m = learnedMap(), out = [], seen = {}, i, k, o;
        for (i = 0; i < n.length; i++) {
            o = n[i];
            if (!o || typeof o.id !== "string" || seen[o.id]) { continue; }
            seen[o.id] = true;
            out.push({ id: o.id, brand: o.brand, p: o.p, estimated: o.estimated, invalid: o.invalid, wheel: learnWheel(o.id) });
        }
        for (i = 0; i < TYRE_KEYS.length; i++) {
            k = TYRE_KEYS[i];
            if (m[k] && !seen[m[k]]) { seen[m[k]] = true; out.push({ id: m[k], brand: "?", p: null, wheel: k }); }
        }
        out.sort(function (a, b) { return a.id < b.id ? -1 : (a.id > b.id ? 1 : 0); });
        return out;
    }
    function learnCount() {
        var m = learnedMap(), n = 0;
        for (var i = 0; i < TYRE_KEYS.length; i++) { if (m[TYRE_KEYS[i]]) { n++; } }
        return n ? n + "/4" : "";
    }
    function learnSet(id, wheel) {
        var m = learnedMap(), at = learnWheel(id), path, k;
        if (wheel === "none") {
            if (!at) { return; }
            m[at] = null;
            path = "learn?w=" + at + "&id=-";
        } else {
            for (k in m) { if (m.hasOwnProperty(k) && m[k] === id) { m[k] = null; } }
            m[wheel] = id;
            path = "learn?w=" + wheel + "&id=" + id;
        }
        learnLocal = { map: m, until: new Date().getTime() + 8000 };
        cmdSend(path, function (ok) { if (ok === false) { learnLocal = null; note(T.saveFail); } render(); });
    }
    // BLE selection is deliberately boot-scoped. No new timer: watch()
    // refreshes the discovery page, and only while the page is visible.
    var bleUi = { rows: [], session: "", busy: false, at: 0, selected: null };
    function bt(vi, en) { return LANG === "vi" ? vi : en; }
    function bleSource(s) {
        return ({ auto: bt("Tự động", "Automatic"), discovery: bt("Chỉ quét BLE", "BLE scan only"),
            sensors: T.sensorGroup, gatt: bt("Bộ đã chọn", "Saved device"), invalid: T.invalid,
            unknown: T.noData })[s] || s;
    }
    function bleStatus(b) {
        if (b.switching) { return bt("Đang chuyển nguồn…", "Switching source…"); }
        var labels = {
            scanning: bt("Đang quét", "Scanning"), search: bt("Đang tìm bộ đã lưu", "Searching for saved receiver"),
            gatt: bt("Kiểm tra GATT", "Checking GATT"), ambiguous: bt("Chọn rõ giao thức", "Choose a specific profile"),
            service: bt("Thiếu dịch vụ FFE0", "No FFE0 service"), profile: bt("Sai giao thức", "Profile mismatch"),
            descriptor: bt("Không bật được thông báo", "Cannot enable notifications"),
            invalid: bt("Cấu hình lỗi", "Invalid selection"), offline: T.noData, error: T.saveFail,
            discovery: bt("Lỗi GATT", "GATT error"), range: bt("Sai phạm vi GATT", "Invalid GATT range")
        };
        if (b.state === "live") { return bt("Đã nhận ", "Received ") + b.valid_wheels + bt("/4 bánh", "/4 wheels"); }
        return labels[b.state] || (b.wait >= 60 ? bt("Kiểm tra bộ thu hoặc cảm biến", "Check receiver or sleeping sensors") : T.waiting);
    }
    function bleRequest(op, body, cb) {
        var x = new XMLHttpRequest(), finished = false, timer;
        function done(result) {
            if (finished) { return; }
            finished = true;
            clearTimeout(timer);
            cb(result);
        }
        timer = setTimeout(function () { done(null); try { x.abort(); } catch (ignore) {} }, 4000);
        try {
            x.open(body ? "POST" : "GET", CMD + "ble/" + op, true);
            x.onreadystatechange = function () {
                if (x.readyState !== 4 || finished) { return; }
                var j = null;
                if ((x.status === 200 || x.status === 0) && x.responseText) { try { j = JSON.parse(x.responseText); } catch (ignore) {} }
                done(j);
            };
            x.send(body || null);
        } catch (e) { done(null); }
    }
    function bleBrowsing() {
        return nat.page === "bleScan" || nat.page === "blePick" || nat.page === "bleInfo";
    }
    function bleStop() {
        var rev = bleUi.scanRev;
        if (!rev || bleUi.posting) { return; }
        bleUi.scanRev = null;
        bleRequest("scan-now", "rev=" + rev + "&enable=0", function (answer) {
            if (!answer && nat.layer) { note(bt("Chưa xác nhận dừng quét", "Scan stop unconfirmed")); }
            poll();
        });
    }
    function bleOpen(from, rev) {
        var ui = bleUi;
        ui.origin = from;
        ui.scanRev = rev;
        ui.rows = []; ui.at = 0; ui.selected = null; ui.failed = false;
        ui.waiting = !!rev;
        natBuild("bleScan", 0, 0, "in"); bleRead();
    }
    function bleRead() {
        if (bleUi.busy || !nat.layer || nat.dialog || !bleBrowsing()) { return; }
        var now = new Date().getTime(), ui = bleUi;
        if (now >= ui.at && now - ui.at < 1000) { return; }
        ui.at = now;
        ui.busy = true;
        bleRequest("list", null, function (data) {
            ui.busy = false;
            if (bleUi !== ui || !nat.layer || !bleBrowsing() || ui.posting || nat.dialog) { return; }
            if (data && ui.scanRev && (!data.temporary || data.rev !== ui.scanRev)) {
                ui.scanRev = null;
                natBuild(ui.origin || "receivers", 0, 0, "out");
                note(bt("Đã kết thúc quét", "Scan ended")); poll(); return;
            }
            if (data && data.temporary) { ui.scanRev = data.rev; }
            ui.waiting = !!(data && data.switching);
            ui.failed = !data;
            var i, byId = {}, rows = data && data.rows ? data.rows : [], ordered = [];
            if (data && data.session !== ui.session) {
                ui.rows = []; ui.selected = null; ui.session = data.session;
            }
            for (i = 0; i < rows.length; i++) { byId[rows[i].id] = rows[i]; }
            for (i = 0; i < ui.rows.length; i++) {
                var old = ui.rows[i];
                if (byId[old.id]) { ordered.push(byId[old.id]); delete byId[old.id]; }
                else if (ui.selected === old.id) { old.save = false; old.expired = true; ordered.push(old); }
            }
            rows.sort(function (a, b) {
                return (a.hint === "-" ? 1 : 0) - (b.hint === "-" ? 1 : 0) || b.rssi - a.rssi;
            });
            for (i = 0; i < rows.length; i++) { if (byId[rows[i].id]) { ordered.push(rows[i]); } }
            ui.rows = ordered;
            ui.rev = data && data.rev;
            natRender();
        });
    }
    function bleConfirm(op, fields, message, rev) {
        var page = nat.page, layer = nat.layer, ui = bleUi, confirmed = false, snapshot;
        if (ui.posting || nat.dialog) { return; }
        // Bind the confirmation to the selection at prompt time. A fast tap
        // may arrive before the snapshot. Send exactly once in either order.
        function submit() {
            if (!confirmed || snapshot === undefined) { return; }
            if (bleUi !== ui || nat.layer !== layer || nat.page !== page) { ui.posting = false; return; }
            function finish(ok, live) {
                ui.posting = false;
                if (ok && op === "scan-now" && fields === "enable=1") {
                    if (nat.layer === layer && nat.page === page && ok.temporary) { bleOpen(page, ok.rev); }
                    else { bleRequest("scan-now", "rev=" + ok.rev + "&enable=0", poll); }
                    return;
                }
                if (nat.layer !== layer) { return; }
                if (!ok) { note(T.saveFail); return; }
                ui.scanRev = null;
                if (nat.page === page && page !== "receivers") {
                    natBuild(page === "learnw" ? "sensors" : "receivers", 0, 0, "out");
                }
                note(live ? bt("Đang chuyển nguồn…", "Switching source…") :
                    fields === "enable=0" ? bt("Đã hủy lịch quét", "Scan cancelled") : T.pendingRestart);
                poll();
            }
            if (!snapshot || !snapshot.rev || (rev && snapshot.rev !== rev)) { finish(false); return; }
            bleRequest(op, "rev=" + snapshot.rev + "&" + fields, function (answer) {
                bleRequest("list", null, function (after) {
                    finish(answer && after && answer.rev === after.rev && after, answer && answer.runtime);
                });
            });
        }
        natAsk(message, function () { ui.posting = true; confirmed = true; submit(); }, "ble");
        bleRequest("list", null, function (before) { snapshot = before; submit(); });
    }
    function bleRow(text, label, action) {
        return { itemStyle: label ? "style06" : "style01", text1: text, label1: label || "", labelWidth: "wide",
                 appData: action || "none", disabled: !action, hasCaret: !!action };
    }
    function bleName(o) {
        var i, name = o.name || bt("Không tên", "Unnamed"), suffix = "…" + o.suffix.toUpperCase();
        for (i = 0; i < bleUi.rows.length; i++) {
            if (bleUi.rows[i].id !== o.id && bleUi.rows[i].suffix === o.suffix) {
                suffix += " #" + o.id; break;
            }
        }
        // Keep the distinguishing suffix visible even for long names.
        return (name.length > 10 ? name.slice(0, 9) + "…" : name) + " · " + suffix;
    }
    function blePage(page, b) {
        var rows = [], ids = [], ui = bleUi, o, i, profiles = ["auto", "icar", "thaco", "tw50"];
        var title = bt("Chọn thiết bị BLE", "Choose BLE device"), details = page === "bleInfo";
        if (page === "bleDiagnostics") {
            title = bt("Chẩn đoán", "Diagnostics");
            rows.push(bleRow(bt("Quay lại", "Back"), "", { ble: "back" }));
            if (!b.saved) {
                rows.push(bleRow(bt("Chưa lưu bộ thu", "No saved receiver")));
            } else if (b.runtime && b.hold) {
                rows.push(bleRow(bleStatus(b)));
            } else if (b.hold && b.state !== "error" && b.state !== "invalid") {
                rows.push(bleRow(bt("Khởi động lại xe để dùng bộ đã lưu", "Restart the car to use the saved receiver")));
            } else {
                rows.push(bleRow(bleStatus(b)));
                if (b.active === "gatt" && typeof b.accepted === "number" && typeof b.rejected === "number") {
                    rows.push(bleRow(bt("Số đo hợp lệ", "Accepted readings"), String(b.accepted)));
                    rows.push(bleRow(bt("Số đo bị loại", "Rejected readings"), String(b.rejected)));
                }
            }
            rows.push(bleRow(bt("Xuất nhật ký bằng mục Log trên USB", "Export diagnostics from the USB Log menu")));
        } else if (page === "bleScan") {
            rows.push(bleRow(ui.scanRev ? bt("Dừng quét", "Stop scan") : bt("Quét lại", "Scan again"), ui.rows.length ?
                ui.rows.length + bt(" thiết bị", ui.rows.length === 1 ? " device" : " devices") : "", { ble: ui.scanRev ? "back" : "refresh" }));
            if (ui.failed) { rows.push(bleRow(bt("Không đọc được danh sách", "Cannot load devices"))); }
            else if (ui.waiting) { rows.push(bleRow(bt("Đang chuyển sang quét…", "Starting scan…"))); }
            else if (!ui.rows.length) {
                rows.push(bleRow(b.rounds ? bt("Chưa thấy bộ thu", "No receiver heard yet") : bleStatus(b)));
                rows.push(bleRow(bt("Kiểm tra nguồn và ngắt app điện thoại", "Check power and disconnect the phone app")));
            }
            for (i = 0; i < ui.rows.length; i++) {
                o = ui.rows[i]; ids.push(o.id);
                rows.push(bleRow(bleName(o), o.expired ? bt("Đã hết hạn", "Expired") :
                    o.hint === "B" ? "70mai?" : o.hint === "S" ? bt("Cảm biến", "Sensor") :
                    o.save ? o.rssi + " dBm" : bt("Chỉ xem", "View only"), { ble: "pick", id: o.id }));
            }
        } else {
            if (page === "bleSaved") {
                title = bt("Bộ đã lưu", "Saved receiver");
                if (b.saved) {
                    title += " · …" + b.saved.suffix.toUpperCase();
                    rows.push(bleRow(bt("Chẩn đoán", "Diagnostics"), "", { ble: "diagnose" }));
                } else {
                    profiles = [];
                    rows.push(bleRow(bt("Quay lại", "Back"), "", { ble: "back" }));
                }
            } else {
                for (i = 0; i < ui.rows.length; i++) { if (ui.rows[i].id === ui.selected) { o = ui.rows[i]; break; } }
                if (o) { title = bleName(o); }
                if (!o || o.expired || details || !o.save) {
                    profiles = [];
                    if (!o || o.expired) {
                        rows.push(bleRow(bt("Thiết bị đã hết hạn", "Device expired")));
                    } else if (!details && (o.hint === "B" || o.hint === "S")) {
                        rows.push(bleRow(o.hint === "B" ? "70mai" : T.sensorGroup, "", o.hint === "B" ? "receivers" : "sensors"));
                    } else if (!details) {
                        rows.push(bleRow(o.type === "private" ? bt("Địa chỉ thay đổi", "Private address") :
                            bt("Không thể lưu kết nối", "Cannot save this connection")));
                    }
                    rows.push(bleRow(bt("Quay lại", "Back"), "", { ble: "back" }));
                    if (o && !o.expired && details) {
                        rows.push(bleRow(bt("Tín hiệu", "Signal"), o.rssi + " dBm · " + o.age + " s"));
                        rows.push(bleRow(bt("Loại địa chỉ", "Address type"), o.type));
                        rows.push(bleRow(bt("Có thể kết nối", "Connectable"), o.connectable ? T.yes : T.no));
                        rows.push(bleRow(bt("UUID quảng bá", "Advertised UUID"), o.services || bt("Chưa thấy", "None seen")));
                    }
                }
            }
            for (i = 0; i < profiles.length; i++) {
                var code = profiles[i];
                rows.push(bleRow(i ? (code === "tw50" ? "VIETMAP TW50" : code.toUpperCase()) : bt("Tự nhận diện", "Detect profile"),
                    page === "bleSaved" && b.saved && b.saved.profile === code ? bt("Đã lưu", "Saved") :
                    code === "icar" || code === "tw50" ? T.receiverTrial : "",
                    { ble: "profile", profile: code }));
            }
            if (page === "blePick" && o && !o.expired) {
                rows.push(bleRow(bt("Chi tiết thiết bị", "Device details"), "", { ble: "info" }));
            }
            if (page === "bleSaved" && b.saved) {
                rows.push(bleRow(bt("Quên thiết bị", "Forget receiver"), "", { ble: "forget" }));
            }
        }
        return { title: title, items: rows, sig: page + "/" + !!ui.scanRev + "/" + ui.session + "/" + ids.join(",") + "/" +
            rows.length + "/" + title + "/" + (o && page === "blePick" ? o.hint : "") +
            "/" + (page === "bleSaved" && b.saved ? b.saved.profile : "") };
    }
    function bleAction(a) {
        var b = state.data && state.data.ble, ui = bleUi;
        if (!b || ui.posting) { return; }
        if (a.ble === "back") { natBack(); return; }
        if (a.ble === "info") { natBuild("bleInfo", 0, 0, "in"); return; }
        if (b.scan_next && a.ble !== "scan" && a.ble !== "diagnose" && a.ble !== "saved") {
            note(bt("Hủy lịch quét trước khi đổi bộ thu", "Cancel scheduled scan first")); return;
        }
        if (a.ble === "scan") {
            if (b.switching) { note(bleStatus(b)); return; }
            if (b.active === "discovery" && b.state !== "offline") {
                bleOpen(nat.page, ui.scanRev);
            } else if (b.scan_next) {
                bleConfirm("scan-next", "enable=0", bt("Hủy quét ở lần khởi động tới?", "Cancel scan on next start?"));
            } else if (b.runtime) {
                bleConfirm("scan-now", "enable=1", bt("Quét BLE ngay trong 2 phút? Tạm dừng số đo lốp. Nhấn Back để trở lại nguồn cũ.",
                    "Scan now for 2 minutes? Tyre readings pause. Press Back to restore the previous source."));
            } else {
                bleConfirm("scan-next", "enable=1", bt("Lần khởi động tới chỉ quét BLE, tạm ngừng số đo lốp. Tiếp tục?",
                    "Scan only on next start? Tyre readings will be unavailable for that drive."));
            }
        } else if (a.ble === "refresh") {
            ui.rows = []; ui.at = 0; ui.selected = null; bleRead();
        } else if (a.ble === "pick") {
            ui.selected = a.id;
            ui.from = { top: nat.list._topItem || 0 };
            natBuild("blePick", 0, 0, "in");
        } else if (a.ble === "saved") { natBuild("bleSaved", 0, 0, "in"); }
        else if (a.ble === "diagnose") { natBuild("bleDiagnostics", 0, 0, "in"); }
        else if (a.ble === "forget") {
            bleConfirm("forget", "confirm=1", bt("Quên bộ thu và trở về tự động?", "Forget this receiver and return to automatic mode?"));
        } else if (a.ble === "profile") {
            var pick = nat.page === "blePick";
            if (pick && (!ui.rev || !ui.selected)) { note(T.saveFail); return; }
            bleConfirm(pick ? "select" : "profile", (pick ? "session=" + ui.session + "&id=" + ui.selected + "&" : "") +
                "profile=" + a.profile, b.runtime ? bt("Thay nguồn và các gán bánh đã lưu? Chỉ kết nối bộ này từ bây giờ.",
                "Replace source and wheel assignments? Connect only to this receiver now.") : bt("Thay nguồn và các gán bánh đã lưu? Chỉ kết nối bộ này sau khi khởi động lại.",
                "Replace the source and wheel assignments? Connect only to this receiver after restart."), pick ? ui.rev : null);
        }
    }

    function natPage(page) {
        var p = { title: T.set, items: [] }, i, o;
        if (page === "bleScan" || page === "blePick" || page === "bleInfo" || page === "bleSaved" || page === "bleDiagnostics") {
            return blePage(page, (state.data && state.data.ble) || {});
        }
        if (page === "main") {
            for (i = 0; i < CFG_ROWS.length; i++) {
                o = CFG_ROWS[i];
                p.items.push({ itemStyle: "style06", text1: T[o + "Row"], appData: o, hasCaret: true, labelWidth: "wide",
                               label1: (cfg[o] !== null) ? fmtThr(o, cfg[o]) : T.box });   // its value: one level down
            }
            p.items.push(
                { itemStyle: "style06", text1: T.unitRow, label1: UNIT, appData: "unit", hasCaret: true },
                { itemStyle: "style10", text1: T.tunitRow, button1: "\u00b0C", button2: "\u00b0F",
                  value: (TUNIT === "F") ? 2 : 1, appData: "tunit", hasCaret: false },
                // a list one level down: "Xuyên thấu" does not fit a row button
                { itemStyle: "style06", text1: T.skinRow, label1: (SKIN === "xray") ? T.skinXray : T.skinSimple,
                  appData: "skin", hasCaret: true },
                // only the x-ray car has a front view: greyed, not hidden, on the simple one
                { itemStyle: "style10", text1: T.viewRow, button1: T.viewTop, button2: T.viewFront,
                  value: (VIEW === "front") ? 2 : 1, disabled: SKIN !== "xray", appData: "view", hasCaret: false },
                { itemStyle: "styleOnOff", text1: T.homeRow, value: sw.home ? 1 : 2, appData: "home", hasCaret: false },
                { itemStyle: "styleOnOff", text1: T.notifyRow, value: sw.notify ? 1 : 2, appData: "notify", hasCaret: false },
                { itemStyle: "style06", text1: T.cpRow, label1: cpText(CP), appData: "cp", hasCaret: true },
                { itemStyle: "style06", text1: T.learnRow, label1: state.data && state.data.ble && state.data.ble.active !== "auto" ?
                    bleSource(state.data.ble.active) : trialName(state.data && state.data.src) || learnCount() || "THACO", appData: "learn", hasCaret: true },
                { itemStyle: "style06", text1: T.langRow, label1: T.langName, appData: "lang", hasCaret: true },
                { itemStyle: "style06", text1: T.aboutRow, label1: "", appData: "about", hasCaret: true },
                { itemStyle: "style01", text1: T.defaults, appData: "reset", hasCaret: false }
            );
        } else if (page === "low" || page === "high" || page === "temp") {
            var st = stepDom(page);
            p.title = T[page + "Row"];
            p.items = [
                { itemStyle: "styleOnOff", text1: T.useBox + " (" + fmtThr(page, boxLimit(page)) + ")",
                  value: (cfg[page] === null) ? 1 : 2, appData: { box: page }, hasCaret: false },
                { itemStyle: "styleStep", text1: T.ownVal, label1: "", label2: st.label, value: st.v,
                  min: st.min, max: st.max, increment: st.inc, appData: { step: page }, hasCaret: false }
            ];
        } else if (page === "unit") {
            p.title = T.unitRow;
            o = ["bar", "psi", "kPa"];
            for (i = 0; i < o.length; i++) {
                p.items.push({ itemStyle: "style03", image1: "radio", checked: UNIT === o[i], text1: o[i],
                               appData: { unit: o[i] }, hasCaret: false });
            }
        } else if (page === "skin") {
            p.title = T.skinRow;
            o = ["simple", "xray"];
            for (i = 0; i < o.length; i++) {
                p.items.push({ itemStyle: "style03", image1: "radio", checked: SKIN === o[i],
                               text1: (o[i] === "xray") ? T.skinXray : T.skinSimple, appData: { skin: o[i] }, hasCaret: false });
            }
        } else if (page === "cp") {
            p.title = T.cpRow;
            o = ["off", "warn", "on"];
            for (i = 0; i < o.length; i++) {
                p.items.push({ itemStyle: "style03", image1: "radio", checked: CP === o[i], text1: cpText(o[i]),
                               appData: { cp: o[i] }, hasCaret: false });
            }
            p.items.push({ itemStyle: "style01", text1: T.cpMoveRow, appData: "move", hasCaret: false });
        } else if (page === "lang") {
            p.title = T.langRow;
            o = ["en", "vi"];
            for (i = 0; i < o.length; i++) {
                p.items.push({ itemStyle: "style03", image1: "radio", checked: LANG === o[i], text1: TEXT[o[i]].langName,
                               appData: { lang: o[i] }, hasCaret: false });
            }
        } else if (page === "learn") {
            p.title = T.learnRow;
            p.items = [
                { itemStyle: "style06", text1: T.receiverGroup,
                  label1: state.data && state.data.ble && state.data.ble.active !== "auto" ?
                    bleSource(state.data.ble.active) : trialName(state.data && state.data.src) || (!(state.data && state.data.src) ? "THACO" : ""),
                  appData: "receivers", hasCaret: true },
                { itemStyle: "style06", text1: T.sensorGroup, label1: learnCount(),
                  appData: "sensors", hasCaret: true }
            ];
        } else if (page === "receivers") {
            p.title = T.receiverGroup;
            var receiver = state.data && state.data.receiver;
            var heard = (state.data && state.data.receivers) || [], listed = {}, rs = [], ri, company = {};
            for (ri = 0; ri < heard.length; ri++) {
                if (heard[ri] && typeof heard[ri].id === "string" && !listed[heard[ri].id]) {
                    listed[heard[ri].id] = true; rs.push(heard[ri].id);
                    if (typeof heard[ri].company_id === "number") { company[heard[ri].id] = ("0000" + heard[ri].company_id.toString(16).toUpperCase()).slice(-4); }
                }
            }
            if (receiver && !listed[receiver]) { rs.push(receiver); }
            rs.sort();
            p.sig = rs.join(",") + ":" + (receiver || "") + ":" + JSON.stringify(company) + ":" + !!(state.data && state.data.pending_restart);
            p.items.push({ itemStyle: "style03", image1: "radio", checked: !(state.data && state.data.src) || state.data.src === "icar" || state.data.src === "tw50",
                           text1: T.receiverDefault, appData: { receiver: "default" }, hasCaret: false });
            var b = state.data && state.data.ble;
            if (b) {
                p.sig += JSON.stringify([b.active, b.scan_next, b.saved, b.desired, b.hold, b.runtime, b.switching]);
                var automatic = p.items.pop(), scanning = b.active === "discovery";
                automatic.text1 = bt("Tự động kết nối", "Automatic connection");
                automatic.checked = b.desired === "auto";
                p.items.push(bleRow(b.scan_next ? bt("Hủy lịch quét", "Cancel scheduled scan") :
                    bt("Quét thiết bị BLE", "Scan BLE devices"), scanning || b.switching ? bleStatus(b) :
                        b.runtime ? bt("Quét ngay", "Scan now") : "", { ble: "scan" }));
                if (b.saved) {
                    p.items.push(bleRow(bt("Bộ đã lưu", "Saved receiver"), b.saved.profile.toUpperCase() +
                        " · …" + b.saved.suffix.toUpperCase(), { ble: "saved" }));
                }
                p.items.push(automatic);
                // The scan action already shows when this boot is scan-only.
                if (!scanning && (b.scan_next || b.hold || state.data.pending_restart)) {
                    p.items.push(bleRow(bt("Đang dùng", "Active"), b.hold && b.active === "gatt" ?
                        bt("Bộ trước đó", "Previous receiver") : bleSource(b.active)));
                } else if (!scanning && !b.hold && (b.active === "gatt" || b.active === "auto")) {
                    p.items.push(bleRow(bleStatus(b)));
                }
                if ((!b.runtime && (scanning || b.hold)) || b.scan_next || state.data.pending_restart) {
                    p.items.push(bleRow(bt("Sau khi khởi động lại", "After restart"), bleSource(b.scan_next ? "discovery" : b.desired)));
                }
            }
            for (ri = 0; ri < rs.length; ri++) {
                p.items.push({ itemStyle: "style03", image1: "radio", checked: receiver === rs[ri],
                               text1: "70mai? " + rs[ri].toUpperCase() + (company[rs[ri]] ? " · CID " + company[rs[ri]] : ""),
                               label1: T.receiverTrial, labelWidth: "wide", appData: { receiver: rs[ri] }, hasCaret: false });
            }
            if (!b && !rs.length) {
                p.items.push({ itemStyle: "style01", text1: T.receiverNone, disabled: true, appData: "none", hasCaret: false });
            }
            if (!b) {
                p.items.push({ itemStyle: "style01", text1: state.data && state.data.pending_restart ? T.pendingRestart : T.restartRequired, disabled: true, appData: "none", hasCaret: false });
                p.items.push({ itemStyle: "style01", text1: T.connectedLimit, disabled: true, appData: "none", hasCaret: false });
            } else if (b.active === "auto" && b.desired === "auto" && !b.scan_next) {
                p.items.push(bleRow(bt("Tự động chọn bộ thu tìm thấy đầu tiên", "Auto selects the first receiver found")));
            }
            if (!b || rs.length) {
                p.items.push({ itemStyle: "style01", text1: T.receiverTrialHint, disabled: true, appData: "none", hasCaret: false });
            }
        } else if (page === "sensors") {
            p.title = T.sensorGroup;
            p.sig = "";
            var rows = learnRows(), m = learnedMap(), any = false;
            b = state.data && state.data.ble;
            if (b && b.runtime && !b.scan_next && b.active !== "sensors" && b.active !== "discovery") {
                p.items.push(bleRow(bt("Quét thiết bị BLE", "Scan BLE devices"), bt("Quét ngay", "Scan now"), { ble: "scan" }));
                p.sig = "scan/";
            }
            for (i = 0; i < rows.length; i++) {
                o = rows[i];
                p.sig += o.id + ",";
                p.items.push({ itemStyle: "style06", text1: learnName(o) + (typeof o.p === "number" ? " \u00b7 " + tyrePressure(o) + puLabel() : ""),
                               label1: o.wheel ? T[o.wheel] : "", labelWidth: "wide", disabled: o.brand === "?" && !o.wheel,
                               appData: { near: o.id }, hasCaret: true });
            }
            for (i = 0; i < TYRE_KEYS.length; i++) { if (m[TYRE_KEYS[i]]) { any = true; } }
            if (!rows.length) {
                p.items.push({ itemStyle: "style01", text1: T.learnNone, disabled: true, appData: "none", hasCaret: false });
            }
            p.sig += ":learned=" + (any ? "1" : "0");
            if (!(b && b.runtime && rows.length)) {
                p.items.push({ itemStyle: "style01", text1: T.scanHint, disabled: true, appData: "none", hasCaret: false });
            }
            p.items.push({ itemStyle: "style01", text1: T.estimatedHint, disabled: true, appData: "none", hasCaret: false });
        } else if (page === "learnw") {
            // one sensor: which wheel it is at
            o = learnFind(nat.learnId) || { id: nat.learnId, brand: "?" };
            p.title = learnName(o);
            var at = learnWheel(nat.learnId), ks = TYRE_KEYS.concat(["none"]);
            for (i = 0; i < ks.length; i++) {
                p.items.push({ itemStyle: "style03", image1: "radio", checked: (at || "none") === ks[i],
                               text1: (ks[i] === "none") ? T.notUsed : T[ks[i]], appData: { wheel: ks[i] }, hasCaret: false });
            }
        } else if (page === "about") {
            p.title = T.aboutRow;
            p.items = [
                { itemStyle: "style06", text1: T.versionRow, label1: TPMS_VERSION, labelWidth: "wide",
                  appData: "none", hasCaret: false },
                { itemStyle: "style06", text1: T.boxRow, label1: fresh(state.data) ? T.ok : T.noData.split(" (")[0],
                  label1Warning: !fresh(state.data), labelWidth: "wide2", appData: "none", hasCaret: false },
                { itemStyle: "style06", text1: T.feedRow, label1: state.feed || "-", labelWidth: "wide",
                  appData: "none", hasCaret: false },
                { itemStyle: "style06", text1: T.authorRow, label1: "dangkhoa116", labelWidth: "wide",
                  appData: "none", hasCaret: false }
            ];
        }
        return p;
    }

    // dir: "in" a level down, "out" back up (the slides, see "motion"), else
    // in place
    var SLIDE = {
        "in": ["Transitions_slideOutLeftTmpltWithStatusLeftBtn_0_400", "Transitions_slideInRightTmpltWithStatusLeftBtn_0_400"],
        "out": ["Transitions_slideOutRightTmpltWithStatusLeftBtn_0_400", "Transitions_slideInLeftTmpltWithStatusLeftBtn_0_400"]
    };
    function natGone(list, box) {
        if (list) { try { list.cleanUp(); } catch (e) { /* gone with its div */ } }
        if (box && box.parentNode) { box.parentNode.removeChild(box); }
    }
    function natBuild(page, focus, top, dir) {
        var oldList = nat.list, oldBox = nat.box;
        nat.list = null;
        nat.box = make("div", "TemplateWithStatusLeft tpmsNatBox", nat.layer);
        nat.box.addEventListener("mousedown", natStepTap, true);
        if (oldBox && SLIDE[dir]) {
            fxRun(oldBox, SLIDE[dir][0], 400, function () { natGone(oldList, oldBox); });
            fxRun(nat.box, SLIDE[dir][1], 400);
        } else {
            if (oldBox) { fxEnd(oldBox); }
            natGone(oldList, oldBox);
        }
        nat.page = page;
        var p = natPage(page);
        nat.last = p.items;
        nat.sig = p.sig;
        // List2Ctrl keeps (and adds to) the objects it's given: give it copies
        var items = [];
        for (var i = 0; i < p.items.length; i++) {
            var it = {}, k;
            for (k in p.items[i]) { if (p.items[i].hasOwnProperty(k)) { it[k] = p.items[i][k]; } }
            items.push(it);
        }
        nat.list = new List2Ctrl("system", nat.box, "tpmsList", {
            titleConfiguration: "listTitle",
            title: { titleStyle: "style02", text1: p.title },
            smallItemText: true,
            dataList: { itemCountKnown: true, itemCount: items.length, items: items },
            focussedItem: focus || 0, scrollTo: top || 0,
            selectCallback: natSelect
        });
        if (nat.leftFocus) { nat.list.handleControllerEvent("lostFocus"); }
        else { nat.list.handleControllerEvent("acceptFocusInit"); }
    }

    // Bring the open page up to date (a setting, the receiver's limits, the
    // feed) without rebuilding it: through the list's own calls, and only
    // what changed since last time, so a value being changed right now is not
    // pushed back.
    function natRender() {
        if (!nat.layer || !nat.list || nat.dialog) { return; }
        var p = natPage(nat.page), was = nat.last, L = nat.list, i, k, a, b, redraw;
        if ((nat.page === "receivers" || nat.page === "sensors" || nat.page.indexOf("ble") === 0) && p.sig !== nat.sig) {
            var fi = 0;
            try { fi = L._getFocussedIndex(); } catch (e) { fi = 0; }
            if (nat.page === "bleScan" && was[fi] && was[fi].appData && was[fi].appData.id) {
                var oldId = was[fi].appData.id;
                fi = 0;
                for (i = 0; i < p.items.length; i++) { if (p.items[i].appData && p.items[i].appData.id === oldId) { fi = i; break; } }
            }
            natBuild(nat.page, Math.max(0, Math.min(fi, p.items.length - 1)), L._topItem || 0);
            return;
        }
        if (!was || was.length !== p.items.length) { return; }
        for (i = 0; i < p.items.length; i++) {
            a = was[i]; b = p.items[i]; redraw = false;
            for (k in b) {
                if (!b.hasOwnProperty(k) || k === "appData" || a[k] === b[k]) { continue; }
                if (k === "value" && b.itemStyle === "styleStep") {
                    // the stepper has usually moved itself already
                    if (L.dataList.items[i].value !== b.value) { L.dataList.items[i].value = b.value; redraw = true; }
                }
                else if (k === "value") { L.setToggleValue(i, b.value); }
                else if (k === "checked") { L.setCheckBox(i, b.checked); }
                else { L.dataList.items[i][k] = b[k]; redraw = true; }
            }
            if (redraw) { L.updateItems(i, i); }
        }
        nat.last = p.items;
    }

    // One level down, remembering where on this page it came from.
    function natGo(page, ctrl, still) {
        var i, f = 0;
        for (i = 0; i < nat.last.length; i++) { if (nat.last[i].appData === page) { break; } }
        nat.from = { row: (i < nat.last.length) ? i : 0,
                     top: (ctrl && typeof ctrl._topItem === "number") ? ctrl._topItem : 0 };
        var p = natPage(page);
        // focus starts on the current choice, or on the value on a limit page
        for (i = 0; i < p.items.length; i++) {
            if (p.items[i].image1 === "radio" && p.items[i].checked) { f = i; }
            if (p.items[i].itemStyle === "styleStep") { f = i; }
        }
        natBuild(page, f, 0, still ? null : "in");
    }

    function natSelect(ctrl, a, params) {
        if (!nat.layer || ctrl !== nat.list) { return; }   // a list sliding or fading away
        var v = params ? params.additionalData : null;
        if (a === "tunit") { setTUnit((v === 2) ? "F" : "C"); }
        else if (a === "view") { if (SKIN === "xray") { setView((v === 2) ? "front" : "top"); } else { render(); } }
        else if (a === "home" || a === "notify") { setSwitch(a, v === 1); }
        else if (a === "reset") { natAsk(T.resetAsk, resetAll, "main"); }
        else if (a === "move") { placeStart(); }
        else if (a === "unit" || a === "skin" || a === "cp" || a === "lang" || a === "about" ||
                 a === "low" || a === "high" || a === "temp" || a === "learn") { natGo(a, ctrl); }
        else if (a === "receivers" || a === "sensors") { natBuild(a, 0, 0, "in"); }
        else if (a && a.ble) { bleAction(a); }
        else if (a && a.receiver) {
            if (state.data && state.data.ble) {
                if (state.data.ble.scan_next) { note(bt("Hủy lịch quét trước", "Cancel scheduled scan first")); return; }
                if (a.receiver === "default" && state.data.ble.desired === "auto") { return; }
                bleConfirm(a.receiver === "default" ? "forget" : "source",
                    a.receiver === "default" ? "confirm=1" : "receiver=" + a.receiver,
                    bt("Thay nguồn và bỏ các gán bánh hiện tại?", "Replace this source and clear current wheel assignments?"));
                return;
            }
            var path = a.receiver === "default" ? "learn?clear=1" : "receiver?id=" + a.receiver;
            cmdSend(path, function (ok) {
                if (ok === false) { note(T.saveFail); }
                else { note(ok === true ? T.pendingRestart : T.restartRequired); setTimeout(poll, 3500); }
            });
        }
        else if (a && a.near) {
            var r;
            for (r = 0; r < nat.last.length; r++) { if (nat.last[r].appData && nat.last[r].appData.near === a.near) { break; } }
            nat.learnFrom = { row: r < nat.last.length ? r : 0, top: (ctrl && typeof ctrl._topItem === "number") ? ctrl._topItem : 0 };
            nat.learnId = a.near;
            var w = learnWheel(a.near), f = 4, ks = TYRE_KEYS, s;
            for (s = 0; s < ks.length; s++) { if (ks[s] === w) { f = s; } }
            natBuild("learnw", f, 0, "in");
        }
        else if (a && a.wheel) {
            if (state.data && state.data.ble && (state.data.ble.runtime || state.data.ble.active === "discovery" ||
                    state.data.ble.saved || state.data.ble.active === "gatt" || state.data.ble.desired === "70mai")) {
                var pos = a.wheel === "none" ? learnWheel(nat.learnId) : a.wheel;
                if (pos) { bleConfirm("source", "w=" + pos + "&id=" + (a.wheel === "none" ? "-" : nat.learnId),
                    state.data.ble.desired === "sensors" ? bt("Lưu vị trí cảm biến?", "Save sensor position?") :
                    bt("Dùng cảm biến rời thay bộ thu?", "Use individual sensors instead of the receiver?")); }
                return;
            }
            learnSet(nat.learnId, a.wheel);
            natBuild("sensors", nat.learnFrom ? nat.learnFrom.row : 0, nat.learnFrom ? nat.learnFrom.top : 0, "out");
        }
        else if (a && a.unit) { setUnit(a.unit); }
        else if (a && a.skin) { setSkin(a.skin); }
        else if (a && a.cp) { setCp(a.cp); }
        else if (a && a.lang) {
            setLang(a.lang);                     // every word changes: draw it again
            natBuild("lang", (a.lang === "vi") ? 1 : 0, 0);
        }
        else if (a && a.box) {
            if (v === 1) { cfgClear(a.box); }
            else { cfg[a.box] = fromStep(a.box, stepDom(a.box).v); cfgLocal[a.box] = true; cfgSave(); render(); }
        }
        else if (a && a.step && params && typeof params.value === "number") {
            cfg[a.step] = fromStep(a.step, params.value);
            cfgLocal[a.step] = true;
            cfgSave();
            render();
        }
    }

    // Defaults: asked first, as the car's Settings do (a full-screen
    // question over the status bar too). The language stays.
    function natAsk(text, onYes, back) {
        nat.askYes = onYes;
        nat.askBack = back || "main";
        nat.ask = make("div", "tpmsNatAsk", document.body);
        nat.dialog = new Dialog3Ctrl("system", nat.ask, "tpmsAsk", {
            contentStyle: "style02", fullScreen: true, text1: text,
            buttonConfig: { button1: { label: T.no, appData: "no" }, button2: { label: T.yes, appData: "yes" } },
            defaultSelectCallback: function (c, appData) { natAnswer(appData === "yes"); }
        });
        nat.dialog.handleControllerEvent("acceptFocusInit");
        fxRun(nat.ask, "Transitions_fadeIn_0_200", 200);
    }
    function natAnswer(yes) {
        natDrop(true);
        if (yes && nat.askYes) { nat.askYes(); }
        nat.askYes = null;
        if (nat.askBack === "ble") {
            if (nat.list) { nat.list.handleControllerEvent("acceptFocusInit"); }
            natRender(); return;
        }
        if (nat.askBack === "learn") { natBuild("learn", 0, 0); }
        else { natBuild("main", nat.last ? nat.last.length - 1 : 0, 99); }
    }
    function resetAll() {
        var i;
        for (i = 0; i < CFG_ROWS.length; i++) { cfg[CFG_ROWS[i]] = null; cfgLocal[CFG_ROWS[i]] = true; }
        for (i = 0; i < SW_ROWS.length; i++) { sw[SW_ROWS[i]] = true; swLocal[SW_ROWS[i]] = true; }
        UNIT = "bar"; TUNIT = "C"; SKIN = "simple"; VIEW = "top"; CP = "on"; CPX = CPX0; CPY = CPY0;
        var keep = { "tpms.unit": UNIT, "tpms.tunit": TUNIT, "tpms.skin": SKIN, "tpms.view": VIEW,
                     "tpms.cp": CP, "tpms.cpx": String(CPX), "tpms.cpy": String(CPY) };
        for (var k in keep) {
            if (keep.hasOwnProperty(k)) { try { window.localStorage.setItem(k, keep[k]); } catch (e) { /* this session only */ } }
        }
        prefLocal.unit = prefLocal.tunit = prefLocal.skin = prefLocal.view = prefLocal.cp = prefLocal.cpos = true;
        cfgSave();
        applySkin();
        render();
    }

    // Back (the arc, the knob's Back key): the question, then a page, then
    // the settings screen, back to the tyres.
    function natBack() {
        if (nat.dialog) { natAnswer(false); return; }
        if (nat.page === "bleDiagnostics") { natBuild("bleSaved", 0, 0, "out"); return; }
        if (nat.page === "bleInfo") {
            var pickRows = natPage("blePick").items;
            natBuild("blePick", pickRows.length - 1, 0, "out"); return;
        }
        if (nat.page === "blePick") {
            var focus = 0, i;
            for (i = 0; i < bleUi.rows.length; i++) {
                if (bleUi.rows[i].id === bleUi.selected) { focus = i + 1; break; }
            }
            natBuild("bleScan", focus, Math.min(focus, bleUi.from.top), "out"); bleUi.selected = null; return;
        }
        if (nat.page === "bleScan" || nat.page === "bleSaved") {
            if (nat.page === "bleScan") {
                bleStop(); natBuild(bleUi.origin || "receivers", 0, 0, "out"); return;
            }
            natBuild("receivers", 1, 0, "out"); return;
        }
        if (nat.page === "learnw") {
            natBuild("sensors", nat.learnFrom ? nat.learnFrom.row : 0, nat.learnFrom ? nat.learnFrom.top : 0, "out");
            return;
        }
        if (nat.page === "receivers" || nat.page === "sensors") {
            bleStop();
            natBuild("learn", nat.page === "receivers" ? 0 : 1, 0, "out"); return;
        }
        if (nat.page !== "main") { natBuild("main", nat.from.row, nat.from.top, "out"); return; }
        natClose(true);
        render();
    }

    function natOpen(page) {
        // built unseen: Presto paints while a long script runs, so the half
        // built layer showed at full strength, then dropped to the fade's
        // start (nothing) and the tyre screen came back before Settings faded
        // in - the flash on tapping Settings (17 Oct 2026)
        var L = nat.layer = make("div", "tpmsNat tpmsNatBuild", document.body);
        make("div", "CommonBgImg tpmsNatBg", L);
        make("div", "CommonRightChrome tpmsNatChrome", L);
        nat.box = null;
        nat.left = new LeftBtnCtrl("common", L, "tpmsBackArc", { selectCallback: function () { natBack(); } });
        nat.leftFocus = false;
        nat.from = { row: 0, top: 0 };
        natBuild("main", 0, 0);
        if (page && page !== "main") { natGo(page, nat.list, true); }
        L.classList.remove("tpmsNatBuild");
        // from the tyre screen: it fades out, Settings in (see "motion");
        // it stays faded until Settings covers it, and then it is not drawn
        // at all (nat.covered): an alarm's pulsing glows went on being painted
        // under the opaque Settings, and on the car's Presto that made the
        // whole screen stall (17 Oct 2026)
        if (onScreen()) {
            // the tyre screen stays faded out (fill-mode) until Settings has
            // really finished fading in over it; only then is it let go,
            // under an opaque layer, and no longer drawn
            var n = tyreNodes(), under = [];
            for (var i = 0; i < n.length; i++) {
                if (n[i] === el.title) { continue; }
                fxRun(n[i], "Transitions_fadeOut_0_300", 2000);
                under.push(n[i]);
            }
            fxRun(L, "Transitions_fadeIn_200_200", 400, function () {
                if (nat.layer !== L) { return; }
                nat.covered = true;
                render();
                for (var j = 0; j < under.length; j++) { fxEnd(under[j]); }
            }, true);
        } else {
            nat.covered = true;
        }
    }
    // The stepper's - and + show all the time (tpms.css) and step on the
    // first tap. Stock List2Ctrl hides them until a first tap has put the
    // row in its step mode (owner, 16 Oct 2026: "where did + and - go").
    // So a press on one puts the row in that mode first, then the list's own
    // hit test steps it. Touches land on the list's transparent active area,
    // not on the signs, so this compares the point with where they are. The
    // knob is unchanged: press, turn, press.
    function natStepTap(e) {
        var L = nat.list, signs, r, li, i, k;
        if (!L) { return; }
        signs = nat.box.querySelectorAll(".styleStep .plus, .styleStep .minus");
        for (k = 0; k < signs.length; k++) {
            r = signs[k].getBoundingClientRect();
            if (e.clientX < r.left || e.clientX > r.right || e.clientY < r.top || e.clientY > r.bottom) { continue; }
            for (li = signs[k].parentNode; li && li !== nat.box && !/\bListItem\b/.test(li.className || ""); li = li.parentNode) { /* up */ }
            if (!li || li === nat.box) { return; }
            i = parseInt(li.getAttribute("data-ref"), 10);
            try {
                if (!L._inSecondaryMulticontroller || L._currentSecondaryMulticontrollerItem !== i) {
                    L._setSecondaryMulticontroller(true, i);
                }
            } catch (err) { /* then the stock two taps */ }
            return;
        }
    }
    // the question away (fading, or at once)
    function natDrop(fade) {
        if (!nat.dialog) { return; }
        var dialog = nat.dialog, ask = nat.ask;
        nat.dialog = null; nat.ask = null;
        function gone() {
            try { dialog.cleanUp(); } catch (e) { /* gone with its div */ }
            if (ask && ask.parentNode) { ask.parentNode.removeChild(ask); }
        }
        if (fade && ask) { fxRun(ask, "Transitions_fadeOut_0_200", 200, gone); } else { if (ask) { fxEnd(ask); } gone(); }
    }
    // Settings away; fade: back to the tyre screen, which fades in (see "motion")
    function natClose(fade) {
        if (!nat.layer) { return; }
        bleStop();
        bleUi = { rows: [], session: "", busy: false, at: 0, selected: null };
        var layer = nat.layer, list = nat.list, box = nat.box, left = nat.left;
        natDrop(false);
        fxEndIn(layer);
        nat.layer = null; nat.box = null; nat.list = null; nat.left = null; nat.last = null; nat.page = "main";
        function gone() {
            natGone(list, box);
            if (left) { try { left.cleanUp(); } catch (e) { /* gone with the layer */ } }
            if (layer.parentNode) { layer.parentNode.removeChild(layer); }
        }
        if (fade && state.open) {
            fxRun(layer, "Transitions_fadeOut_0_300", 300, gone, true);
            var n = tyreNodes();
            for (var i = 0; i < n.length; i++) { if (n[i] !== el.title) { fxRun(n[i], "Transitions_fadeIn_300_300", 600); } }
        } else {
            fxEnd(layer);
            gone();
        }
        if (nat.covered) { nat.covered = false; render(); }   // drawn again, under its fade-in
    }

    // Settings, on the car's controls if they are all there, else the panel.
    function settingsOpen(page) {
        state.rotating = false;
        state.pick = null;
        if (window.TPMS_NATIVE === false || nat.broken ||
                typeof window.LeftBtnCtrl !== "function" || typeof window.Dialog3Ctrl !== "function") {
            state.panel = true;
            render();
            return;
        }
        if (nat.layer || nat.loading) { return; }
        nat.loading = true;
        render();
        natLoad(function (ok) {
            nat.loading = false;
            if (!state.open || state.placing) { return; }     // closed meanwhile
            if (ok) {
                try { natOpen(page); render(); return; } catch (e) { natClose(); nat.broken = true; }
            }
            state.panel = true;
            render();
        });
    }

    // The knob and Back key go to our controls while the screen is open,
    // the same way Common hands them to a screen's template and Back arc.
    function natKnob(ev, first) {
        if (ev === "goBack") { natBack(); return; }
        if (first) { return; }
        var t = nat.dialog || nat.list, r;
        if (!t) { return; }
        if (ev === "touchActive" || ev === "controllerActive") {
            nat.left.handleControllerEvent(ev);
            t.handleControllerEvent(ev);
            return;
        }
        if (nat.leftFocus) {
            r = nat.left.handleControllerEvent(ev);
            if (r === "giveFocusRight" && t.handleControllerEvent("acceptFocusFromLeft") === "consumed") {
                nat.left.handleControllerEvent("lostFocus");
                nat.leftFocus = false;
            }
            return;
        }
        r = t.handleControllerEvent(ev);
        if (r === "giveFocusLeft") {
            nat.left.handleControllerEvent("acceptFocusFromRight");
            t.handleControllerEvent("lostFocus");
            nat.leftFocus = true;
        }
    }
    function hookKnob() {
        var c = window.framework && framework.common;
        if (!c || typeof c.handleControllerEvent !== "function") { return false; }
        if (c._tpmsKnob) { return true; }
        var origKnob = c.handleControllerEvent;
        c.handleControllerEvent = function (ev, first) {
            if (ev === "touchActive") { rot.controller = false; }
            else if (/^(controllerActive|cw|ccw|up|down|left|right|select)(Start)?$/.test(ev)) { rot.controller = true; }
            if (nat.layer) {
                try { natKnob(ev, first); } catch (e) { /* keep the knob alive */ }
                return;
            }
            if (state.open && state.rotating) { rotationKnob(ev, first); return; }
            // Back on the tyre screen closes it, back on the list it was
            // opened from (as Fuel Economy's does), not the list too
            if (ev === "goBack" && state.open && !state.placing) {
                try { tyreBack(); } catch (e) { show(false); }
                return;
            }
            if (umpKnobOn()) {
                var r = null;
                try { r = umpKnob(ev, first); } catch (e) { r = null; }
                if (r !== "pass") { return; }
            }
            return origKnob.apply(this, arguments);
        };
        // the TUI's own Back / left key comes through here too
        var origLeft = c._leftBtnSelectEvent;
        if (typeof origLeft === "function") {
            c._leftBtnSelectEvent = function () {
                if (nat.layer) { natBack(); return; }
                if (state.open && !state.placing) { tyreBack(); return; }
                return origLeft.apply(this, arguments);
            };
        }
        c._tpmsKnob = true;
        return true;
    }

    // ------------------------------------------------------------ the button bar
    // The tyre screen's buttons are the car's own button bar (Ump3Ctrl), the
    // way the Fuel Economy Monitor has it (owner, 15 Oct 2026): hidden until
    // the red ^ is pressed, then Hide / Rotate tyres / Settings, each name
    // in the stock tooltip (no Language: that is in Settings, owner, 16 Oct
    // 2026). While rotating the bar is away and the screen has Cancel /
    // Reset / Done under the car instead. Hide and Settings are the car's own
    // icons (common/images/icons); Rotate is drawn by make-icons.py in their
    // style. The layer has no height, so only the bar itself takes
    // touches; retracted, the bar is below the screen. The add-on's own text
    // buttons stay as the fallback (window.TPMS_NATIVE = false, or no Ump3Ctrl).
    var UMP_JS = "common/controls/Ump3/js/Ump3Ctrl.js", UMP_CSS = "common/controls/Ump3/css/Ump3Ctrl.css";
    var UMP_SHOW_IMG = "apps/ecoenergy/controls/FuelConsumption/images/AdjustBtn3_Focus.png";
    var ROT_IMG = "common/controls/Dialog3/images/Dialog_4Btn";
    var ump = { ctrl: null, layer: null, up: false, shownUp: null, set: "", loading: false, broken: false };

    function umpOn() { return window.TPMS_NATIVE !== false && !ump.broken; }
    function umpKnobOn() {
        return state.open && !!ump.ctrl && umpOn() && !state.placing && !state.panel && !nat.loading;
    }

    function umpButton(id, img, label) {
        return { buttonBehavior: "shortPressOnly", imageBase: img, disabled: false, buttonClass: "normal",
                 appData: id, label: label };
    }
    function umpButtons() {
        return { hide: umpButton("hide", "IcnUmpHide", T.hide),
                 rotate: umpButton("rotate", BASE + "IcnTpmsSwap", T.rotate),
                 settings: umpButton("settings", "IcnUmpSettings", T.set) };
    }

    function umpSelect(ctrl, appData) {
        if (appData === "hide") { ump.up = false; render(); }
        else if (appData === "rotate") { ump.up = false; toggleRotate(); }
        else if (appData === "settings") { ump.up = false; settingsOpen("main"); }   // down as it goes, as UMP Depart
    }

    // Ump3Ctrl comes with the first screen that has a bar: load it the way
    // the framework does, and give up (the text buttons) if it is not there.
    function umpLoad() {
        ump.loading = true;
        var called = false;
        function finish() {
            if (called) { return; }
            called = true;
            ump.loading = false;
            if (typeof window.Ump3Ctrl !== "function") { ump.broken = true; render(); return; }
            try {
                ump.layer = make("div", "tpmsUmp", document.body);
                ump.set = LANG;
                ump.ctrl = new Ump3Ctrl("system", ump.layer, "tpmsUmpBar", {
                    buttonConfig: umpButtons(), defaultSelectCallback: umpSelect, retracted: true });
                ump.shownUp = false;
            } catch (e) {
                ump.broken = true;
                ump.ctrl = null;
                if (ump.layer && ump.layer.parentNode) { ump.layer.parentNode.removeChild(ump.layer); }
                ump.layer = null;
            }
            render();
        }
        if (typeof window.Ump3Ctrl === "function") { finish(); return; }
        try {
            utility.loadCss(UMP_CSS);
            utility.loadScript(UMP_JS, null, finish);
        } catch (e) { finish(); return; }
        setTimeout(finish, 4000);
    }

    function umpRender() {
        var visible = onScreen() && !nat.covered && !state.placing;
        if (!visible) {
            if (!ump.painting) { return; }
            ump.painting = false;
            if (ump.ctrl && ump.shownUp) { ump.shownUp = false; ump.ctrl.setRetracted(true); }
            // display:none cancels the stock slide's animationend. Finish
            // it once before hiding, so it cannot resume on the next open.
            if (ump.ctrl && ump.ctrl._inRetractTransition && typeof ump.ctrl._slideAnimationEnd === "function") {
                ump.ctrl._slideAnimationEnd();
            }
            if (ump.layer) { putC(ump.layer, "tpmsUmp"); }
            putC(el.umpShow, "tpmsUmpShow");
            putC(el.rotBar, "tpmsRotBar");
            return;
        }
        ump.painting = true;
        var on = umpOn();
        var old = [el.lang, el.reset, el.rotate, el.cancel, el.set];
        for (var i = 0; i < old.length; i++) { if (on) { putD(old[i], "none"); } }
        putC(el.rotBar, "tpmsRotBar" + ((on && state.rotating) ? " tpmsShow" : "") + (rot.saving ? " tpmsSaving" : ""));
        if (on && state.rotating) {
            putH(el.rotBtn.cancel, T.cancel);
            putH(el.rotBtn.reset, T.reset);
            putH(el.rotBtn.done, rot.saving ? T.saving : T.done);
            var ids = ["cancel", "reset", "done"];
            for (var j = 0; j < ids.length; j++) {
                var id = ids[j], b = el.rotBtn[id];
                var focused = rot.controller && rot.focus === id && !rot.saving;
                putC(b, "tpmsRotBtn" + (focused ? " tpmsFocus" : ""));
                var image = "url(" + ROT_IMG + (rot.pressed === id && !rot.saving ? "_Hit" : (focused ? "_Focus" : "")) + ".png)";
                if (b._tpmsImage !== image) { b._tpmsImage = image; b.style.backgroundImage = image; }
            }
        }
        if (!on) { putC(el.umpShow, "tpmsUmpShow"); reFx(el.umpShow); return; }
        if (!ump.ctrl) {
            if (state.open && !ump.loading) { umpLoad(); }
            putC(el.umpShow, "tpmsUmpShow");
            reFx(el.umpShow);
            return;
        }
        if (LANG !== ump.set) { ump.set = LANG; ump.ctrl.setUmpConfig(umpButtons()); }
        var up = state.open && !state.placing && !state.rotating && ump.up;
        if (up !== ump.shownUp) { ump.shownUp = up; ump.ctrl.setRetracted(!up); }
        putC(ump.layer, "tpmsUmp" + (onScreen() ? " tpmsShow" : ""));
        putC(el.umpShow, "tpmsUmpShow" +
            ((onScreen() && !up && !state.placing && !state.rotating) ? " tpmsShow" : ""));
        reFx(ump.layer); reFx(el.umpShow);
    }

    // The knob while the tyre screen is open: Back hides the bar (or leaves,
    // as before), a press on a hidden bar brings it up as the ^ does, and
    // the rest goes to the bar, the way Common hands it to a template.
    function umpKnob(ev, first) {
        var up = ump.up && !state.rotating;
        if (ev === "goBack") { tyreBack(); return; }
        if (first) { return; }
        if (ev === "touchActive" || ev === "controllerActive") { ump.ctrl.handleControllerEvent(ev); return; }
        if (!up) {
            if (ev === "select" && !state.rotating) { ump.up = true; render(); }
            return;
        }
        ump.ctrl.handleControllerEvent(ev);
    }

    // ------------------------------------------------------------ rotation
    // A draft is local: tapping tyres must not wait for flash writes, the
    // daemon's 3 s map refresh, or a data poll. Done saves one absolute map,
    // so a retry cannot swap a pair twice. Its script reply uses the same
    // transport as the car's working data feed, with no file:// XHR/CORS
    // dependency. Keep a confirmed preview until the daemon echoes it.
    var rot = { from: null, draft: null, preview: null, saving: false, uncertain: false,
                target: null, before: null, echoChanged: false, serial: 0, timer: null, cancel: null, message: "", quiet: false,
                focus: "fl", controller: false, pressed: null, ignoreSelect: false };
    function rotationOrder() {
        // Follow the visible corners, including the reversed front X-ray.
        var v = (SKIN === "simple") ? VIEWS.top : (VIEWS[VIEW] || VIEWS.top);
        var corners = ["TL", "TR", "BL", "BR"], order = [];
        for (var i = 0; i < corners.length; i++) {
            for (var j = 0; j < TYRES.length; j++) {
                if (v.cell[TYRES[j]] === corners[i]) { order.push(TYRES[j]); }
            }
        }
        return order.concat(["cancel", "reset", "done"]);
    }
    function rotationTouch(e) {
        var changed = rot.controller, node = e.target, i;
        rot.controller = false;
        if (!state.rotating) { return; }
        while (node && node !== document) {
            for (i = 0; i < TYRES.length; i++) {
                if (node === el.cell[TYRES[i]].box || node === el.wheel[TYRES[i]]) { rot.focus = TYRES[i]; }
            }
            for (var id in el.rotBtn) {
                if (el.rotBtn.hasOwnProperty(id) && node === el.rotBtn[id]) { rot.focus = id; }
            }
            node = node.parentNode;
        }
        if (changed) { render(); }
    }
    function rotationKnob(ev, first) {
        if (ev === "goBack") { tyreBack(); return; }
        if (first && ev === "selectStart") { rot.ignoreSelect = true; }
        if (ev === "touchActive" || ev === "controllerActive" || first) { render(); return; }
        if (rot.saving) { return; }
        var order = rotationOrder(), i = order.indexOf(rot.focus), next = i;
        if (i < 0) { i = next = 0; }
        if (ev === "selectStart") {
            rot.ignoreSelect = false;
            rot.pressed = TYRES.indexOf(rot.focus) < 0 ? rot.focus : null;
            if (rot.pressed) { umpRender(); }
            return;
        }
        if (ev === "selectCancel") { rot.ignoreSelect = true; rot.pressed = null; umpRender(); return; }
        if (ev === "select") {
            if (rot.ignoreSelect) { rot.ignoreSelect = false; return; }
            rot.pressed = null;
            var result;
            if (rot.focus === "cancel") { result = cancelRotation(); }
            else if (rot.focus === "reset") { result = resetMap(); }
            else if (rot.focus === "done") { result = toggleRotate(); }
            else { result = pickTyre(rot.focus)(); }
            // Each action owns its render. A refusal only releases the button.
            if (result === false) { umpRender(); }
            return;
        }
        if (ev === "cw") { next = Math.min(6, i + 1); }
        else if (ev === "ccw") { next = Math.max(0, i - 1); }
        else if (ev === "left") { next = i < 4 ? i - i % 2 : Math.max(4, i - 1); }
        else if (ev === "right") { next = i < 4 ? i + (1 - i % 2) : Math.min(6, i + 1); }
        else if (ev === "up") { next = i < 4 ? Math.max(i % 2, i - 2) : (i === 6 ? 3 : 2); }
        else if (ev === "down") { next = i < 2 ? i + 2 : (i < 4 ? (i === 2 ? 4 : 6) : i); }
        else { return; }
        rot.focus = order[next]; rot.pressed = null; render();
    }
    function validMap(m) {
        if (typeof m !== "string" || !/^(fl|fr|rl|rr)( (fl|fr|rl|rr)){3}$/.test(m)) { return null; }
        var a = m.split(" ");
        for (var i = 0; i < TYRES.length; i++) { if (a.indexOf(TYRES[i]) < 0) { return null; } }
        return m;
    }
    function rotationMap() { return rot.preview || validMap(state.data && state.data.map); }
    function rotationTarget() { return (state.open && state.rotating) ? rot.draft : rot.preview; }
    function remapTyres(tyres, from, to) {
        if (!tyres || !validMap(from) || !validMap(to) || from === to) { return tyres; }
        var a = from.split(" "), b = to.split(" "), out = {};
        for (var i = 0; i < TYRES.length; i++) { out[TYRES[i]] = tyres[TYRES[a.indexOf(b[i])]]; }
        return out;
    }
    function rotationData(d) {
        var target = rotationTarget();
        if (!d || !target || d.map === target) { return d; }
        var out = {}, k;
        for (k in d) { if (d.hasOwnProperty(k)) { out[k] = d[k]; } }
        out.tyres = remapTyres(d.tyres, d.map, target);
        return out;
    }
    function rotationLast(last, d) {
        if (!last) { return last; }
        // after the daemon echoes a rotation there is no target any more, but
        // readings kept under an older map still need moving to the current one
        var to = rotationTarget() || validMap(d && d.map);
        return { t: last.t, tyres: remapTyres(last.tyres, last.map || (d && d.map), to) };
    }
    // A rotation saved while nothing is live (the usual case in a workshop):
    // keepLive cannot re-save the last readings, so move them here, both this
    // start's and the daemon's copy, which is kept by position with no map.
    function rotationKeepLast(target) {
        var d = state.data, last = lastSeen(d);
        if (!last || fresh(d) || !validMap(target)) { return; }
        var from = state.live ? state.live.map : rot.from;
        if (!validMap(from) || from === target) { return; }
        var tyres = remapTyres(last.tyres, from, target), q = "";
        for (var i = 0; i < TYRES.length; i++) {
            var t = tyres[TYRES[i]] || {};
            q += "&" + TYRES[i] + "=" + savedPair(t);
        }
        state.live = { t: last.t, tyres: tyres, map: target };
        saved.map = target;
        cmdSend("last?t=" + Math.floor(last.t / 1000) + q, function () { /* best effort */ });
    }
    function rotationFinish(target, message) {
        if (rot.from) { rotationKeepLast(target); }
        clearTimeout(rot.timer);
        rot.saving = rot.uncertain = false;
        rot.cancel = null;
        rot.preview = (state.data && state.data.map === target) ? null : target;
        rot.from = rot.draft = null;
        state.rotating = false;
        state.pick = null;
        rot.quiet = true;
        note(message || "");
        rot.quiet = false;
    }
    function rotationRead(d) {
        var m = validMap(d && d.map);
        if (!m) { return; }
        if (rot.preview === m) { rot.preview = null; }
        if (m !== rot.before) { rot.echoChanged = true; }
        // If the save reply was lost, a changed map echoed by the daemon
        // is also confirmation; an old, matching sample alone proves nothing.
        if (rot.uncertain && rot.echoChanged && m === rot.target) { rotationFinish(m, rot.message); }
    }
    function rotationSend(target, id, done) {
        var s = document.createElement("script"), over = false;
        function clean() {
            window.TPMS_MAP = null;
            if (s.parentNode) { s.parentNode.removeChild(s); }
        }
        function end(ok) { if (over) { return; } over = true; clean(); done(ok); }
        window.TPMS_MAP = function (n, ok) { if (n === id) { end(ok === true); } };
        s.onerror = function () { end(null); };   // the write may have happened
        s.onload = function () { setTimeout(function () { end(null); }, 0); };
        s.src = CMD + "map.js?m=" + target.split(" ").join(",") + "&id=" + id + "&_=" + new Date().getTime();
        try { (document.getElementsByTagName("head")[0] || document.body).appendChild(s); }
        catch (e) { end(false); }
        return function () { if (!over) { over = true; clean(); } };
    }
    function note(text) {
        state.note = text;
        state.noteUntil = new Date().getTime() + 4000;
        render();
    }

    function toggleRotate() {
        if (rot.saving) { return false; }
        if (state.rotating) { return saveRotation(rot.draft, T.saved); }
        if (rot.uncertain) { state.rotating = true; render(); return; }   // resume an unconfirmed save
        var m = rotationMap();
        if (!m) { note(T.waiting); return false; }
        state.rotating = true;
        state.pick = null;
        rot.from = rot.draft = m;
        rot.focus = rotationOrder()[0];
        rot.pressed = null;
        rot.ignoreSelect = false;
        state.note = "";
        state.noteUntil = 0;
        trace("rot start " + m + (rot.controller ? " knob" : " touch"));
        render();
    }

    function saveRotation(target, message) {
        if (rot.saving || !validMap(target)) { return false; }
        if (target === rot.from && !rot.uncertain) { rotationFinish(target, ""); return; }
        var id = ++rot.serial, wasUncertain = rot.uncertain;
        rot.saving = rot.uncertain = true;
        rot.target = target;
        rot.before = validMap(state.data && state.data.map);
        rot.echoChanged = rot.before !== target;
        rot.message = message;
        state.pick = null;
        trace("rot save " + target + " #" + id);
        rot.timer = setTimeout(function () {
            if (!rot.saving || id !== rot.serial) { return; }
            if (rot.cancel) { rot.cancel(); }
            rot.saving = false;
            note(T.saveUnknown);     // the write may have happened; retry is idempotent
        }, 10000);
        render();
        rot.cancel = rotationSend(target, id, function (ok) {
            if (id !== rot.serial || !rot.saving) { return; }
            trace("rot saved #" + id + " " + ok);
            if (ok === true) { rotationFinish(target, message); poll(); }
            else if (ok === false) {
                clearTimeout(rot.timer);
                rot.saving = false;
                rot.uncertain = wasUncertain;
                note(T.saveFail);     // keep the draft, so Done can retry
            } else { poll(); }        // lost reply: wait for rotationRead
        });
    }

    function cancelRotation() {
        if (rot.saving) { return false; }
        if (rot.uncertain) { return saveRotation(rot.from, T.cancelled); }
        trace("rot cancel");
        rotationFinish(rot.from, rot.draft !== rot.from ? T.cancelled : "");
    }

    function resetMap() {
        if (!state.rotating || rot.saving || rot.uncertain) { return false; }
        state.pick = null;
        rot.draft = TYRES.join(" ");
        trace("rot reset");
        note(T.wasReset);
    }

    function pickTyre(k) {
        return function () {
            if (!state.rotating || rot.saving || rot.uncertain) { return false; }
            state.note = "";
            state.noteUntil = 0;
            if (state.pick === null) { state.pick = k; trace("rot pick " + k); render(); return; }
            var a = state.pick;
            state.pick = null;
            if (a === k) { render(); return; }
            var m = rot.draft.split(" "), i = TYRES.indexOf(a), j = TYRES.indexOf(k), tmp = m[i];
            m[i] = m[j]; m[j] = tmp;
            rot.draft = m.join(" ");
            trace("rot swap " + a + " " + k + " = " + rot.draft);
            note(T.swapped + ": " + T[a] + " – " + T[k]);
        };
    }

    // ------------------------------------------------------------ Applications list
    var ITEM = {
        appData: { appName: "tpms", isVisible: true, audioSourceId: "None", mmuiEvent: "" },
        text1: T.item, disabled: false, itemStyle: "style01", hasCaret: false
    };

    // The system app is created some time after boot; hook it once it exists.
    function hookSystem() {
        var app = null;
        try { app = framework.getAppInstance("system"); } catch (e) { app = null; }
        if (!app || !app._contextTable || !app._contextTable.Applications) { return false; }
        if (app._tpmsHooked) { return true; }

        var origBuild = app._buildApplicationsDataList;
        app._buildApplicationsDataList = function () {
            var list = origBuild.apply(this, arguments);
            try {
                T = pickText();
                ITEM.text1 = T.item;
                if (this._currentContext && this._currentContext.ctxtId === "Applications") {
                    list.items.push(ITEM);
                    list.itemCount = list.items.length;
                }
            } catch (e) { /* stock list */ }
            return list;
        };

        var props = app._contextTable.Applications.controlProperties.List2Ctrl;
        var origSelect = props.selectCallback;
        props.selectCallback = function (listCtrl, appData) {
            if (appData && appData.appName === "tpms") { show(true, true); return; }
            return origSelect.apply(this, arguments);
        };
        // AIO's CASDK proxy replaces the select callback above without
        // chaining it, then hands every item to _menuItemSelectCallback.
        // The stock table holds its own bound copy, so this one only runs
        // on that path.
        var origItem = app._menuItemSelectCallback;
        app._menuItemSelectCallback = function (listCtrl, appData) {
            if (appData && appData.appName === "tpms") { show(true, true); return; }
            return origItem.apply(this, arguments);
        };

        app._tpmsHooked = true;
        return true;
    }

    // ------------------------------------------------------------ render
    // A render slower than the car's own screen changes is worth a line
    // (at most one every 10 s).
    var slowAt = 0;
    function render() {
        var t0 = new Date().getTime();
        renderNow();
        var ms = new Date().getTime() - t0;
        if (ms > 400 && t0 - slowAt > 10000) {
            slowAt = t0;
            trace("slow render " + ms + " ms" + (state.rotating ? " rotating" : ""));
        }
    }
    function renderNow() {
        framesHome();
        var vis = onScreen(), paintTyres = vis && !nat.covered;
        var wasPainted = state.tyresPainted;
        if (!paintTyres && wasPainted) { el.last = {}; flashStop(); }
        T = pickText();
        if (vis) { putH(el.title, T.title); }
        if (paintTyres && !umpOn()) {
            // Text buttons are only visible without the stock button bar.
            putH(el.lang, T.other);
            putD(el.lang, state.rotating ? "none" : "block");
            putH(el.reset, T.reset);
            putD(el.reset, state.rotating ? "block" : "none");
            putH(el.rotate, state.rotating ? (rot.saving ? T.saving : T.done) : T.rotate);
            putD(el.set, state.rotating ? "none" : "block");
            putH(el.cancel, T.cancel);
            putD(el.cancel, state.rotating ? "block" : "none");
            putC(el.rotate, "tpmsRotate" + (state.rotating ? " tpmsOn" : ""));
            putH(el.setTxt, T.set);
        }
        var d = rotationData(state.data);
        var ok = fresh(d);
        var limits = effLimits(d);
        var probs = [];
        var last = ok ? null : rotationLast(lastSeen(d), d);
        var badMap = paintTyres ? {} : null;  // also feeds the optional 3D view

        for (var i = 0; i < TYRES.length; i++) {
            var k = TYRES[i];
            var t = readingTyre(ok, d, last, k);
            var live = tyreLive(ok, t);
            var bad = ok ? problem(t, limits) : null;
            if (paintTyres) { badMap[k] = bad; }
            if (bad) { probs.push({ k: k, bad: bad, t: t }); }
            if (!paintTyres) { continue; }
            var c = el.cell[k];
            putH(c.name, (state.rotating && state.pick === k ? '<img class="tpmsPickMark" src="common/controls/Button/images/IcnButtonCheckBox_Checked.png">' : "") + T[k]);
            var ptext = tyrePressure(t);
            putH(c.p, ptext + "<small>" + puLabel() + "</small>");
            flashIfChanged(k, c.p, ptext);
            // Bar: 0 to 3.5 bar, slides to the new value (CSS transition).
            var frac = (t && typeof t.p === "number") ? Math.max(0, Math.min(1, t.p / 3.5)) : 0;
            var width = Math.round(frac * 100) + "%";
            if (c.bar.firstChild.style.width !== width) { c.bar.firstChild.style.width = width; }
            // The warning goes on the temperature line, on the side facing the car.
            var note = bad ? '<span class="tpmsNote">' + T[bad] + '</span>' :
                (t && (t.stale || t.invalid || t.estimated) ? '<span class="tpmsReadingNote">' + (t.invalid ? T.invalid : (t.stale ? T.stale : T.estimated)) + '</span>' : "");
            var temp = fmtTD(t && t.temp) + " " + tuLabel();
            putH(c.temp, (k === "fl" || k === "rl") ? temp + note : note + temp);
            var cls = (bad ? " tpmsBad" : "") + (live ? "" : " tpmsOff");
            if (state.rotating) { cls += (state.pick === k) ? " tpmsPicked" : " tpmsPickable"; }
            var focused = state.rotating && rot.controller && rot.focus === k && !rot.saving;
            putC(c.box, "tpmsCell tpmsCell_" + k + cls + (focused ? " tpmsFocus" : ""));
            putC(el.wheel[k], "tpmsWheel tpmsWheel_" + k + cls);
            putC(el.glow[k], "tpmsGlow tpmsGlow_" + k + (bad ? " tpmsBad" : "") + (live ? "" : " tpmsOff"));
            putC(el.tyre[k], "tpmsTyre tpmsTyre_" + k + (bad ? " tpmsBad" : ""));
            putC(el.line[k], "tpmsLine tpmsLine_" + k + (bad ? " tpmsBad" : "") + (live ? "" : " tpmsOff"));
        }

        if (paintTyres) {
            // under the ring; at the top while something else holds the bottom
            // (the rotation row, or the add-on's own buttons when there is no bar)
            var stHtml, stCls;
            var stUp = (state.rotating || !umpOn()) ? " tpmsStatusUp" : "";
            if (state.rotating && rot.saving) {
                stHtml = statusChip("tpmsHint", T.saving, "", false);
                stCls = "tpmsStatus tpmsStatusPick" + stUp;
            } else if (state.rotating && rot.uncertain) {
                stHtml = statusChip("tpmsHint", T.saveUnknown, "", false);
                stCls = "tpmsStatus tpmsStatusPick" + stUp;
            } else if (state.noteUntil > new Date().getTime()) {
                stHtml = state.note ? statusChip("tpmsHint", state.note, "", false) : "";
                stCls = "tpmsStatus" + stUp;
            } else if (state.rotating) {
                // Keep guidance above the cells and their focus frames.
                stHtml = statusChip("tpmsHint", state.pick ? T[state.pick] : T.pick,
                                    state.pick ? T.pickNext : T.pickSave, false);
                stCls = "tpmsStatus tpmsStatusPick" + stUp;
            } else if (ok) {
                // A state, not a message: see statusChip.
                // no time until the car has said what time it is (see wallMs)
                stHtml = statusChip("tpmsChipOk", T.ok,
                                                 clockOk(state.liveAt) ? T.updated + " " + when(state.liveAt) : "");
                stCls = "tpmsStatus" + stUp;
            } else {
                // Waiting and lost are states too, greyed icon, plus when the
                // values shown (greyed) were last seen.
                stHtml = statusChip(d ? "tpmsChipBad" : "tpmsChipWait", d ? T.noData : T.waiting,
                                                 last ? T.lastAt + " " + when(last.t) : "");
                stCls = "tpmsStatus" + stUp;
            }

            // only when it changes: rebuilding it every poll (2 s) re-laid the
            // balloon each time, and on the car it twitched
            // and the balloon is measured on screen only (hidden it has no
            // width): once after each change, on the first render that shows it
            var stKey = stCls + "|" + stHtml;
            if (stKey !== state.stKey) {
                el.status.innerHTML = stHtml;
                el.status.className = stCls;
                state.stKey = stKey;
                state.stFit = false;
            }
        }
        state.probs = probs;
        notify(probs);
        if (paintTyres) { window.TPMS_3D = { ok: ok, bad: badMap }; }

        // Alerts panel.
        var pn = paintTyres && state.panel && !state.rotating;
        if (pn || state.panelShown) { putC(el.panel, "tpmsPanel" + (pn ? " tpmsShow" : "")); }
        state.panelShown = pn;
        if (pn) {
            if (el.pView) { putD(el.pView, (SKIN === "xray") ? "block" : "none"); }
            putH(el.pTitle, T.set);
            var rl = (d && d.limits) ? d.limits : {};
            for (var j = 0; j < CFG_ROWS.length; j++) {
                var ck = CFG_ROWS[j];
                var isTemp = (ck === "temp");
                putH(el.rowLbl[ck], T[ck + "Row"]);
                putH(el.rowVal[ck], (cfg[ck] === null)
                    ? "–"
                    : (isTemp ? fmtTD(cfg[ck]) : fmtPU(cfg[ck])) +
                      "<small>" + (isTemp ? " " + tuLabel() : puLabel()) + "</small>");
                var rv = rl[ck];
                putH(el.rowBox[ck], T.box + ": " +
                    ((typeof rv === "number") ? (isTemp ? fmtTD(rv) : fmtPU(rv)) : "--"));
            }
            for (var sk = 0; sk < SW_ROWS.length; sk++) {
                var sn = SW_ROWS[sk];
                putH(el.swLbl[sn], T[sn + "Row"]);
                putH(el.swOn[sn], T.on);
                putH(el.swOff[sn], T.off);
                putC(el.swOn[sn], "tpmsPSeg" + (sw[sn] ? " tpmsOn" : ""));
                putC(el.swOff[sn], "tpmsPSeg tpmsPSegOff" + (sw[sn] ? "" : " tpmsOn"));
            }
            putH(el.cpLbl, T.cpRow);
            putH(el.cpSeg.off, T.off);
            putH(el.cpSeg.warn, T.cpWarn);
            putH(el.cpSeg.on, T.cpOn);
            for (var cm in el.cpSeg) {
                if (el.cpSeg.hasOwnProperty(cm)) { el.cpSeg[cm].className = "tpmsPSeg tpmsPCp" + (CP === cm ? " tpmsOn" : ""); }
            }
            putH(el.cpMove, T.cpMove);
            putH(el.pFoot, T.dashHint);
            putH(el.pFeed, "data: " + (state.feed || "-"));
            var skBtns = el.pSkin.childNodes;
            putH(skBtns[0], T.skinSimple);
            putH(skBtns[1], T.skinXray);
            putC(skBtns[0], "tpmsPUnitBtn" + ((SKIN === "simple") ? " tpmsOn" : ""));
            putC(skBtns[1], "tpmsPUnitBtn" + ((SKIN === "xray") ? " tpmsOn" : ""));
            var vBtns = el.pView.childNodes;
            for (var vb = 0; vb < vBtns.length; vb++) {
                var vkey = vBtns[vb].getAttribute("data-v");
                putH(vBtns[vb], T["view" + vkey.charAt(0).toUpperCase() + vkey.slice(1)]);
                putC(vBtns[vb], "tpmsPUnitBtn" + ((VIEW === vkey) ? " tpmsOn" : ""));
            }
            var uBtns = el.pUnit.childNodes;
            for (var u = 0; u < uBtns.length; u++) {
                var ub = uBtns[u];
                if (ub.className.indexOf("tpmsPUnitBtn") < 0) { continue; }
                var isOn = (ub.textContent.charAt(0) === "\u00b0")
                    ? (ub.textContent === "\u00b0" + TUNIT)
                    : (ub.textContent === UNIT);
                putC(ub, "tpmsPUnitBtn" + (isOn ? " tpmsOn" : ""));
            }
        }

        scanTo(!ok);
        if (paintTyres || wasPainted || vis !== !!state.viewShown) {
            putC(el.view, "tpmsView" + (vis ? " tpmsShow" : "") + (ok ? "" : " tpmsWait") +
                            ((SKIN === "xray") ? " tpmsXr" : "") + (prefsKnown() ? "" : " tpmsPrefWait") +
                            (nat.covered ? " tpmsUnder" : ""));
            reFx(el.view);
        }
        if (vis || state.viewShown) {
            // the title waits for the saved language too (the status bar keeps its own until then)
            putC(el.title, "tpmsTitle" + ((vis && prefsKnown()) ? " tpmsShow" : ""));
            putC(el.back, "tpmsBack" + ((fromHome() && vis) ? " tpmsShow" : ""));
            reFx(el.title); reFx(el.back);
        }
        state.viewShown = vis;
        state.tyresPainted = paintTyres;
        // Measure only after the view is displayed, including the first open.
        if (paintTyres && !state.stFit) { state.stFit = statusBalloon() !== false; }

        // Home-screen widget: four pressures at a glance, only on Home, and
        // only while it is turned on in Settings.
        var onHome = homeWanted();
        if (onHome || homeShown) {
            putC(el.home, "tpmsHome" + (fr.home ? " tpmsInFrame" : "") + (onHome ? " tpmsShow" : "") + ((onHome && !ok) ? " tpmsOff" : ""));
            if (fr.home) { fr.home.keysHome(); putD(fr.home.f, onHome ? "block" : "none"); }
        }
        homeShown = onHome;
        if (onHome) {
            putH(el.homeTitle, "TPMS · " + UNIT + (last ? '<span class="tpmsHomeWhen">' + when(last.t) + "</span>" : ""));
            putH(el.homeBtn, T.homeBtn);
            var pos = HOME_POS[LANG] || HOME_POS.en;
            for (var m = 0; m < TYRES.length; m++) {
                var mk = TYRES[m];
                var mt = readingTyre(ok, d, last, mk);
                // Like the phone app: pressure plus temperature per tyre,
                // with the unit in the title line.
                var tmp = (mt && typeof mt.temp === "number") ? fmtTD(mt.temp) : "--";
                putH(el.homePos[mk], pos[mk]);
            putH(el.homeVal[mk], tyrePressure(mt) +
                                           "<small>" + tmp + "°</small>");
                putC(el.homeVal[mk], "tpmsHomeVal" + ((ok && problem(mt, limits)) ? " tpmsBad" : "") + (tyreLive(ok, mt) ? "" : " tpmsOff"));
            }
            // the frame as tall as the widget drew (its width is the CSS's)
            if (fr.home) { frameAt(fr.home, HOME_X, HOME_Y, HOME_W, el.home.offsetHeight || 1); }
        }
        renderCp(ok, d, last, limits, probs);
        umpRender();
        natRender();
    }

    // The box over CarPlay / Android Auto, and the Move layer.
    var cpCtx = false;      // on CarPlay / Android Auto at the last render
    function cpWanted(ok, last, probs) {
        if (state.placing) { return true; }
        if (CP === "off" || !CP_CTX[where()]) { return false; }
        return (CP === "on") ? (ok || !!last) : (ok && probs.length > 0);
    }
    function renderCp(ok, d, last, limits, probs) {
        var on = cpWanted(ok, last, probs);
        cpCtx = !!CP_CTX[where()];
        if (state.placing || state.cpEditShown) {
            putC(el.cpEdit, "tpmsCpEdit" + (state.placing ? " tpmsShow" : ""));
        }
        state.cpEditShown = state.placing;
        if (!on && !state.cpShown) { return; }
        state.cpShown = on;
        if (state.placing) {
            putH(el.cpHint, T.cpHint);
            putH(el.cpDone, T.done);
            putH(el.cpUndo, T.cancel);
        }
        var anyBad = false;
        if (on) {
            cpPlace();
            var pos = HOME_POS[LANG] || HOME_POS.en;
            putH(el.cpTitle, "TPMS<span>" + ((!ok && last) ? when(last.t) : UNIT) + "</span>");
            for (var i = 0; i < TYRES.length; i++) {
                var k = TYRES[i];
                var t = readingTyre(ok, d, last, k);
                var bad = ok && !!problem(t, limits);
                anyBad = anyBad || bad;
                putH(el.cpPos[k], pos[k]);
                putH(el.cpVal[k], tyrePressure(t) + "<small>" +
                    ((t && typeof t.temp === "number") ? fmtTD(t.temp) : "--") + "°</small>");
                putC(el.cpCell[k], "tpmsCpCell tpmsCpCell_" + k + (bad ? " tpmsBad" : "") + (tyreLive(ok, t) ? "" : " tpmsOff"));
            }
        }
        putC(el.cp, "tpmsCp" + (fr.cp ? " tpmsInFrame" : "") + (on ? " tpmsShow" : "") + ((on && !ok) ? " tpmsOff" : "") +
                          (anyBad ? " tpmsCpAlarm" : "") + (state.placing ? " tpmsCpMoving" : ""));
        if (fr.cp) { fr.cp.keysHome(); putD(fr.cp.f, on ? "block" : "none"); }
    }

    // A short flash on a pressure that changed while the screen is open.
    var flashes = {};
    function flashStop(k) {
        for (var id in flashes) {
            if (!flashes.hasOwnProperty(id) || (k && id !== k)) { continue; }
            var f = flashes[id];
            clearTimeout(f.start); clearTimeout(f.end);
            putC(f.node, "tpmsP");
            delete flashes[id];
        }
    }
    function flashIfChanged(k, node, text) {
        var before = el.last[k];
        el.last[k] = text;
        if (!state.open || !onScreen() || nat.covered || state.rotating || rot.preview || rot.quiet || before === undefined || before === text || text === "--") { return; }
        flashStop(k);
        putC(node, "tpmsP");
        var f = { node: node };
        flashes[k] = f;
        f.start = setTimeout(function () { putC(node, "tpmsP tpmsFlash"); }, 20);
        f.end = setTimeout(function () { putC(node, "tpmsP"); delete flashes[k]; }, 1200);
    }

    // ------------------------------------------------------------ last values
    // The last values seen, and when, so the screen and the widget have
    // something to show before the receiver is found again (and after it is
    // gone). The time is the screen's: the car's own system clock starts at
    // 1970 on every boot, while the browser's - the one the status bar
    // shows - is right. Saved through tpms-cmd.lua (/last) to
    // /data_persist/tpms/last; tpmsd.lua hands it back as data.json "last".
    // A write when what is shown changes (at most once a minute), else every
    // SAVE_IDLE_MS: a few small writes an hour.
    var SAVE_MIN_MS = 60 * 1000, SAVE_IDLE_MS = 5 * 60 * 1000;
    var saved = { at: 0, key: "", map: null };
    state.live = null;      // { t: ms, tyres } from this start
    state.liveAt = 0;

    function clockOk(ms) { return new Date(ms).getFullYear() >= 2024; }

    // The time of day. The car's Linux clock starts at 1970 on every boot,
    // and so does the browser's: "Updated" said 00:00 on the car (owner,
    // 16 Oct 2026), and no last values were ever kept. The status bar's
    // clock is right because MMUI sends it the time (syssettings
    // SendCurrentTimeEpoch -> framework.common.updateSbClock): each time it
    // does, keep how far the browser's clock is from it.
    var clockOff = null;
    function clockFrom(ms) {
        if (ms && typeof ms.getTime === "function") { ms = ms.getTime(); }
        if (typeof ms === "number" && clockOk(ms)) { clockOff = ms - new Date().getTime(); }
    }
    function hookClock() {
        var c = window.framework && framework.common;
        if (!c || typeof c.updateSbClock !== "function") { return false; }
        if (c._tpmsClock) { return true; }
        var orig = c.updateSbClock;
        c.updateSbClock = function (ms) {
            try { clockFrom(ms); } catch (e) { /* the clock still updates */ }
            return orig.apply(this, arguments);
        };
        c._tpmsClock = true;
        // one it was given before we came (a minute out at most)
        try { if (clockOff === null) { clockFrom(c.getCurrentTime()); } } catch (e2) { /* the next one */ }
        return true;
    }
    // now, as the status bar has it (the browser's own while MMUI has said nothing)
    function wallMs() {
        var t = new Date().getTime();
        return (clockOff === null) ? t : t + clockOff;
    }

    // "20:28" today, "12/10 20:28" another day
    function when(ms) {
        var t = new Date(ms), n = new Date(wallMs());
        function two(x) { return (x < 10 ? "0" : "") + x; }
        // in the status bar's own format (StatusBarCtrl: 12 h is "2:05", no AM/PM)
        var h = t.getHours(), hm;
        var f12 = false;
        try { f12 = framework.localize.getTimeFormat() === "12hrs"; } catch (e) { f12 = false; }
        if (f12) { hm = ((h > 12) ? h - 12 : (h === 0) ? 12 : h) + ":" + two(t.getMinutes()); }
        else { hm = two(h) + ":" + two(t.getMinutes()); }
        if (t.toDateString() === n.toDateString()) { return hm; }
        return two(t.getDate()) + "/" + two(t.getMonth() + 1) + " " + hm;
    }

    // this start's own if it has one, else what the daemon kept
    function lastSeen(d) {
        if (d && d.ble && (d.ble.hold || d.ble.active === "gatt")) { state.live = null; return null; }
        if (state.live) { return state.live; }
        var l = d && d.last;
        if (!l || typeof l.t !== "number" || !clockOk(l.t * 1000)) { return null; }
        var tyres = {}, any = false;
        for (var i = 0; i < TYRES.length; i++) {
            var v = l[TYRES[i]] || [];
            tyres[TYRES[i]] = { p: typeof v[0] === "number" ? v[0] : null,
                                temp: typeof v[1] === "number" ? v[1] : null };
            any = any || typeof v[0] === "number";
        }
        return any ? { t: l.t * 1000, tyres: tyres, map: d.map } : null;
    }

    function keepLive(d) {
        if (d && d.ble && (d.ble.hold || d.ble.active === "gatt")) { state.live = null; return null; }
        var now = wallMs();
        if (!clockOk(now) || !d.tyres) { return; }
        var tyres = {}, q = "", key = "", any = false;
        for (var i = 0; i < TYRES.length; i++) {
            var k = TYRES[i], t = d.tyres[k] || {};
            var p = (typeof t.p === "number") ? t.p.toFixed(1) : "-";
            var c = (typeof t.temp === "number") ? String(Math.round(t.temp)) : "-";
            any = any || p !== "-";
            tyres[k] = { p: t.p, temp: t.temp, estimated: t.estimated, stale: t.stale, invalid: t.invalid };
            // The legacy persisted last-value format has no brand/quality
            // fields. Never turn an estimate or stale wheel into an exact,
            // newly timestamped saved value by stripping its metadata.
            q += "&" + k + "=" + savedPair(t);
            key += p + "," + c + " ";
        }
        if (!any) { return; }   // the box is there but its sensors asleep
        state.live = { t: now, tyres: tyres, map: d.map };
        state.liveAt = now;
        // A confirmed rotation must also update the saved readings' positions.
        var due = (validMap(d.map) && d.map !== saved.map) ||
                  ((key !== saved.key) ? now - saved.at >= SAVE_MIN_MS : now - saved.at >= SAVE_IDLE_MS);
        if (!due) { return; }
        saved.at = now;
        saved.key = key;
        saved.map = d.map;
        cmdSend("last?t=" + Math.floor(now / 1000) + q, function () { /* best effort */ });
    }

    // ------------------------------------------------------------ data
    // The WebSocket (below) brings the data. Polls only while it is closed,
    // stuck or quiet, by XHR: a feed that brings nothing new three polls
    // running hands over to the next, round and round.
    //   xhr-http    data.json from tpms-cmd.lua, GET /data (CORS)
    //   xhr-file    XHR of data.json over file://, no query string (never
    //               worked on the car, 12 Oct 2026; the simulator's)
    // No <script> polls since 1.0.3: each one grew the car's Opera (6.4-6.8
    // MB a minute in the HMI's page, emulator), and the overlay HUD's
    // WebSocket from this same page works on the car (owner, 1 Nov 2026).
    // Which one is in use goes to tpms-cmd.lua's /log (an image request, no
    // CORS needed) and shows at the foot of the Settings panel.
    var FEEDS = window.TPMS_FEEDS || ["xhr-http", "xhr-file"];
    var feed = { i: 0, miss: 0, busy: false, ok: {}, said: {}, stable: 0, key: null };

    function hmiLog(m) {
        if (feed.said[m]) { return; }      // each news once per start
        feed.said[m] = true;
        trace(m);
    }
    // Every time, for the few actions worth a line (each one is a request,
    // and on the car a Lua start): what the screen did before a freeze is
    // in /data_persist/tpms/log/hmi.log after the restart (owner, 18 Oct
    // 2026: the head unit froze on the third tyre picked with the knob).
    function trace(m) {
        try { new Image().src = CMD + "log?m=" + encodeURIComponent(m) + "&_=" + new Date().getTime(); } catch (e) { /* no log */ }
    }

    // One request at a time (poll's feed.busy), and never one that hangs: the
    // overlay HUD's 1.3.7 had 17 XHRs open after 65 s on a service that did
    // not answer, and a hung one here would stop the polls for good.
    var XHR_MS = 3000;
    function viaXhr(url, done) {
        var x = new XMLHttpRequest(), over = false, timer;
        function end(d, why) {
            if (over) { return; }
            over = true;
            clearTimeout(timer);
            done(d, why);
        }
        try { x.open("GET", url, true); } catch (e) { end(null, "open " + e); return; }
        x.onreadystatechange = function () {
            if (x.readyState !== 4) { return; }
            // file:// answers with status 0, http:// with 200.
            if ((x.status === 200 || x.status === 0) && x.responseText) {
                var d = null;
                try { d = JSON.parse(x.responseText); } catch (e) { end(null, "json"); return; }
                end(d, "");
            } else {
                end(null, "status " + x.status);
            }
        };
        timer = setTimeout(function () {
            x.onreadystatechange = null;
            try { x.abort(); } catch (e) { /* gone already */ }
            end(null, "timeout");
        }, XHR_MS);
        try { x.send(null); } catch (e) { end(null, "send " + e); }
    }

    // ------------------------------------------------------------ the WebSocket
    // Every poll is a <script> (or an XHR) that Opera compiles and does not
    // fully give back: the overlay HUD's <script> a second grew Opera by about
    // 2 MB a minute on this car (30 Oct 2026) until it died. tpms-cmd.lua's
    // GET /ws pushes data.json down one connection whenever its seq changes,
    // so while that connection brings news nothing is polled at all. The
    // overlay HUD's WebSocket from this page works on the car; the XHR
    // polls stay behind it, and the foot of Settings says which is in use.
    var WS_URL = CMD.replace(/^http/, "ws") + "ws";
    var WS_QUIET_MS = 5000, WS_STUCK_MS = 10000, WS_RETRY_MS = 5000;
    var ws = { s: null, at: 0, n: 0, openedAt: 0, retryAt: 0, seen: false, drawn: 0 };
    function wsUsable() { return typeof WebSocket !== "undefined" && window.TPMS_WS !== false; }
    // open and bringing news: no poll
    function wsLive(now) { return !!ws.s && ws.s.readyState === 1 && now - ws.at < WS_QUIET_MS; }
    function wsDrop(why) {
        var s = ws.s;
        if (!s) { return; }
        ws.s = null;
        s.onopen = s.onclose = s.onerror = s.onmessage = null;
        try { s.close(); } catch (e) { /* closed already */ }
        ws.retryAt = new Date().getTime() + WS_RETRY_MS;
        if (ws.seen) { hmiLog("feed ws closed" + (why ? " (" + why + ")" : "")); }
    }
    function wsOpen(now) {
        var s;
        try { s = new WebSocket(WS_URL); } catch (e) {
            ws.retryAt = now + WS_RETRY_MS;
            hmiLog("feed ws refused " + e);
            return;
        }
        ws.s = s;
        ws.openedAt = now;
        s.onmessage = function (ev) {
            if (ws.s !== s) { return; }
            var d = null;
            try { d = JSON.parse(ev.data); } catch (e) { return; }
            var t = new Date().getTime();
            ws.at = t;
            ws.n++;
            if (!ws.seen) { ws.seen = true; hmiLog("feed ws ok"); }
            var isNew = take(d);
            state.feed = "ws";
            // A frame a second while the box is linked, the same data most
            // of the time: draw a change at once, the rest as often as a 2 s
            // poll would have.
            if (isNew && (feed.stable === 0 || t - ws.drawn >= POLL_MS)) { ws.drawn = t; render(); }
        };
        s.onclose = function () { if (ws.s === s) { wsDrop("closed"); } };
        s.onerror = function () { if (ws.s === s) { wsDrop("error"); } };
    }
    function wsTick(now) {
        if (!wsUsable()) { return; }
        if (ws.s && ws.s.readyState === 0 && now - ws.openedAt > WS_STUCK_MS) { wsDrop("stuck connecting"); }
        else if (ws.s && ws.s.readyState > 1) { wsDrop("closed"); }
        if (!ws.s && now >= ws.retryAt) { wsOpen(now); }
    }

    // Nothing of ours on screen (the tyre screen, Settings, the home widget,
    // the box over CarPlay): a poll every IDLE_POLL_MS is enough for the
    // status-bar warning, and a third of the work for a browser that runs
    // all drive long. A visible surface can use 4 s after stable samples;
    // startup, editing and visible alarms retain the 2 s cadence.
    var IDLE_POLL_MS = 6000, CALM_POLL_MS = 4000, lastPoll = 0;
    function idle() {
        return !!state.seqAt && !state.open && !nat.layer && !state.panel && !homeWanted() &&
               !(CP !== "off" && CP_CTX[where()]);
    }
    function tick() {
        var now = new Date().getTime();
        wsTick(now);
        // the WebSocket open and bringing news: nothing to poll. Open but
        // quiet, closed or stuck: the polls below, until it brings news again.
        if (wsLive(now)) { return; }
        // Four identical fresh samples allow nominal 4 s polls on visible
        // surfaces. Editing, visible alarms and recovery keep 2 s; the
        // existing fully hidden 6 s cadence is unchanged.
        var period = idle() ? IDLE_POLL_MS :
            (feed.stable >= 3 && !state.rotating && !nat.layer && !state.panel && !state.probs.length ? CALM_POLL_MS : POLL_MS);
        var elapsed = new Date().getTime() - lastPoll;
        if (elapsed >= 0 && elapsed < period - 200) { return; }
        poll();
    }

    // One sample of data.json, from a poll or from the WebSocket: true if
    // it is new (a seq we have not seen, or no seq at all: the simulator).
    function take(d) {
        if (d && d.ble && (d.ble.hold || (d.ble.generation && d.ble.generation !== state.bleGeneration))) {
            state.live = null; state.liveAt = 0;
            state.bleGeneration = d.ble.generation;
        }
        var isNew = d && (typeof d.seq !== "number" || d.seq !== state.seq);
        if (d && d.seq !== state.seq) { state.seq = d.seq; state.seqAt = new Date().getTime(); }
        if (d && isNew && fresh(d)) {
            var key = JSON.stringify([d.connected, d.map, d.tyres, d.limits, d.cfg, d.last]);
            feed.stable = key === feed.key ? Math.min(3, feed.stable + 1) : 0;
            feed.key = key;
        } else { feed.stable = 0; feed.key = null; }
        if (d) { state.data = d; state.fails = 0; adoptCfg(d.cfg); rotationRead(d); }
        if (d && fresh(d)) { keepLive(d); }
        else if (++state.fails >= 3) { state.data = { connected: false }; }
        return isNew;
    }

    function poll() {
        if (feed.busy) { return; }
        feed.busy = true;
        lastPoll = new Date().getTime();
        var name = FEEDS[feed.i % FEEDS.length];
        var now = new Date().getTime();
        var wsN = ws.n;
        var got = function (d, why) {
            feed.busy = false;
            // the WebSocket brought a sample while this one was on its way:
            // that one is newer, and this one would put the old numbers back
            if (ws.n !== wsN) { return; }
            var isNew = take(d);
            if (isNew) {
                feed.miss = 0;
                if (!feed.ok[name]) { feed.ok[name] = true; hmiLog("feed " + name + " ok"); }
            } else if (++feed.miss >= 3) {
                hmiLog("feed " + name + " gave nothing" + (why ? " (" + why + ")" : " new"));
                feed.miss = 0;
                feed.i++;
            }
            state.feed = name + (isNew ? "" : " ?");
            render();
        };
        if (name === "xhr-file") { viaXhr(DATA, got); }
        else { viaXhr(CMD + "data?_=" + now, got); }
    }

    // Close the tyre screen as soon as the HMI leaves the Applications list
    // (Back, Home, a call coming in, reverse camera...). The home widget
    // follows the screen the same way, without waiting for the next data poll.
    var homeShown = false;
    function homeWanted() { return sw.home && !state.open && where() === "system/HomeScreen"; }
    function watch() {
        var hooked = false;
        setInterval(function () {
            framesHome();
            bleRead();
            if (!hooked) {
                try { hooked = hookSystem(); } catch (e) { hooked = false; }
            }
            try { hookKnob(); } catch (e) { /* the panel's key handling still works */ }
            try { hookClock(); } catch (e) { /* the browser's clock, then */ }
            if (state.open && where() !== state.openedAt) { show(false); }
            if (el.home && homeWanted() !== homeShown) { render(); }
            if (el.cp && !!CP_CTX[where()] !== cpCtx) { render(); }
        }, 300);
    }

    function start() {
        if (!document.body || !window.framework) { setTimeout(start, 200); return; }
        build();
        render();
        hmiLog("hmi start " + location.href);
        // A script error anywhere on the page, once per message: the HMI's
        // own handler (if any) still runs.
        var prevError = window.onerror;
        window.onerror = function (msg, url, line) {
            hmiLog("js error " + msg + " " + String(url || "").split("/").pop() + ":" + line);
            return (typeof prevError === "function") ? prevError.apply(this, arguments) : false;
        };
        // With a WebSocket to try, the first tick (POLL_MS on) polls only if
        // it has brought nothing by then: a poll at every start for data
        // the socket brings a moment later is what this is to avoid.
        if (wsUsable()) { wsTick(new Date().getTime()); } else { poll(); }
        setInterval(tick, POLL_MS);
        setTimeout(render, PREF_WAIT_MS + 50);   // no data by then: the defaults
        watch();
    }

    // The saved settings as the stock HMI gets its own from MMUI at every
    // start: tpmsd.lua keeps cfg.js beside the cfg file, so they are here at
    // once, not when the daemon and the loopback service are up (which is
    // when data.json brings them, and the screen showed the defaults until
    // then). Same file:// load as tpms.js itself; no query string on a
    // file:// URL. Missing (a first start): data.json still brings them.
    function savedLoad() {
        var s = document.createElement("script");
        window.TPMS_SAVED = function (c) {
            window.TPMS_SAVED = null;
            adoptCfg(c);
            if (el.view) { render(); }
        };
        s.onerror = function () { if (s.parentNode) { s.parentNode.removeChild(s); } };
        s.src = BASE + "../cfg.js";
        (document.getElementsByTagName("head")[0] || document.documentElement).appendChild(s);
    }

    cfgLoad();
    savedLoad();
    start();
})();
