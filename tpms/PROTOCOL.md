# THACO TPMS receiver: Bluetooth protocol

This document describes THACO. Other brands have separate evidence and
limitations: [ICAR experimental](ICAR.md), [70mai experimental](70MAI.md),
and [BR estimated gauge pressure](BR.md). BR uses an atmospheric offset and
is not presented as a direct gauge-pressure measurement.

Reverse-engineered from the iOS app `TpmsThacoV1` 1.7 (bundle
`org.reactjs.native.example.TpmsThacoV1`, React Native, Hermes bytecode v96),
decompiled with `hermes-dec`, and **confirmed on the wire on 5 Oct 2026**: the
laptop (170 frames) and the ESP32 bridge v2 (634 frames in 2 min) both read the
real box, and every frame decoded to the right `data.json`.

Seen on the wire, beyond what the app's code shows: frames are **nine bytes
including the checksum** (the same checksum the commands use - `86` and `A0`
below check out), pressure and temperature frames alternate every ~0.2 s, and
the box starts sending as soon as notifications are on, before `BLE` is written.
The box advertises flags `06` (LE only, BR/EDR not supported). No battery,
limit or alarm frames came in either 2-minute window.

```
55 AA 00 11 18 19 19 19 A0   -> FL 2.4 FR 2.5 RL 2.5 RR 2.5 bar   (real)
55 AA 77 88 23 22 24 25 86   -> 35 34 36 37 degC                   (real)
```

Re-read in full on **4 Oct 2026** against a fresh decompile of the same bundle
(`decomp.js`, 309k lines). Everything already written here was confirmed line by
line, and the three gaps it flagged - the rotation command, the alert-limit write
and the connect timings - are now filled in. Nothing had to be corrected.

**Cross-checked the same day against the Android app** `com.TpmsThaco` **1.13**
(a different build, two versions later, decompiled from its own Hermes bundle -
also bytecode v96, so the two are directly comparable). Every command, the
checksum, all three connect waits and the whole receive parser are **identical**.
1.13 adds the two acknowledgement frames marked below. Notes and evidence:
`thaco-apk/ANDROID-APP.md` (private, outside this repo).

## The hardware

The phone does **not** talk to the tyre sensors. The sensors talk to a receiver
box in the car, and the box exposes a cheap **BLE-to-serial module** (HM-10
style). The app is a thin client that turns a byte stream into pictures. The
same app covers Mazda (CX-3, CX-5, CX-8, Mazda 3, Mazda 6), Kia and Peugeot.

| Item | Value |
| --- | --- |
| Service | `0000FFE0-0000-1000-8000-00805F9B34FB` |
| Characteristic | `0000FFE1-0000-1000-8000-00805F9B34FB` (notify + write-without-response) |
| Device name | The app matches on **two** name fragments chosen by the stored car model - **`CX5-`** or **`TTC`** for a CX-5 (`CX3-`, `CX8-`, `M3-`, `M6-` for the other Mazdas; `P2-`/`P3-`/`P5-` or `PEUGEOT`, `K3-` for Peugeot/Kia). **Confirmed on the air (4 Oct 2026):** this car's box advertises as **`CX5-2S180855`** (seen in an Android BLE scan, THACO app closed) — `CX5-` + an 8-char serial |
| Radio | The box's BLE address `48:A3:BD:..` is a public address in a **Texas Instruments** block (OUI registered 12 Jan 2024). TI's standalone BLE chips used in serial modules like this (CC2541 in the HM-10/JDY-08/AT-09 family, CC26xx) are single-mode BLE; TI's only BR/EDR parts are the CC256x host controllers, which need a separate host and are not what an HM-10-style box carries. So the box is almost certainly **LE-only** - strong evidence, not proof; the advertising flags settle it |
| Pairing | None in iOS Settings. The app connects directly, and the box's name looks like the car, which is why it feels like "connecting to the car" |

## Session

The app's own sequence, with its waits (they are explicit `setTimeout`s in the
bundle, and this is the only client known to work with this box, so copy them):

1. Scan: `scan([], 3, true)` - no service filter, 3 s, duplicates allowed.
   It matches the peripheral by **name**, not by service UUID.
2. Connect.
3. **Wait 900 ms**, then discover services.
4. **Wait 200 ms**, then **enable notifications** on FFE1.
5. **Wait 500 ms**, then **write the ASCII bytes `BLE`** (`42 4C 45`) to FFE1,
   without response. That starts the data stream.
6. Frames arrive as notifications.

If the app is connected but no data arrives, it repeats steps 3-5 on the open
link (`CheckConnectedRxDataBLE`) rather than reconnecting. The bridge firmware
does the same after `RESTART_STREAM_MS`.

The app never bonds (`createBond` is in the library but unused) and never
requests a larger MTU.

## Frames (receiver → phone)

All frames start with `55 AA`. Bytes 4–7 are always **FL, FR, RL, RR**.

| Bytes 2–3 | Meaning | Bytes 4–7 decode |
| --- | --- | --- |
| `S` `11` | **Pressures + alarm status** | `byte / 10` = pressure in bar (2.3 bar is sent as `0x17`; the app's default unit is `Bar`, and its unit conversion hasn't been traced) |
| `77 88` | **Temperatures** | `byte` = °C (no offset in the app) |
| `F9 AC` | **Sensor batteries** | `byte` = raw level (unit unknown) |
| `97 23` | **Alert limits** (reply) | byte 4 `/10` = low-pressure limit, byte 5 `/10` = high limit, byte 6 = temperature limit |
| `97 21` | Settings acknowledged | none |
| `F7 F7` | **Rotation accepted** (reply to `55 AA F7 nn`) | none |
| `F7 00` | Rotation: the other outcome, presumably refused | none |
| `EF 33` | Sensor matching in progress | byte 7 `01` is a second state flag |
| `EF 44` | Sensor matching finished or timed out | none |

The four acknowledgement rows come from the **Android 1.13** build; the iOS 1.7
build sends the same commands but never looks for a reply. The alert codes behind
them (1, 2, 10) are the app's own UI numbers and were not traced to their text,
so "accepted" and "refused" are inference - which frame reaches which handler is
not.

### Status byte `S` (pressure frame)

- `00`: all four tyres normal.
- Otherwise the **low nibble is 4** and the **high nibble is a bitmask** of
  tyres in alarm: `1` FL, `2` FR, `4` RL, `8` RR.
  For example `14` = FL, `84` = RR, `C4` = both rears, `F4` = all four.
- The app accepts the frame when byte 3 is `11` or `00`, but only **stores
  the pressures when byte 3 is `11`**.

### Example (made up, for testing a decoder)

```
55 AA 00 11 17 17 16 17   -> OK; FL 2.3 FR 2.3 RL 2.2 RR 2.3 bar
55 AA 14 11 0E 17 16 17   -> FL alarm; FL 1.4 bar
55 AA 77 88 1E 1F 1D 1E   -> 30 31 29 30 degC
```

## Commands (phone → receiver)

Apart from the ASCII `BLE` that starts the stream, every command is **nine raw
bytes**: `55 AA` + two type bytes + four payload bytes + a checksum. They go to
the same FFE1 characteristic, write-without-response.

| Command | Meaning |
| --- | --- |
| `BLE` (ASCII `42 4C 45`) | start the data stream |
| `55 AA 97 22 00 00 00 00 ck` | **read the alert limits**; the box answers `97 23`. The settings screen sends this every **3 s** while it is open |
| `55 AA 97 20 lo hi tC 00 ck` | **set the alert limits**: `lo` = low-pressure limit × 10, `hi` = high-pressure limit × 10, `tC` = temperature limit in °C |
| `55 AA F7 nn 00 00 00 00 ck` | **swap two tyre positions** inside the box (see below) |
| `55 AA EF 22 00 00 00 00 ck` | enter sensor-matching mode ("match tire") |
| `55 AA 12 04 17 00 00 00 ck` | match one sensor - seen once, for the rear-left wheel; the per-wheel byte was not isolated |

### Tyre rotation is a box command, not an app setting

The app's "exchange tyres" screen asks for two wheels and sends one of six
commands. **The box itself remembers the swap**, which is why the app has no
local mapping to store.

| `nn` | Swaps |
| --- | --- |
| `10` | FL ↔ RL (left side) |
| `20` | FR ↔ RR (right side) |
| `30` | FL ↔ FR (front axle) |
| `40` | RL ↔ RR (rear axle) |
| `50` | FL ↔ RR (diagonal) |
| `60` | FR ↔ RL (diagonal) |

Our HMI deliberately does **not** send these: it keeps the rotation on the car
side (`/data_persist/tpms/map`), so nothing we do can change the box's state or
disagree with the phone app. Worth knowing the box can do it, though - if the
owner ever rotates tyres in the THACO app, the box's own mapping changes under
our map and the two would compound.

### Checksum

Reproduced exactly from the app's `convertStringToHex`, oddities and all:

```python
def checksum(b):                  # b = the eight bytes before it
    s = sum(b[2:8]) + 234         # 0xEA; bytes 0-1 (55 AA) are NOT counted
    while s > 255:                # modulo 255, not 256
        s -= 255
    return ~s & 0xFF
```

`55 AA F7 10 00 00 00 00` therefore ends `0D`.

The app passes a ninth byte `0A` to that function, and the function **ignores
it** - the checksum takes its place. So the wire frame is nine bytes, not ten.
**Our decoders check it** (`tpmsd.lua`, `decoder.py`, 1.0.9): a nine-byte
frame whose checksum fails is dropped. All 634 frames of the 5 Oct capture
pass. Eight bytes with nothing after them, or followed by the next `55 AA`,
are the old test fixtures' frames without a checksum and are still taken.
A notification nothing decodes from does not make the data any newer.
Since 1.0.10 only a reading does: a pressure frame (`.. 11`) or a
temperature frame that is not all zero. A status frame (`.. 00`, alarms
only), battery or limits, and the no-sensor pair `00 00 FF FF FF FF` /
`77 88 00 00 00 00` (trip 14b) leave the data's age alone, so pressures
from before go stale on the screen as they should.

Bytes are written with `convertString.stringToBytes` (one `charCodeAt` per
character), **not** the UTF-8 variant, so values above `0x7F` go out as single
bytes.

## The app's settings (from the same decompiled bundle)

The THACO app has a settings screen with **low pressure limit**, **high
pressure limit** and **temperature limit** (AsyncStorage keys `@lowPressureLimit`,
`@highPressureLimit`, `@temperatureLimit`; handlers `setLowPressureLimitReceive`,
`setHighPressureLimitReceive`, `setTemperatureLimit` — "…saved to Async Storage"
after the box acknowledges, presumably the `97 21` reply). So the box's own
alarm thresholds — and with them when the box's buzzer sounds — are set from
the phone app. There is **no sound/buzzer/mute setting anywhere in the app**:
the audible alert is the receiver box's hardware, which is why the sound seems
to "come from the car" with no visible source.

The write frame is now known - `55 AA 97 20 lo hi tC 00 ck` above - so a car
screen *could* set the box's real limits. We are not going to: the HMI stays
read-only, because a wrong limit written to the box changes when its buzzer
sounds and the owner asked for no settings.

## Caveats in the app's own code

- It converts bytes with `toString(16)`, **without zero padding**, so `0x05`
  becomes `"5"` and `0x00` becomes `"0"`. A native decoder working on raw bytes
  is simpler and doesn't inherit this.
- One BLE notification is treated as one frame. There's no length or checksum
  check, so a frame split across notifications would be mis-read.
