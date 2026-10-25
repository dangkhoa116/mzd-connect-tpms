# 0.9.14 multi-brand ICAR experimental — 25 Oct 2026

Built on `multi-brand` ba571ff with local ICAR changes. Main/stable 0.9.13
was not changed. No physical J31 receiver, live Bluetooth capture, or car
trial was used. See `tpms/ICAR.md` for source evidence and limitations.

Results:

- BTS splice: 23 checks, zero failures.
- C unit suite: 368 checks, zero failures on x64 and ARM under QEMU.
- Real LD_PRELOAD + tty integration: 130 checks, zero failures. Includes
  synthetic ICAR FFE4 discovery/CCCD/FC notifications and unchanged bds
  byte stream, alongside existing THACO, reconnect and BLE sensor cases.
- Real daemon/FIFO chain: pass (`run_tests.sh --arm`: ALL TESTS PASS).
- Lua daemon regression: all tests passed, including existing 70mai cases.
- ICAR decoder: 31 synthetic checks passed (splits, coalescing, checksum,
  wheel mapping, unknown fields, timeout, rotation and profile isolation).
- HMI JS syntax and receiver/freshness tests: pass.
- Installer fake-car suite and shared Log collector suite: all passed.
  Scripts were unchanged; this run used WSL with BUSYBOX=none for installer.
- ABI: only existing GLIBC_2.4 imports/ARM relocation types, same soft-float
  EABI flags as the known CMU v1 library.
- Additional ARM loader executable using CMU glibc 2.11 sysroot under QEMU:
  RTLD_NOW dlopen, read/open symbol resolution and dlclose: pass.
- USB ZIP CRC, complete SHA256SUMS manifest, TouchTune trigger presence,
  shared launcher v11, version match and both identical ARM library copies:
  verified. Owned shell/Lua/JS payloads have LF endings; vendor trigger
  assets are preserved byte for byte.

Artifact: `tpms/dist/mzd-connect-tpms-0.9.14-multibrand-icar-experimental-usb.zip`
(738039 bytes).

ZIP SHA256:
`9a1484865ce5354e8e7c79740ad623421cedf6ce8573c6b1e2e9756b4ea3ef92`

ARM library SHA256:
`bf2bff97d06904d5e513d912ea16d32e31338bc0022cddf2205c632b65a39778`

The experimental build can be tried with the existing USB installation and
rollback instructions. Choose **Use THACO / ICAR receiver** to clear any
previous 70mai/individual-sensor selection. It only discovers receivers
matching existing connectable FFE0/name advertisements and recognizes ICAR
by a notify-capable FFE4 after finding no FFE1. Whether the actual J31
advertises that service and streams after CCCD enable remains unverified.
