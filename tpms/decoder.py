"""Reference decoder for the THACO TPMS receiver's BLE frames (see PROTOCOL.md).

Turns the 8-byte notifications into the data.json the HMI add-on reads. The
simulator uses it, and the on-car daemon must produce the same JSON.

    d = Decoder()
    d.feed(bytes.fromhex("55AA0011 17171617"))
    d.to_json(now)
"""
import json
import time

TYRES = ("fl", "fr", "rl", "rr")          # byte order 4..7
ALARM_BITS = {"fl": 0x10, "fr": 0x20, "rl": 0x40, "rr": 0x80}   # status byte, high nibble


def checksum(b):
    """The box's ninth byte (PROTOCOL.md): bytes 2..7 + 0xEA, mod 255, inverted."""
    s = sum(b[2:8]) + 234
    while s > 255:
        s -= 255
    return ~s & 0xFF


class Decoder:
    def __init__(self):
        self.tyres = {k: {"p": None, "temp": None, "batt": None, "alarm": False} for k in TYRES}
        self.limits = {"low": None, "high": None, "temp": None}
        self.last = None            # time of the last good frame
        self.connected = False

    def feed(self, frame, now=None):
        """Apply one notification. Returns what its last frame was, or None
        if nothing in it decoded.

        Every frame that starts with 55 AA is taken, as tpmsd.lua does. The
        box's frames are nine bytes and the ninth is the checksum. Eight
        bytes alone (the old fixtures) or followed by the next 55 AA are
        taken without one; a bad checksum moves on by one byte."""
        b, i, kind = bytes(frame), 0, None
        while i + 8 <= len(b):
            if b[i] != 0x55 or b[i + 1] != 0xAA:
                i += 1
                continue
            f = b[i:i + 8]
            if i + 8 == len(b) or b[i + 8:i + 10] == b"\x55\xaa":
                step = 8
            elif b[i + 8] == checksum(f):
                step = 9
            else:
                i += 1
                continue
            k = self._frame(f)
            if k:
                kind = k
                self.connected = True
                # only a reading makes the data fresh (REVIEW-1.0.9): a status,
                # battery or limits frame, or the no-sensor 77 88 00 00 00 00,
                # does not
                if k in ("pressure", "temperature"):
                    self.last = time.time() if now is None else now
            i += step
        return kind

    def _frame(self, b):
        """One 8-byte frame. Returns its kind, or None."""
        if b[3] in (0x11, 0x00) and (b[2] == 0x00 or b[2] & 0x0F == 0x04):
            for k in TYRES:
                self.tyres[k]["alarm"] = bool(b[2] & ALARM_BITS[k])
            if b[3] != 0x11:                      # the app only stores pressures then
                return "status"
            for i, k in enumerate(TYRES):
                # 0xFF: no reading for that tyre (25.5 bar is not a tyre)
                self.tyres[k]["p"] = None if b[4 + i] == 0xFF else b[4 + i] / 10.0
            return "pressure"
        if b[2] == 0x77 and b[3] == 0x88:
            # Trip 14b (10 Oct 2026): a box that has heard no sensor yet
            # sends 55 AA 00 00 FF FF FF FF and 55 AA 77 88 00 00 00 00.
            # All four 0 is that frame, not four tyres at 0 degC; a 0 for a
            # tyre with no pressure is no reading either.
            if not any(b[4:8]):
                return "status"
            for i, k in enumerate(TYRES):
                t = b[4 + i]
                self.tyres[k]["temp"] = None if (t == 0 and self.tyres[k]["p"] is None) else t
            return "temperature"
        if b[2] == 0xF9 and b[3] == 0xAC:
            for i, k in enumerate(TYRES):
                self.tyres[k]["batt"] = b[4 + i]
            return "battery"
        if b[2] == 0x97 and b[3] == 0x23:
            self.limits = {"low": b[4] / 10.0, "high": b[5] / 10.0, "temp": b[6]}
            return "limits"
        return None

    def to_dict(self, now=None):
        now = time.time() if now is None else now
        age = None if self.last is None else round(now - self.last, 1)
        # connected: the box sent a frame that decoded, a reading or not
        # (tpmsd.lua: bridge up and a frame); age: since the last reading
        return {"connected": self.connected,
                "age": age, "tyres": self.tyres, "limits": self.limits}

    def to_json(self, now=None):
        return json.dumps(self.to_dict(now), separators=(",", ":"))


# ------------------------------------------------- sensors that broadcast
# No box: the sensor's own advertising data (the library's A lines). The
# daemon (tpmsd.lua BRANDS) must decode these exactly the same way.

def ad_parse(b):
    """advertising data -> {"name", "uuid": set of 16-bit, "mfr": bytes}"""
    ad, i = {"name": None, "uuid": set(), "mfr": None}, 0
    while i < len(b):
        n = b[i]
        if n == 0 or i + 1 + n > len(b):
            break
        t, v = b[i + 1], b[i + 2:i + 1 + n]
        if t in (0x08, 0x09):
            ad["name"] = v.decode("latin-1")
        elif t in (0x02, 0x03):
            for j in range(0, len(v) - 1, 2):
                ad["uuid"].add(v[j] | v[j + 1] << 8)
        elif t in (0x06, 0x07):
            for j in range(0, len(v) - 15, 16):
                u = v[j:j + 16]
                if u[:12] == bytes.fromhex('fb349b5f8000008000100000') and u[14:] == b'\x00\x00':
                    ad["uuid"].add(u[12] | u[13] << 8)
        elif t == 0xFF:
            ad["mfr"] = v
        i += n + 1
    return ad


def _r2(x):
    import math
    return math.floor(x * 100 + 0.5) / 100


def decode_adv(data, br_offset=14.5):
    """advertising data (bytes) -> (brand, readings); ("?", {}) if no
    decoder knows it."""
    ad = ad_parse(bytes(data))
    m = ad["mfr"]
    # ZEEPIN / TP630 ("BLE TPMS"): 00 01, sensor 80..83, id, Pa u32 LE,
    # 0.01 C s32 LE, battery %, alarm
    if m is not None and len(m) == 18 and m[0] == 0x00 and m[1] == 0x01:
        p = _r2(int.from_bytes(m[8:12], "little") / 100000)
        temp = _r2(int.from_bytes(m[12:16], "little", signed=True) / 100)
        slot = m[2] - 0x7F if 0x80 <= m[2] <= 0x83 else None
        # display guard (no tyre is over 6.5 bar or outside -40..125 C),
        # not a protocol rule; a battery over 100 % is not shown
        if p > 6.5 or not -40 <= temp <= 125:
            return "TP630", {"alarm": False, "invalid": True, "slot": slot}
        return "TP630", {"p": p, "temp": temp, "batt": m[16] if m[16] <= 100 else None,
                         "alarm": m[17] != 0, "slot": slot}
    # "BR", service 0x27A5: status, 0.1 V, C, 0.1 psi absolute (BE), check
    # (github.com/andi38/TPMS; github.com/upiir/arduino_tpms_tire_pressure)
    if m is not None and len(m) == 7 and (ad["name"] == "BR" or 0x27A5 in ad["uuid"]):
        t = m[2] - 256 if m[2] >= 128 else m[2]
        psi = (m[3] << 8 | m[4]) / 10 - br_offset
        return "BR", {"p": _r2(psi * 0.0689476) if psi >= 0 else None, "temp": t, "volt": m[1] / 10,
                      "alarm": bool(m[0] & 0x80), "estimated": True, "invalid": psi < 0}
    # VIETMAP BT10 (Malide TPMS SDK in the VIETMAP Live APK, VIETMAP.md):
    # iBeacon 02 15 + this proximity UUID, any company; minor = 2.5 kPa,
    # then bit 7 id / bits 6..0 C + 40 (7F = none). APK-derived, no capture.
    if m is not None and len(m) == 25 and m[2:4] == b"\x02\x15" and m[4:20] == VIETMAP_UUID:
        t = m[23] & 0x7F
        return "VIETMAP", {"p": _r2(m[22] * 2.5 / 100), "temp": t - 40 if t != 0x7F else None, "alarm": False}
    return "?", {}


VIETMAP_UUID = bytes.fromhex("858c8986eb1041b2b39e81bf7734b6eb")


def decode_70mai(data, address):
    """Experimental T01/T02 receiver advertising, recovered from APK 4.4.0.

    One T01 was captured on a PC (fixtures/70mai-t01-real-2026-10-27.json);
    not yet tried on the car or compared with the official app. One
    receiver carries four wheels, unlike decode_adv's single sensors.
    leak (byte 3 bit 7) and fault (byte 2 bit 1) are kept apart from the
    pressure/temperature flags: the HMI warns of them whatever its limits.
    """
    m = ad_parse(bytes(data))["mfr"]
    if m is None or not 24 <= len(m) <= 27 or len(address) != 12:
        return None
    if m[2:8][::-1].hex() != address.lower():
        return None
    tyres = {}
    for i, wheel in enumerate(("fl", "fr", "rr", "rl")):
        p, t, flags, alarms = m[8 + 4 * i:12 + 4 * i]
        valid = not flags & 8
        tyres[wheel] = {"p": p / 10 if valid else None,
                        "temp": (t - 256 if t >= 128 else t) if valid else None,
                        "batt": None, "low_batt": bool(valid and flags & 4),
                        "alarm": bool(valid and (flags & 2 or alarms & 0xf8)),
                        "leak": bool(valid and alarms & 0x80),
                        "fault": bool(valid and flags & 2)}
    return tyres


def decode_tw50(data):
    """VIETMAP TW50 receiver notification (TW50.md; from the app, synthetic
    vectors only). 80 81..84 = a wheel's event: kPa LE16 at 2-3, signed C at
    4, battery at 5 (an event with 0 is dropped, low under 10), byte 10 a
    warning code kept raw. Returns (wheel, reading) or None; tpmsd.lua's
    tw50_feed must agree."""
    b = bytes(data)
    if len(b) < 11 or b[0] != 0x80 or not 0x81 <= b[1] <= 0x84 or b[5] == 0:
        return None
    wheel = TYRES[b[1] - 0x81]
    p = (b[2] | b[3] << 8) / 100
    t = b[4] - 256 if b[4] >= 128 else b[4]
    # display guard, as TP630's: the byte is signed, so -128 is possible
    if p > 6.5 or not -40 <= t <= 125:
        return wheel, {"alarm": False, "invalid": True}
    r = {"p": p, "temp": t, "alarm": False, "low_batt": b[5] < 10}
    if b[10]:
        r["warn"] = b[10]
    return wheel, r


def frame(text):
    """'55 AA 00 11 17 17 16 17' -> bytes"""
    return bytes.fromhex(text.replace(" ", ""))


if __name__ == "__main__":
    # Self-test against the examples in PROTOCOL.md.
    d = Decoder()
    assert d.feed(frame("55 AA 00 11 17 17 16 17"), now=0) == "pressure"
    assert [d.tyres[k]["p"] for k in TYRES] == [2.3, 2.3, 2.2, 2.3]
    assert d.feed(frame("55 AA 14 11 0E 17 16 17"), now=1) == "pressure"
    assert d.tyres["fl"]["alarm"] and not d.tyres["fr"]["alarm"] and d.tyres["fl"]["p"] == 1.4
    assert d.feed(frame("55 AA C4 11 17 17 0E 0E"), now=2) == "pressure"
    assert [d.tyres[k]["alarm"] for k in TYRES] == [False, False, True, True]
    assert d.feed(frame("55 AA 77 88 1E 1F 1D 1E"), now=3) == "temperature"
    assert [d.tyres[k]["temp"] for k in TYRES] == [30, 31, 29, 30]
    assert d.feed(frame("55 AA 97 23 12 20 4B 00"), now=4) == "limits"
    assert d.limits == {"low": 1.8, "high": 3.2, "temp": 75}
    assert d.feed(frame("55 AA 00 00 00 00 00 00"), now=5) == "status"     # status only
    assert d.tyres["rl"]["p"] == 1.4 and not d.tyres["rl"]["alarm"]         # pressures kept, alarm cleared
    assert d.feed(frame("55 AA 99 11 00 00 00 00")) is None                 # low nibble != 4
    # trip 14b: what the box sends before it has heard any sensor
    e = Decoder()
    assert e.feed(frame("55 AA 00 00 FF FF FF FF"), now=0) == "status"
    assert e.feed(frame("55 AA 77 88 00 00 00 00"), now=0) == "status"
    assert e.last is None                                                    # nothing read yet
    assert [e.tyres[k]["p"] for k in TYRES] == [None] * 4
    assert [e.tyres[k]["temp"] for k in TYRES] == [None] * 4
    assert e.feed(frame("55 AA 00 11 17 FF 16 17"), now=1) == "pressure"     # one tyre unheard
    assert e.feed(frame("55 AA 77 88 1E 00 1D 00"), now=1) == "temperature"
    assert [e.tyres[k]["p"] for k in TYRES] == [2.3, None, 2.2, 2.3]
    assert [e.tyres[k]["temp"] for k in TYRES] == [30, None, 29, 0]          # rr: a real 0 degC
    assert d.feed(frame("12 34")) is None
    assert d.to_dict(now=10)["age"] == 7.0      # limits at 4, status at 5: no reading
    # two frames in one notification, both taken (REVIEW-1.0.9 P3)
    m = Decoder()
    assert m.feed(frame("55aa001118191919a0 55aa77881e1f1d1e" + "%02x" % checksum(frame("55aa77881e1f1d1e"))),
                  now=0) == "temperature"
    assert m.tyres["fl"]["p"] == 2.4 and m.tyres["fl"]["temp"] == 30
    # broadcasting sensors (the published examples, the TP630 at 2.3 bar)
    b, r = decode_adv(bytes.fromhex("02010613ff000180eaca108a7870820300e60a00005b00"))
    assert b == "TP630" and r == {"p": 2.3, "temp": 27.9, "batt": 91, "alarm": False, "slot": 1}, r
    b, r = decode_adv(bytes.fromhex("0303a5270308425208ff281d130105a376"))
    assert b == "BR" and r == {"p": 0.8, "temp": 19, "volt": 2.9, "alarm": False,
                              "estimated": True, "invalid": False}, r   # 11.6 psi
    # upiir/arduino_tpms_tire_pressure's capture: 80 1f 1a 0092 1474 = a sensor
    # open to the air (14.6 psi absolute), 3.1 V, 26 C, status bit 7 = no pressure
    b, r = decode_adv(bytes.fromhex("0303a52708ff801f1a00921474"))
    assert b == "BR" and r == {"p": 0.01, "temp": 26, "volt": 3.1, "alarm": True,
                              "estimated": True, "invalid": False}, r
    assert decode_adv(bytes.fromhex("050954504d53"))[0] == "?"                        # name "TPMS" only
    print("decoder self-test OK")
