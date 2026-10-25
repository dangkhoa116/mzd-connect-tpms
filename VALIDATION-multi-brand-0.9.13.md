# Multi-brand merge — 25 October 2026

Merged TPMS main through 0.9.13, retaining learned individual sensors and the
experimental 70mai receiver source. The README conflict retained both the
multi-brand instructions and the new one-attempt-per-boot wrapper policy.

The ARM library was rebuilt from this branch's v3.c with GCC 9.4, not copied
from main. SHA256: 30fe21c207c514287daeb612cef0320f6fca5f451493bdf42a17fe00ef7a0b11.
Main's separate library starts 5d92a617.

Passed on PC/QEMU: 23 BTS checks; 356 unit checks on both x64 and ARM;
112 integration checks; daemon/FIFO chain; real readelf loader comparison;
installer and collector suites; daemon tests including multi-brand cases;
Node test_receivers.js and JS syntax. Tests with fixed /tmp/v3-* fixtures
must run sequentially, even when TPMS_WORK directories differ.

The experimental sensor/70mai features have not been verified on a physical
receiver/CMU. This merge does not extend the owner's successful 0.9.12 car
trial to these features. No push or deployment was performed.
