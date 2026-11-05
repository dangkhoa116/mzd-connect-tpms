# VIETMAP TPMS (experimental, 1.0.8)

Recovered from the **VIETMAP Live** Android app (`vn.vietmap.live`, the
decompile kept under `work/analysis/apk/`). There is no sensor capture and
no car trial yet. The vectors in the tests are synthetic.

VIETMAP Live knows several TPMS products (`_storedTPMSModel`): **BT10**,
**TW50**, TPMS shown through VIETMAP's HUD, and Teyes. This release adds
only the one whose decoding lives in readable Java: the **Malide TPMS SDK**
(`com.malide.tpms.tpmssdk.SmartTPMSDataService`, Flutter channel
`vietmap_tpms`). Its settings are the `tpmsBT10*` keys, so it is taken to be
the BT10. That match comes from the app, not from a device.

## BT10 / Malide: sensors that broadcast

No receiver, no connection. Each sensor is an **iBeacon**. The SDK runs a
plain LE scan and, for each scan record, looks for `02 15` at offsets 2-5
(the iBeacon prefix after a company number). It does **not** check the
company number. It keeps only this proximity UUID (checked in the bytecode,
`onLeScan`):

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

## On the car

- `v3.c` `tpms_like`: the library now also passes an advertiser whose
  manufacturer AD is 25 bytes with `02 15` and this UUID, as an `A` line. Any
  other iBeacon (phones, tags) is still dropped. Rebuilt with the same
  GCC 9.4 as before (the old library rebuilds byte-identical from the old
  source); `run_tests.sh --arm` passes.
- `tpmsd.lua` / `decoder.py`: brand **VIETMAP**. It is learnt on
  **Settings → TPMS devices → Individual sensors** like TP630 or BR.

## Not done / not verified

- A real BT10: whether the beacon is in the advertising packet itself (a
  passive scan sees it) or only in a scan response; the pressure unit and
  whether it is gauge; how often it beacons.
- **TW50**: has front/rear limits, welcome and warning sounds, so it looks
  like a receiver you talk to. Its protocol is in the Flutter (Dart AOT)
  code, not in Java. It needs a BLE capture (services, characteristics, a
  few notifications) or a deeper look at `libapp.so`.
- The LD dashcam library's "TPMS" device (`U7.a`: service FFF0, notify
  FFF4, write FFF3, frames starting `A5 5A 37 C3`) belongs to VIETMAP's
  dashcams/HUD. It is not handled here.
