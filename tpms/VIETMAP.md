# VIETMAP TPMS (experimental, 1.0.8 / 1.0.9)

Recovered from the **VIETMAP Live** app (`vn.vietmap.live`). There is no
sensor or receiver capture and no car trial yet. The vectors in the tests
are synthetic.

VIETMAP Live has exactly two TPMS models (`TpmsModel`): **BT10** and
**TW50**. TPMS shown through VIETMAP's HUD and Teyes are separate
integrations. 1.0.8 added BT10, 1.0.9 adds TW50.

## BT10 / Malide: sensors that broadcast

No receiver, no connection. Each sensor is an **iBeacon**. The decoding is
the **Malide TPMS SDK** (`com.malide.tpms.tpmssdk.SmartTPMSDataService`,
Flutter channel `vietmap_tpms`), in readable Java. The iOS app routes model
BT10 to that channel, which confirms the match (`TW50.md`, "Other models").

The SDK runs a plain LE scan and, for each scan record, looks for `02 15` at
offsets 2-5 (the iBeacon prefix after a company number). It does **not**
check the company number. It keeps only this proximity UUID (checked in the
bytecode, `onLeScan`):

```
858c8986-eb10-41b2-b39e-81bf7734b6eb
```

Manufacturer data (25 bytes):

| bytes | field |
| --- | --- |
| 0-1 | company number (anything) |
| 2-3 | `02 15` |
| 4-19 | proximity UUID above |
| 20-21 | major: low 16 bits of the sensor id |
| 22 | minor byte 1: pressure, × 2.5 |
| 23 | minor byte 2: bit 7 = top bit of the sensor id; bits 6..0 = temperature + 40 °C, `7F` = no temperature |
| 24 | tx power |

The SDK reads the minor as a little-endian 16-bit number. In wire order that
gives the byte meanings above. The id the app shows is that bit followed by
the major in hex. TPMS keys sensors by their Bluetooth address, like every
other broadcasting sensor.

**Units.** The pressure is taken as **kPa, gauge**. The app's own default
limits (100 / 20, temperature 50) are placeholders that the Flutter side
replaces, so they do not settle the unit. 2.5 kPa steps fit a tyre:
92 × 2.5 = 230 kPa = 2.3 bar. The SDK's own fast-leak rule is "dropped by
30 since the last reading". There is no battery or alarm in the beacon. The
HMI applies its own limits.

On the car: `v3.c` `tpms_like` passes an advertiser whose manufacturer AD is
25 bytes with `02 15` and this UUID, as an `A` line. Any other iBeacon
(phones, tags) is still dropped. `tpmsd.lua` / `decoder.py`: brand
**VIETMAP**, learnt on **Settings → TPMS devices → Individual sensors** like
TP630 or BR.

## TW50: a receiver the car connects to

The protocol is in the Flutter (Dart AOT) code. It was recovered statically
from the iOS 3.4.3 build: [TW50.md](TW50.md) has the full analysis, with
addresses, and [TW50-vectors.json](TW50-vectors.json) the synthetic frames
the tests use. In short:

- **Found by name.** The app matches the name `Vietmap TPMS` (any case). Its
  advertised services and company id are unknown.
- **GATT.** Service FFE0. Notifications arrive on **FFE2**, and **FFE1** is
  for writes.
- **A wheel message** is one notification: `80 81`..`80 84` (FL FR RL RR),
  then pressure in kPa (LE16), temperature in °C (signed byte, no offset),
  battery (the app calls it low under 10), four unknown bytes, a warning
  code. There is no header, length or checksum.
- **The app also writes:**
  - a key check, `FF FF` + six bytes computed from a six-hex-digit code;
  - reads: `60 00`, `60 01`, `60 30`..`60 33`, `60 13`, ...

  Whether the receiver sends anything without these is unknown.

### On the car (1.0.9)

- `v3.c` treats a connectable advertiser named `Vietmap TPMS` like a box.
  - It connects, finds FFE2 (with the notify property), finds its CCCD and
    writes `01 00` to it.
  - **It writes nothing else.** There is no key check, no reads and no
    settings, so the receiver's limits, sounds and tyre ids stay as the app
    set them.
  - Notifications go to the daemon as `V <hex>` lines, after
    `I profile tw50`.
  - A TW50 link is dropped as silent only after 5 minutes without a
    message, not 30 s, because sensors report rarely when parked.
- `tpmsd.lua` decodes the `80 8x` events:
  - It does what the app does: an event whose battery byte is 0 is dropped,
    and read replies (`60 3x`) are not shown.
  - The warning code is kept out of `alarm`, because the app ignores it too.
    The HMI applies its own limits and the default ones (1.8 / 3.2 bar,
    75 °C).
  - `data.json` says `"src":"tw50","experimental":true`. Each wheel goes
    stale 10 minutes after its last message, like ICAR.
- The HMI shows the receiver as **VIETMAP TW50 (experimental)** under
  **Settings → TPMS devices**.

**Only one connection at a time.** A receiver like this normally takes one
connection. While the car holds the TW50, the phone's VIETMAP Live app
probably cannot connect to it, and the other way round: whoever connects
first keeps it. The car only looks for a box when it has none.

**When the name is not in the advertisement**, the car may still find the
TW50 by service FFE0, if the TW50 advertises it. It then treats it as a
THACO box: it writes `BLE` to FFE1 and waits on FFE1, which a TW50 never
notifies. The link is dropped as silent after 30 s and tried again. Only a
capture can show which case a real TW50 is.

## Not done / not verified

- A real BT10:
  - whether the beacon is in the advertising packet itself (a passive scan
    sees it) or only in a scan response;
  - the pressure unit and whether it is gauge;
  - how often it beacons.
- A real TW50:
  - its advertising data: is the name there, and is FFE0 there;
  - whether subscribing alone brings events, or the key check is required.
    If it is required, the car shows nothing until the key check is added.
    That needs the receiver's code, and how the app gets it is not known;
  - the battery byte's unit, and bytes 6-9;
  - gauge or absolute pressure.
- The LD dashcam library's "TPMS" device (`U7.a`: service FFF0, notify
  FFF4, write FFF3, frames starting `A5 5A 37 C3`) belongs to VIETMAP's
  dashcams/HUD. It is not the TW50 (`TW50.md`) and is not handled here.
