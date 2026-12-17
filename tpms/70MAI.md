# Experimental 70mai T01/T02 receiver input

APK source: user-provided 70mai 4.4.0, package com.banyac.midrive.app.na,
version code 269. Static inspection, no app execution. Discovery names in
the app are 70mai_t01_ and 70mai_t02_. This does not establish
compatibility with every product sold as 70mai TPMS.

One physical receiver was captured on 27 Oct 2026 (`70mai_t01_4c71`, Windows
Bluetooth/Bleak): company ID 0x0059, a 27-byte manufacturer payload, the
embedded little-endian MAC matching the advertiser. The decoders read it
unchanged as fl 2.5/38, fr 2.5/37, rl 2.4/38, rr 2.5/36 (bar/°C). Fixture
`tpms/fixtures/70mai-t01-real-2026-10-27.json`; details and limits in
`VALIDATION-70MAI-REAL-2026-10-27.md`. Windows merges ADV and SCAN_RSP, so
the capture does not say which one carries the data.

The app's MainActivity extracts AD type 0xff from scanRecord and passes its
payload to k3.a.F(), then renders four wheels. k3.a.I() decodes each record.
No decryption is used by this advertising path. The separate GATT settings
path uses a connectKey verification step and is deliberately not implemented.

## Packet format

Offsets in the manufacturer payload, including the two company-ID bytes:

| Bytes | Meaning |
| --- | --- |
| 0–1 | Company ID, little endian; 0x0059 on the one captured T01 (not an allow-list) |
| 2–7 | Receiver MAC, little endian |
| 8–11 | Front left |
| 12–15 | Front right |
| 16–19 | Rear right |
| 20–23 | Rear left |
| 24 | Optional receiver battery |
| 25 | Optional CF/CR/charger flags |
| 26 | Optional connection-state bit |

Each four-byte wheel record:

| Byte | Meaning |
| --- | --- |
| 0 | Unsigned pressure, /10 bar |
| 1 | Signed temperature, Celsius |
| 2 | Status bit0, fault bit1, battery-low bit2, invalid bit3, mode bits4–7 |
| 3 | Position bits0–2, high/low pressure bits3/4, high/low temperature bits5/6, leak bit7 |

Invalid readings become null and do not generate a low-battery warning.
A battery-low flag is exposed separately as low_batt, not invented as a
battery percentage. Fault/pressure/temperature/leak flags feed alarm.
Leak (byte 3 bit 7) and fault (byte 2 bit 1) are also kept as `leak` and
`fault` (1.0.9): the HMI warns of them even when the pressure and
temperature are inside its limits, which otherwise decide the warning.
Configured HMI thresholds override the fallback 1.8/3.2 bar and 75 Celsius;
those defaults are not claimed to be thresholds read from a 70mai device.

## Implementation

v3 recognises a complete 24–27-byte manufacturer payload with matching
embedded advertiser MAC, without depending on a device name that might only
be present in a scan response. This is a conservative candidate filter
pending real captures; it cannot establish the vendor conclusively.

B <mac, 12 hex digits> <rssi> <raw AD hex> is forwarded over the existing
FIFO. No receiver address or raw advertising bytes are added to radio logs.
The daemon validates the payload again and caches up to 16 receivers.

GET /receiver?id=<mac> saves "70mai <mac>" in the existing sensors file.
The alternatives in that file are mutually exclusive: learned individual
sensors or a 70mai receiver. The existing /learn?clear=1 returns to THACO.
Both daemon JSON and the learning API continue to honor the rotation map.

JSON uses src="70mai", experimental=true, receiver=<selected MAC>, receivers=[{id, brand,
age, rssi, company_id, experimental:true}], and the normal four-wheel tyres object. A selected receiver is
fresh up to 600 seconds after its last complete packet; readings are kept
past that point, matching the existing last-value behavior. Other receivers
cannot refresh the selected receiver's age. Truncated packets cannot wipe
its last complete reading.

Review revision: all-invalid wheel records cannot produce connected=true.
Receivers Settings shows MAC, manufacturer company ID (four hexadecimal digits) and an experimental
label. No company-ID allow-list is invented before a real capture: another
ID can remain a candidate, and explicit selection is not proof of brand.

In the experimental live picker, **Scan now** temporarily releases the TPMS
connection. Select a 70mai candidate in **Receivers · 4 wheels**. Selection
starts scan-only reception and clearing it restores automatic connection.
With `ble.runtime`, `radio_mode` reflects the acknowledged mode. During
`ble.switching` readings are suspended. Check `connected` and `age` for data.
Without runtime control the boot marker and `pending_restart` still apply.
Manual changes to the active-scan file still require a restart.

### Hardware acceptance checklist

- [x] Capture a real receiver's advertising (one T01, PC, 27 Oct 2026):
      company ID 0x0059, 27 bytes. Not yet: ADV vs SCAN_RSP, T02, more units.
- [ ] Capture full GATT separately from the advertising receive path.
- [x] Embedded MAC and payload length confirmed from real bytes (one T01).
- [ ] Wheel layout from real bytes against the official app's positions.
- [ ] Compare all four wheel values and status flags with the official app.
- [ ] Verify wake, power loss, reconnect and stale display after reception loss.
- [ ] Repeat while the official phone app is connected.
- [ ] Repeat with two receivers nearby; only the chosen receiver updates values.
- [ ] Verify active/passive scanning on Mazda CMU alongside phone/CarPlay.

Synthetic and C3 checks do not tick these boxes.70mai remains experimental.

Select under Settings > TPMS devices > Receivers · 4 wheels.
Individual sensors have their own category under TPMS devices. The selection replaces
any individual sensor learning. Choose **Automatic connection** on the software
route to clear it. **Scan BLE devices** schedules a single discovery boot
if another receiver has already taken the connection. A recognized 70mai
candidate leads back to the advertising receiver list for selection. The
selected receiver remains listed if it is asleep, so it can be deselected.
No GATT connection to the 70mai receiver is attempted. If a THACO box is
connected, existing behavior stops scans; concurrent reception is not added.

### 0.9.15 reception improvements (legacy boot-only path)

After selecting a 70mai receiver in Settings, restart the car. The boot
wrapper validates the saved `70mai <12 hex digits>` selection and starts
scan-only reception with active scan requests, at the same 15 ms / 320 ms
duty cycle and bounded round duration. A nearby THACO/ICAR receiver no longer
causes a GATT connection to stop reception. Clear the selection and restart
to restore the default connected receiver route.

Before first discovery, if passive scanning finds nothing, an explicit
opt-in is available: put exactly `1` plus newline in
`/data_persist/tpms/active-scan`, then restart. Remove that file and restart
to undo the opt-in. These are persisted config changes; they do not pair or
configure the receiver. No extra radio duty is enabled by default for an
existing THACO/ICAR installation. The library falls back to passive if the
controller rejects active parameters as unsupported/invalid; other failures
keep the existing abort behavior. A selected 70mai remains scan-only even
after that fallback.

The selected receiver cannot be evicted by a crowd of other candidates;
the cache remains capped at 16 and other devices still cannot refresh its
age. A synthetic HCI SCAN_RSP fixture verifies manufacturer data forwarding.
Active scanning and coexistence with the phone still need a real CMU trial.

Protocol reference: Bluetooth Core, HCI LE Set Scan Parameters (scan type
01 requests scan responses; scan type00 is passive):
https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core_v6.3/out/en/host-controller-interface/host-controller-interface-functional-specification.html

## Validation and next hardware trial

Tests use synthetic records derived from APK offsets. The example company ID
0x1234 is a placeholder, not a discovered 70mai ID. Tests cover the C filter,
real-preload FIFO forwarding, Lua/Python decoder agreement, malformed frames,
negative temperature, invalid/battery flags, receiver selection, source
switching, stale-value retention, tyre order/rotation and receiver settings.

Before declaring real support, capture the receiver's advertisements and scan
responses: confirm company ID, embedded MAC, payload length, wheel values,
wake behavior and behavior with the official phone app connected. Compare
all four readings to the official app. Passive scanning is unchanged and
may miss the required data if it only appears in a scan response.

PC checks:

    python tpms/daemon/test_tpmsd.py  # Lua 5.1 via lupa
    node tpms/hmi/test_receivers.js
    sh tpms/v3/run_tests.sh --arm

### Rebuilding with a modern GNU cross compiler

The checked-in ARM library must pass all loader gates. A modern compiler can
turn byte loops into new memcpy/memset imports and link dlsym@GLIBC_2.34,
which the CMU cannot load. Do not copy such a build to a USB kit.

For the GNU 14 toolchain used for this trial, build with
ARM_CFLAGS=-fno-tree-loop-distribute-patterns and ARM_LDFLAGS set to the
absolute lib/libdl.so.2 path in lmagder/m3-toolchain's CMU glibc 2.11 sysroot.
These options apply only to the ARM shared library. The final --arm gate
compares imported symbols, relocation types, ELF flags and GLIBC versions to
the v1 library; GLIBC versions are now enforced, not merely printed.

A separate QEMU check uses a small ARM executable linked against that CMU
sysroot to dlopen the library with RTLD_NOW, resolve the read/open hooks,
run the constructors and dlclose it. This checks the old loader, not actual
Bluetooth hardware or UART behavior on a vehicle.
