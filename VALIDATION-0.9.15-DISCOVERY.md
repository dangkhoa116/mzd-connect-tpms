# 0.9.15 multi-brand discovery/reception — 25 Oct 2026

Built on 48ada6c (0.9.14 ICAR and C3 simulator). Stable main was not changed.

Changes and boundaries:

- THACO/ICAR Bluetooth-base UUIDs work in both 16-bit and full128-bit ATT
  encodings; FFE0 advertisements, FFE1/FFE4 characteristics and CCCDs covered.
  Full base comparison rejects unrelated vendor UUIDs. Malformed discovery
  records abort without writing guessed handles. BR 27A5 advertisements have
  matching C/Lua/Python full UUID support.
- Optional active scan uses the existing low-duty windows. Unsupported or
  invalid parameters (HCI11/12) trigger one passive fallback; a further refusal
  aborts. No guessed activation/authentication commands were added.
- At bds start, a valid saved70mai selection enables active scan-only mode,
  preventing a nearby connected receiver from stopping advertisement reception.
  Selection/clear takes effect on restart, not by restarting bds while driving.
  Before first discovery, `active-scan` file containing1 is an explicit opt-in;
  remove it and restart to undo. Existing THACO/ICAR defaults stay passive.
- Selected receivers/individual sensors survive cache pressure; other entries
  are still bounded at16 and cannot refresh selected readings' age.

Verification completed:

- `run_tests.sh --arm`: ALL TESTS PASS, GCC9.4, 384 unit checks on x64 and ARM,
  130 real LD_PRELOAD/tty integration checks, FIFO/real daemon chain,
  23 BTS splice checks, ARM ABI comparison against the known car library.
- Lua regression: all passed; ICAR31 checks; discovery/cache13 checks.
- Wrapper fake-car suite including valid/invalid source selection: all passed.
- Six source-selection/active-scan cases also ran with the actual CMU
  BusyBox1.19.2 via QEMU, not only host sh.
- Installer fake-car suite: all passed (host sh).
- HMI syntax and receiver/freshness tests: passed (only displayed version changed).
- Separate ARM executable linked to CMU glibc2.11: RTLD_NOW dlopen, read/open
  lookup and dlclose passed under QEMU. Only GLIBC_2.4 imports; no new symbol,
  relocation type or ELF flags compared with known car library.

The first complete test invocation used a Windows-mounted work directory;
FIFO creation there is unsupported and its FIFO checks failed. Re-ran the
complete suite sequentially in Linux/tmp: all passed. No result from the
Windows FIFO run is counted as a protocol failure or a successful check.

ARM library SHA256:
5590cb0df4f33286854dd4bac788387c93f922a386b4196cdd2c850fbacea2d4

USB package checks passed: ZIP CRC, complete SHA256SUMS, version0.9.15,
matching root/kit ARM libraries, root/kit BLE packs and retained TouchTune
trigger/support assets. Vendor assets were reused unchanged from the prior
user-owned kit. Firmware blobs and the USB ZIP remain ignored by Git.

No real ICAR/70mai receiver or CMU was tested for this revision. The C3 board
was not reflashed; its prior0.1.1 hardware results remain separate evidence.
No Steelmate or ADI USB support was added. Compatibility percentages cannot
be measured from synthetic tests. Next decisive check remains a real GATT/AD
capture and four-wheel comparison against the official app.
