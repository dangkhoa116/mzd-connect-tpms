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


class Decoder:
    def __init__(self):
        self.tyres = {k: {"p": None, "temp": None, "batt": None, "alarm": False} for k in TYRES}
        self.limits = {"low": None, "high": None, "temp": None}
        self.last = None            # time of the last good frame
        self.connected = False

    def feed(self, frame, now=None):
        """Apply one notification. Returns what it was, or None if ignored."""
        b = bytes(frame)
        if len(b) < 8 or b[0] != 0x55 or b[1] != 0xAA:
            return None
        kind = None
        if b[3] in (0x11, 0x00) and (b[2] == 0x00 or b[2] & 0x0F == 0x04):
            for k in TYRES:
                self.tyres[k]["alarm"] = bool(b[2] & ALARM_BITS[k])
            if b[3] == 0x11:                      # the app only stores pressures then
                for i, k in enumerate(TYRES):
                    # 0xFF: no reading for that tyre (25.5 bar is not a tyre)
                    self.tyres[k]["p"] = None if b[4 + i] == 0xFF else b[4 + i] / 10.0
            kind = "pressure"
        elif b[2] == 0x77 and b[3] == 0x88:
            for i, k in enumerate(TYRES):
                # Trip 14b (10 Oct 2026): a box that has heard no sensor yet
                # sends 55 AA 00 00 FF FF FF FF and 55 AA 77 88 00 00 00 00.
                # A 0 for a tyre with no pressure is that, not 0 degC.
                t = b[4 + i]
                self.tyres[k]["temp"] = None if (t == 0 and self.tyres[k]["p"] is None) else t
            kind = "temperature"
        elif b[2] == 0xF9 and b[3] == 0xAC:
            for i, k in enumerate(TYRES):
                self.tyres[k]["batt"] = b[4 + i]
            kind = "battery"
        elif b[2] == 0x97 and b[3] == 0x23:
            self.limits = {"low": b[4] / 10.0, "high": b[5] / 10.0, "temp": b[6]}
            kind = "limits"
        if kind:
            self.last = time.time() if now is None else now
            self.connected = True
        return kind

    def to_dict(self, now=None):
        now = time.time() if now is None else now
        age = None if self.last is None else round(now - self.last, 1)
        return {"connected": self.connected and self.last is not None,
                "age": age, "tyres": self.tyres, "limits": self.limits}

    def to_json(self, now=None):
        return json.dumps(self.to_dict(now), separators=(",", ":"))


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
    assert d.feed(frame("55 AA 00 00 00 00 00 00"), now=5) == "pressure"   # status only
    assert d.tyres["rl"]["p"] == 1.4 and not d.tyres["rl"]["alarm"]         # pressures kept, alarm cleared
    assert d.feed(frame("55 AA 99 11 00 00 00 00")) is None                 # low nibble != 4
    # trip 14b: what the box sends before it has heard any sensor
    e = Decoder()
    assert e.feed(frame("55 AA 00 00 FF FF FF FF"), now=0) == "pressure"
    assert e.feed(frame("55 AA 77 88 00 00 00 00"), now=0) == "temperature"
    assert [e.tyres[k]["p"] for k in TYRES] == [None] * 4
    assert [e.tyres[k]["temp"] for k in TYRES] == [None] * 4
    assert e.feed(frame("55 AA 00 11 17 FF 16 17"), now=1) == "pressure"     # one tyre unheard
    assert e.feed(frame("55 AA 77 88 1E 00 1D 00"), now=1) == "temperature"
    assert [e.tyres[k]["p"] for k in TYRES] == [2.3, None, 2.2, 2.3]
    assert [e.tyres[k]["temp"] for k in TYRES] == [30, None, 29, 0]          # rr: a real 0 degC
    assert d.feed(frame("12 34")) is None
    assert d.to_dict(now=10)["age"] == 5.0
    print("decoder self-test OK")
