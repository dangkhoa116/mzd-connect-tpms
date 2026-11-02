# USB kit integrity validation — 2026-11-02

Applies to main 0.9.19 and multi-brand 1.0.5. Each keeps its own HMI/daemon
and wrapper implementation; shared installer changes are the same.

Verified on this Windows PC / WSL:

- Every `tpms/install/test_*.py`, with `BUSYBOX=none`, on each branch.
- Every `tpms/daemon/test_*.py` and `tpms/hmi/test_*.js` on each branch.
  Main has one daemon and one HMI suite; multi-brand has six daemon and
  three HMI suites, including the ARM WebSocket service test.
- All installer `.sh` sources have LF endings and pass syntax checks under
  the actual CMU BusyBox 1.19.2 through `~/carbb` / qemu-arm.
- All 19 new integrity scenarios pass under `/bin/sh` on both branches.
  Under car BusyBox/qemu, the 18-case full run and the added zero-exit
  truncated-checker case also pass on each branch. The existing full
  multi-brand installer suite additionally passes under car BusyBox/qemu.
- Checks cover clean touch install; removed wrapper Copyright/signature;
  removed Copyrights/changed author text throughout scripts and CREDITS;
  missing payload, manifest or checker; unlisted mandatory files; CRLF;
  uninstall with a damaged kit and healthy rollback; refusal of altered,
  missing or unlisted rollback; failed/truncated checker; terminal refusal
  and developer bypass; precheck refusal; spaces/shell punctuation in paths;
  malformed manifest; absent build inputs; mandatory-list drift; and the
  documented limitation that recomputed hashes pass checksum verification.
- Failure tests compare fake CMU contents before/after, including bds,
  stage_wifi.sh, persistent data and a fixture watchdog value. Corrupt install
  attempts return 12 without running precheck/install/trial-off or reboot.
- The Log collector saves `tpms/kit-check.txt` and `tpms/BUILD-INFO.txt`.
- Release ZIPs built with the complete external TouchTune assets and spliced
  BTS pack were extracted again. All 53 manifest entries match on PC and
  under car BusyBox + car OpenSSL/qemu. Removing the wrapper Copyright from
  the extracted fixture reports exactly `CHANGED tpms-kit/tpms-bds-wrapper.sh`.
  The command-like `.up` is excluded from the manifest and never executed by
  the builder/checker/tests. Release artifacts stay outside Git.

Runtime evidence differs from the handoff's SHA applet assumption:
`~/carbb --list` and both local extracted rootfs copies have no BusyBox
SHA-256 applet or `/usr/bin/sha256sum`. The checker uses sha256sum when
available and falls back to the actual car OpenSSL 1.0.1u for SHA-256.
Qemu integrity runs hide the PC SHA command and use that ARM OpenSSL binary
with the car libraries. The test-only `OPENSSL_CONF=/dev/null` avoids reading
the PC's incompatible OpenSSL 3 configuration. No signing is implemented.

**Vehicle validation: not performed. No real CMU/AIO car was connected.**
Both a clean-kit install and an altered-wrapper refusal still need a parked
vehicle trial. PC/qemu results must not be described as vehicle results.

This detects edits and copying damage, not malicious repackaging. Changing
files and regenerating SHA256SUMS, or modifying the checker itself, can pass.
The 02 November incident is reproduced only by modifying generated fixtures;
no customer's modified package is committed. Digital signatures alone would
not establish trust in a first-install checker that can itself be replaced.
