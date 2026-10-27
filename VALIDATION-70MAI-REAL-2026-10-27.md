# First physical 70mai T01 capture — 27/10/2026

Branch: multi-brand, runtime commit 5854bb2, version 0.9.15.

Windows Bluetooth/Bleak received the powered physical receiver named
`70mai_t01_4c71`. Manufacturer company ID was `0x0059`; the manufacturer
payload was 27 bytes and its embedded little-endian MAC matched the advertiser.
The capture is in `tpms/fixtures/70mai-t01-real-2026-10-27.json`.
Windows combines scan metadata, so this does not establish whether these bytes
came from ADV or SCAN_RSP. One device does not establish an ID allow-list.

The unchanged Python reference decoder and actual Lua daemon decode:

| Slot | bar | Celsius |
| --- | --- | --- |
| fl | 2.5 | 38 |
| fr | 2.5 | 37 |
| rl | 2.4 | 38 |
| rr | 2.5 | 36 |

Actual Lua 5.1 daemon, Linux FIFO: replaying the real bridge B line twice
produced connected=true and fresh sequence numbers 1 and 2 with matching
pressures. Saved output: mzd-connect-emu/out/70mai-real-20261027-replay/live-fifo-data.json.

Original ARM Opera 12.10 / Presto 2.12.362, stock HMI, current tpms.js:
the daemon's decoded JSON rendered all four pressures and temperatures.
The replay fixture advances seq to simulate recurring packets; it is not a
live Bluetooth bridge. MMUI is simulated and the TPMS application callback is
invoked by the fixture. No runtime code was changed.

The first single-output replay correctly aged into Not connected with retained,
dimmed readings. Recurring replay rendered Connected without JavaScript errors.
Two consecutive recurring-replay runs passed assertions on the visible screen,
all four pressures/temperatures and empty JavaScript error lists; both final
screenshots were visually inspected.
HMI receiver metadata/pending/per-wheel stale unit checks also passed.
Emulator scripts, telemetry, provenance and screenshots are under
mzd-connect-emu/out/70mai-real-20261027*, outside the tracked TPMS source.

Still unverified: official-app value/physical wheel-position comparison,
real CMU radio and active/passive scanning, alarms/invalid records, phone app
coexistence, CarPlay, power/reconnect and two physical receivers. Experimental
status remains appropriate. No USB or car installation was changed.
