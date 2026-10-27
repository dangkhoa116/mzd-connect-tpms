# C3 ICAR hardware recheck — 27/10/2026

Runtime: multi-brand 5854bb2, TPMS 0.9.15. Physical ESP32-C3 SuperMini,
USB COM3, existing simulator firmware 0.1.1. No flashing was necessary.

Windows MediaTek Bluetooth/Bleak connected to the physical board and received
actual FFE4 notifications. The production Lua daemon decoded those packets.
All 14 checks passed; results and received bytes are saved in
`tpms/fixtures/c3-icar-hardware-2026-10-27.json`.

Checks cover mode boot, advertising, notify characteristic, received data,
FC0801 prefix, normal/low/hot four-wheel values, pause/resume, intentional
disconnect, rediscovery and notification reception after reconnect.

Normal wheel order fl/fr/rl/rr: 2.3/2.4/2.5/2.6 bar and 30/31/32/33 Celsius.
Low changes fl to 1.4 bar; hot changes rr to 90 Celsius. These checks verify
decoded values, not HMI warning behavior on a CMU.

Final state: ICAR / NORMAL, unpaused, disconnected from PC, advertising.
This is synthetic ICAR hardware, not an actual ICAR receiver. The 14/14 test
pass rate is not a compatibility probability. CMU radio, vehicle HMI,
CarPlay coexistence and real ICAR receiver compatibility remain unverified.
