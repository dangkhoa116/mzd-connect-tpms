# C3 simulator 0.1.1 — hardware test, 25 Oct 2026

User explicitly requested flashing the board after inspecting the ICAR IPA.
Existing 4 MB flash was saved locally before any write. The backup is not
part of the distributable ZIP because it may contain the board's old settings.

- Physical target: ESP32-C3 QFN32 rev 0.4, embedded XMC flash 4 MB, crystal
  40 MHz, USB Serial/JTAG, COM3.
- Esptool base MAC: 38:44:BE:42:E5:8C.
- Runtime BLE public address: **38:44:BE:42:E5:8E** (different from base MAC).
- Backup: `icar-j31/c3-backups/before-simulator-011.bin` in the task workspace,
  4194304 bytes, SHA256
  `3b97473a70c9434fae2ceff120752dcf530f40c92e062dcdd89e5e45846be903`.
- Arduino upload wrote/verified the bootloader, partition table, boot-app
  support and application; esptool reported verified data hashes.
- Application: 629728 bytes; build storage usage 629574/1310720;
  global RAM 22800/327680. USB CDC enabled, DIO/40 MHz/4 MB.

## Actual BLE results: 40 checks passed

PC central: Windows MediaTek Bluetooth Adapter, Bleak 3.0.2. All received
notification/manufacturer bytes came from the physical board over Bluetooth.
Only this board's advertisements were retained. This was not a CMU test.

ICAR:
- Service FFE0, characteristic FFE4 (notify), discovered value handle 15,
  CCCD 2902 at handle 17 (not guessed as value+1).
- Notifications start after CCCD without any activation write.
- Prefix FC0801 confirmed from actual radio bytes, matching IPA prefix router.
- Normal, low-FL and hot-RR bytes decode to all four expected wheel values
  through the production Lua daemon.
- Pause/resume and intentional disconnect/reconnect passed.

THACO:
- FFE1 notify + write-without-response discovered.
- No notifications before ASCII BLE; notifications after that write.
- Normal/low/hot data, pause/resume and disconnect/reconnect passed.

70mai:
- Received 24-byte manufacturer data with test company ID 0x1234 and embedded
  BLE MAC 8CE542BE4438 matching the advertiser.
- Normal/low/hot values and wheel order match the production Lua decoder.
- Pause stops advertisements; resume restores them.

Offline packet generator tests also pass 36 wheel/scenario comparisons,
captured THACO checksum vectors and 29-byte primary advertisement sizing.

An initial test harness assertion compared uppercase firmware mode text to
lowercase and used esptool's base MAC as BLE MAC. Corrected the harness using
the board's STATUS output; no firmware change was needed. The complete
corrected run passed all 40 checks.

Final state: firmware 0.1.1, mode **ICAR**, scenario **NORMAL**, paused=false,
no PC GATT connection left open, advertising for the next test.

## Limits

No actual ICAR/J31 or 70mai receiver was tested. No Mazda/CMU radio path,
CarPlay coexistence, vehicle power cycle or real tyre values were tested.
The simulator proves a radio peripheral can emit the chosen protocol and the
production decoder understands those bytes, not that the chosen ICAR/70mai
format matches every real receiver.

The included hardware-results JSON and serial log retain the actual run.
ICAR IPA evidence and disassembly are in the task workspace's `icar-j31` folder.
