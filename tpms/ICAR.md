# ICAR BLE receiver — experimental, multi-brand

Additional static cross-check: user-supplied iOS ICAR TPMS 1.1,
`com.icarvietnam.icartpms`, IPA SHA256
`1e693faf4c79e610aa0089c9de8614edcc1052db1d5fcb468e6afb2c92f6f298`.
Readable ARM64 Bluetooth/UI functions outside its encrypted 4 KB region route
`fc0801` to tyre updates and read pressure from byte 5 × 0.1 and temperature
from byte 6. iOS subscribes to discovered characteristics broadly; it does
not independently establish FFE4 as the fixed notify UUID. Its FFE9 is a write
path. The C3 simulator 0.1.1 uses FC0801 and was tested with a PC BLE central;
that remains distinct from a real J31 receiver or CMU compatibility trial.

Implemented from static analysis of the vendor-hosted **ICAR BT TPMS** APK,
package `com.icarvietnam.tpms.bluetooth`, version 4.04.01/code 6.
APK SHA256: `3346394650cfe10ba845ff829e4761e4666d82013d15443244acd1a9bc18b626`.
Download: https://appstore.icar.vn/storage/icar_bt_tpms.apk

This is an APK-derived implementation with synthetic tests, like the 70mai
trial. **No J31 receiver capture or vehicle trial has been performed.** The
APK does not identify a J31-specific protocol. Compatibility with that exact
model remains to be confirmed; its RF 433.92 MHz valves require their receiver.

## Connection and source selection

On the software route, open **Settings → TPMS devices → Receivers · 4 wheels**.
**Automatic connection** keeps first-candidate discovery by service FFE0 or
known receiver names. A THACO FFE1 with notify takes precedence over FFE4.
No ICAR model name is assumed.

With **Scan now**, **Scan BLE devices** pauses reception for two minutes.
Select the receiver by name and suffix, choose **ICAR** and confirm. Check
for valid wheel data. Back from the list or timeout restores the previous
selection. Without live radio confirmation, follow the restart prompts.
This replaces the previous source. Only the selected address and address
type can connect, even when a stronger FFE0 device advertises first.
The selected receiver may omit FFE0 from advertisements. Its primary GATT
service must still be FFE0, with FFE4 notify. **Detect profile** declines
ambiguous receivers. **Saved receiver** lets you change the profile without
another scan. See [manual selection](SPEC-BLE-RECEIVER-SELECTION.md).

Descriptor discovery stays below the next characteristic declaration and
paginates to find the real 2902 CCCD. Missing CCCD aborts without guessing a
write handle. After acknowledgement of CCCD=0100, the ICAR profile receives
notifications without sending THACO's ASCII `BLE` command.

No FFE9 writes, sensor pairing, ID changes, tyre swaps on the receiver,
threshold commands, firmware writes or authentication guesses are sent.
Use the official app for pairing/configuration. Whether J31 needs an initial
poll or activation beyond enabling notifications is still unknown.

## Decoder and evidence

APK `f.a.a.a.d.a.i()` subscribes to service FFE0 / characteristic FFE4.
`BleService.i(String)` forwards notifications to `f.a.a.a.b.c.c.a(String)`.
UUIDs have Bluetooth base suffix `-0000-1000-8000-00805f9b34fb`.
The transport supports both 16-bit and full 128-bit Bluetooth base UUID
encoding in advertisements, characteristic declarations and CCCD discovery.
It checks the entire base UUID; unrelated vendor UUIDs containing the same
short bytes do not match. Malformed characteristic/descriptor lists abort
without writing guessed handles. Synthetic tests cover these paths.

FIFO `I profile icar` clears data from the previous connection/profile.
`C <hex>` carries ICAR notification bytes separately from THACO `F` lines.
The Lua 5.1 parser buffers fragments, consumes coalesced frames, validates
length and XOR, and resynchronizes after noise. It accepts APK lengths
02/04/07/08/09. Only valid FC08 and FC09 wheel records refresh readings.
A pinned connection carries the generation in each line, e.g. `K 1 C <hex>`.
A new generation discards pending bytes, readings and warnings.

Frame: byte 0=FC; byte 1=N; total N+2 bytes; XOR bytes 0..N = byte N+1.
FC08 offsets (zero based):

| Offset | Meaning in APK |
|---|---|
| 3 | 1=FL, 2=FR, 3=RL, 4=RR |
| 5 | pressure / 10.0 bar |
| 6 | unsigned temperature if nonzero |
| 7 | fallback temperature if byte 6 is zero |
| 4 | exact 04 means low battery, exact 03 invalidates this FC08 wheel |
| 2, 8 | ignored |

In Android `vn.icar.tpms` 1.01.14, `m8.a.C` at 0x2a2–0x2fe and
the 1.03.05/1.03.07 parser, FC09 uses **11 bytes**, wheel at 3, status at 4,
pressure as unsigned big-endian bytes 5–6 divided by 145 bar, unsigned
temperature at 7 including zero, XOR of bytes 0–9 at 10. The synthetic
`FC 09 00 01 00 01 5C 1E 00 00 B7` yields FL 2.4 bar and 30 °C.
Both layouts use exact status 04 for low battery without a percentage.
Only the 1.03.x apps map FC08 status 03 to a sensor fault. No such mapping
is applied to FC09. Neither layout has been confirmed on a C340.

Synthetic example: `FC 08 00 01 00 17 1E 00 00 FC` → FL 2.3 bar, 30 C.
This is **not a capture**. Negative-temperature encoding and missing-sensor
sentinels have not been verified and are not guessed.

### Review: validity and receiver limits

APK `f.a.a.a.b.c.c.a(String)` explicitly chooses unsigned byte6 when nonzero,
byte7 otherwise. This fallback is established app behavior, not an inferred
sentinel rule. iOS1.1 `StatusView configWithUI:` (file0x17790) reads byte6
directly and uses byte7 in its battery UI. The app paths differ; retain the
documented Android path until a receiver capture resolves this. Zero/zero
still displays0C. Negative encoding and255 sentinel semantics remain unknown.

A passenger-car **display guard**, not a protocol definition, accepts pressure
0..6.5bar and decoded temperature0..125C. Out-of-range updates set that wheel
invalid/null without refreshing its timestamp. No signed encoding is guessed.
Tests cover255, boundaries, zero and the APK fallback.

Only automatic mode takes the first matching receiver. An address filter
cannot authenticate a device. Verify all four wheels against the vendor app
before relying on the selected source.

### Hardware acceptance checklist — not performed

- [ ] Capture real advertising and scan responses; identify exact receiver/model.
- [ ] Capture full GATT services/properties/characteristics/CCCD handles.
- [ ] Verify streaming after CCCD without invented activation commands.
- [ ] Compare all four wheel pressures/temperatures with official app and gauge.
- [ ] Establish0C, negative encoding and missing-sensor/sentinel behavior.
- [ ] Verify loss, wake and reconnect without old-wheel/profile leakage.
- [ ] Repeat while the official phone app is connected.
- [ ] Repeat with two receivers nearby and establish which was connected.
- [ ] Validate on Mazda CMU with phone/audio/CarPlay operating.

Synthetic and C3 checks do not tick these boxes. ICAR remains experimental.

Data JSON includes `src:"icar", experimental:true`. Existing display rotation
applies. Each wheel expires after 600 seconds without valid data; heartbeat,
ACK or bad-checksum traffic cannot refresh it. The UI additionally detects
a frozen daemon after its usual 30-second sequence timeout. Reconnect clears
partial frames and wheel readings to avoid mixing devices. Default local
limits are 1.8/3.2 bar and 75 C, not values read from ICAR firmware; the user
can override them with existing display alert settings.

## Verification

- `sh tpms/v3/run_tests.sh --arm`: x64 and ARM/QEMU unit tests, real
  LD_PRELOAD/tty integration including a synthetic FFE4 receiver, daemon/FIFO
  chain, and CMU loader ABI comparisons.
- `python tpms/daemon/test_tpmsd.py` and `test_icar.py` (Python with lupa).
- `node tpms/hmi/test_receivers.js`, JS syntax check and installer/collector tests.

Real hardware still must confirm advertisements, the full GATT database,
notifications starting without a poll, four-wheel values, reconnect timing,
and operation when the phone also uses the receiver.
