// Copyright (c) 2026 Dang Khoa. All rights reserved.
// Synthetic BLE receiver for testing Mazda TPMS 0.9.14 multi-brand.
// ESP32-C3 SuperMini, Arduino ESP32 3.3.2, NimBLE-Arduino 2.3.7.
// USB CDC on boot. No external wiring, no RF433 receiver, no real tyres.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <atomic>
#include "packets.h"

enum Mode { THACO = 0, ICAR = 1, MAI = 2 };
static Mode mode = ICAR;
static const char *FW_VERSION = "0.1.1";
static demo::Scenario scenario = demo::NORMAL;
static Preferences prefs;
static NimBLEServer *server;
static NimBLECharacteristic *stream;
static NimBLEAdvertising *adv;
static std::atomic<bool> connected(false), subscribed(false), bleStart(false), reAdvertise(false);
static std::atomic<uint16_t> peerHandle(0xffff);
static uint8_t macLE[6];
static bool paused;
static uint32_t lastTick, lastStatus, holdFrom, lastAdvRetry;
static unsigned frameIndex, sent, failures;
static char command[48];
static size_t commandLen;
static bool overlong;

static const char *modeName() {
    return mode == THACO ? "THACO" : mode == ICAR ? "ICAR" : "70mai";
}
static const char *scenarioName() {
    return scenario == demo::LOW_FL ? "LOW FL 1.4bar" : scenario == demo::HOT_RR ? "HOT RR 90C" : "NORMAL";
}
static void hexLog(const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; ++i) Serial.printf("%02x", b[i]);
    Serial.println();
}
static void status() {
    Serial.printf("STATUS fw=%s mode=%s case=%s paused=%d connected=%d notify=%d BLE=%d sent=%u failures=%u addr=%s\n",
        FW_VERSION, modeName(), scenarioName(), paused, connected.load(), subscribed.load(), bleStart.load(),
        sent, failures, NimBLEDevice::getAddress().toString().c_str());
}
static void help() {
    Serial.println("SYNTHETIC TPMS ONLY - not a real receiver or tyre measurement");
    Serial.println("mode icar | mode thaco | mode 70mai  (save and restart)");
    Serial.println("normal | low | hot | pause | resume | drop | status | help");
    Serial.println("Hold BOOT for 1s during normal running: ICAR -> THACO -> 70mai -> ICAR");
    Serial.println("Normal FL/FR/RL/RR: 2.3/2.4/2.5/2.6bar, 30/31/32/33C");
}
static void changeMode(Mode next) {
    Serial.printf("Save mode %s, restart...\n", next == THACO ? "THACO" : next == ICAR ? "ICAR" : "70mai");
    prefs.putUChar("mode", static_cast<uint8_t>(next));
    Serial.flush();
    delay(150);
    ESP.restart();
}
class ServerEvents : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer *, NimBLEConnInfo &info) override {
        peerHandle = info.getConnHandle();
        subscribed = false; bleStart = false; connected = true;
        Serial.printf("CONNECT handle=%u (only connect Mazda while testing)\n", info.getConnHandle());
    }
    void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int reason) override {
        connected = false; subscribed = false; bleStart = false; peerHandle = 0xffff;
        reAdvertise = true;
        Serial.printf("DISCONNECT reason=%d; will advertise again\n", reason);
    }
} serverEvents;
class StreamEvents : public NimBLECharacteristicCallbacks {
    void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &, uint16_t value) override {
        subscribed = (value & 1) != 0;
        Serial.printf("CCCD notify=%d\n", subscribed.load());
    }
    void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &) override {
        auto v = c->getValue();
        if (mode == THACO && v.size() == 3 && v[0] == 'B' && v[1] == 'L' && v[2] == 'E') {
            bleStart = true;
            Serial.println("WRITE BLE accepted; THACO stream enabled");
        } else Serial.printf("WRITE ignored length=%u\n", static_cast<unsigned>(v.size()));
    }
} streamEvents;

static bool updateMai() {
    uint8_t b[24];
    size_t n = demo::mai(b, demo::readings(scenario), macLE, scenario);
    NimBLEAdvertisementData ad;
    if (!ad.setFlags(0x06) || !ad.setManufacturerData(b, n)) return false;
    if (!adv->setAdvertisementData(ad)) return false;
    // Payload = flags (3) + length/type/manufacturer (26) = 29 <= 31.
    Serial.print("AD manufacturer TEST "); hexLog(b, n);
    return true;
}
static void runCommand(const char *s) {
    if (!strcmp(s, "mode thaco")) changeMode(THACO);
    else if (!strcmp(s, "mode icar")) changeMode(ICAR);
    else if (!strcmp(s, "mode 70mai")) changeMode(MAI);
    else if (!strcmp(s, "normal")) scenario = demo::NORMAL;
    else if (!strcmp(s, "low")) scenario = demo::LOW_FL;
    else if (!strcmp(s, "hot")) scenario = demo::HOT_RR;
    else if (!strcmp(s, "pause")) { paused = true; if (mode == MAI) adv->stop(); }
    else if (!strcmp(s, "resume")) { paused = false; if (mode == MAI) { updateMai(); adv->start(); } }
    else if (!strcmp(s, "drop")) {
        if (server && peerHandle.load() != 0xffff) server->disconnect(peerHandle.load());
        else Serial.println("No GATT connection; use pause/resume for 70mai");
    }
    else if (!strcmp(s, "help")) help();
    else if (strcmp(s, "status")) Serial.println("Unknown command; type help");
    status();
}
void setup() {
    Serial.begin(115200); // Never wait for USB: also works from a power bank.
    pinMode(9, INPUT_PULLUP); // C3 SuperMini BOOT; no external wiring.
    pinMode(8, OUTPUT); digitalWrite(8, HIGH); // common SuperMini blue LED, active low
    prefs.begin("tpms-demo", false);
    uint8_t saved = prefs.getUChar("mode", ICAR);
    mode = saved <= MAI ? static_cast<Mode>(saved) : ICAR;
    const char *name = mode == THACO ? "CX5-C3-TEST" : mode == ICAR ? "ICAR-C3-TEST" : "70mai-C3-TEST";
    NimBLEDevice::init(name);
    NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC); // stable, matches embedded 70mai MAC
    NimBLEDevice::setMTU(23);
    NimBLEDevice::setPower(3);
    auto addr = NimBLEDevice::getAddress();
    memcpy(macLE, addr.getVal(), sizeof macLE);
    adv = NimBLEDevice::getAdvertising();
    adv->setMinInterval(160); adv->setMaxInterval(160); // 100ms, legacy 1M PHY
    adv->enableScanResponse(false);
    bool ok;
    if (mode == MAI) {
        adv->setConnectableMode(BLE_GAP_CONN_MODE_NON);
        ok = updateMai();
    } else {
        server = NimBLEDevice::createServer();
        server->setCallbacks(&serverEvents);
        auto svc = server->createService(NimBLEUUID(static_cast<uint16_t>(0xffe0)));
        uint32_t properties = NIMBLE_PROPERTY::NOTIFY;
        if (mode == THACO) properties |= NIMBLE_PROPERTY::WRITE_NR;
        stream = svc->createCharacteristic(NimBLEUUID(static_cast<uint16_t>(mode == THACO ? 0xffe1 : 0xffe4)), properties);
        stream->setCallbacks(&streamEvents); // NimBLE creates 2902 automatically.
        svc->start();
        NimBLEAdvertisementData ad;
        ok = ad.setFlags(0x06) && ad.setCompleteServices(NimBLEUUID(static_cast<uint16_t>(0xffe0))) && ad.setName(name);
        ok = ok && adv->setAdvertisementData(ad);
    }
    if (!ok || !adv->start()) { ++failures; Serial.println("ERROR: advertisement setup/start failed"); }
    delay(250); help(); status();
}
void loop() {
    uint32_t now = millis();
    unsigned pulses = mode == ICAR ? 1 : mode == THACO ? 2 : 3;
    unsigned phase = now % 2000;
    digitalWrite(8, phase < pulses * 300 && phase % 300 < 120 ? LOW : HIGH);
    // Ignore BOOT during the first two seconds after USB flashing/reset.
    if (now > 2000 && digitalRead(9) == LOW) {
        if (!holdFrom) holdFrom = now;
        if (now - holdFrom >= 1000) changeMode(mode == ICAR ? THACO : mode == THACO ? MAI : ICAR);
    } else holdFrom = 0;
    while (Serial.available()) {
        char c = static_cast<char>(Serial.read());
        if (c == '\r' || c == '\n') {
            if (!overlong && commandLen) { command[commandLen] = 0; runCommand(command); }
            if (overlong) Serial.println("Command too long, ignored");
            commandLen = 0; overlong = false;
        } else if (commandLen + 1 < sizeof command && !overlong) command[commandLen++] = c;
        else overlong = true;
    }
    if (reAdvertise.load() && !connected.load() && now - lastAdvRetry >= 1000) {
        lastAdvRetry = now;
        if (adv->start()) reAdvertise = false;
        else { ++failures; Serial.println("ERROR: re-advertise failed; retrying"); }
    }
    if (now - lastTick >= (mode == MAI ? 2000u : 250u)) {
        lastTick = now;
        if (!paused && mode == MAI) {
            if (updateMai()) ++sent; else ++failures;
        } else if (!paused && connected.load() && subscribed.load() && (mode == ICAR || bleStart.load())) {
            uint8_t b[10]; auto w = demo::readings(scenario);
            size_t n = mode == ICAR ? demo::icar(b, w, frameIndex % 4) : demo::thaco(b, w, frameIndex % 2 != 0, scenario);
            if (stream->notify(b, n)) {
                ++sent; ++frameIndex; Serial.print("TX "); hexLog(b, n);
            } else ++failures;
        }
    }
    if (now - lastStatus >= 5000) { lastStatus = now; status(); }
    delay(5);
}
