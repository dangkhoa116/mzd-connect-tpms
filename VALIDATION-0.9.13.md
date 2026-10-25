# TPMS 0.9.13 — 25 October 2026

TPMS 0.9.12 was confirmed working on the owner's car. That confirmation
does not cover the changes in 0.9.13.

Changes:
- Shared launcher v11 combines Utils support, direct single-kit wording and
  writable-USB preparation before Log. The same launcher and collector ship
  from TPMS, Utils and the standard VIETNAV installer. VIETNAV's native BLE
  trial launcher remains separate: it arms a trial, not a normal kit install.
- Diagnostics retain both TPMS per-boot evidence and Utils watcher evidence.
- Installer reports a failed read-only remount without claiming success.
- Connect/all mode ends a scan once a connectable receiver is found, then
  waits for scan-disable acknowledgement before connecting. Scan-only mode
  still collects sightings for the whole window.
- The integration fixture waits for the child's final result before closing
  its tty, instead of a fixed grace period. Existing stream/invariant/error
  assertions remain in place.
- ARM compatibility checks fail if readelf cannot inspect either library.

Validation on the PC/QEMU:
- GCC 9.4 armel build; 23 BTS checks, 347 unit checks on x64 and ARM,
  99 integration checks and the real daemon/FIFO chain passed.
- The early-connect regression has six failing checks against the previous
  source; all pass with the change.
- Car-loader comparison really ran: GLIBC_2.4 requirements, same ARM ELF
  flags and no new undefined symbol or relocation type relative to v1.
- Installer suite, car-BusyBox wrapper suite and six memory tests passed.
- Shared Log fixtures cover read-only USB, cancellation, privacy, missing
  collectors, single TPMS, single Utils and five-kit navigation.
- JavaScript syntax checked with Node. No HMI layout changed.

The 0.9.13 scan behavior and these new packages have not run on a real CMU.
No files were copied onto the owner's USB and no branches were pushed.
