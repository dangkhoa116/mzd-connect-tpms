#!/bin/sh
# tpms-touch.sh - the TPMS add-on's TOUCH installer: no keyboard, no typing.
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
#
# It is started as root from Mazda's own update dialog, through the TouchTune
# update trigger (github.com/Miatafy/TouchTune, GPL-3.0, by Miatafy) - the
# same trigger the wireless-CarPlay touch kit uses on this car. TouchTune
# runs install-patches.sh from the stick root; ours (the launcher next to
# this file) hands over to this script.
#
# WHAT IT DOES
#   Screen 1: the add-on's status, then CAI DAT (install) / GO BO (remove) /
#             HUY (cancel).
#   CAI DAT:  switches off a trial that is still armed (tpms-v3.sh off),
#             checks the car (tpms-precheck.sh) on a first install, then runs
#             the SAME tested installer as the terminal:
#                 tpms-install.sh --sw --yes
#   GO BO:    runs the same tested tpms-rollback.sh.
#   Done, it restarts the car's screen (owner, 16 Oct 2026), as the CarPlay
#   touch kit does: Mazda's own SafeReboot over D-Bus, plain reboot only if
#   that is not there. The wrapper and the BLE service pack take effect at
#   bds's next start, which a reboot is. It then exits 75, which tells the
#   shared launcher the unit is restarting, so it offers no other kit.
#   Anything that did not finish restarts nothing, and says so. If TPMS or Bluetooth does not come back
#   after the restart, a real power-down is the next step (the card).
#
# Everything it changes is what those scripts change, with their backups,
# checks and rollback. It fails closed: if the car is not fully up (the
# trigger also fires early in boot, before /jci is there - the CarPlay kit's
# log shows those runs), or there is no dialog to ask with, it does nothing.
#
# BusyBox ash. Read it before you run it.

set -u

HERE=$(cd "$(dirname "$0")" 2>/dev/null && pwd) || HERE=$(dirname "$0")

DIALOG=/jci/tools/jci-dialog
DBUS=/usr/bin/dbus-send
REBOOT_WAIT=3      # seconds for the last screen to be read
WDOG="/sys/class/gpio/Watchdog Disable/value"
BDS=/jci/bds/bds
STAGE=/jci/scripts/stage_wifi.sh
DIR=/data_persist/tpms
WSIG="TPMS bds wrapper, production"
TSIG="tpms-v3 trial wrapper"
# The version in a tpms.js (var TPMS_VERSION = "x.y.z"), empty if none.
ver() { sed -n 's/^ *var TPMS_VERSION = "\([0-9.]*\)";.*/\1/p' "$1" 2>/dev/null | head -n 1; }
KV=`ver "$HERE/tpms-kit/hmi/tpms.js"`
T="TPMS${KV:+ $KV}"

# Log to the USB when it will take a write; otherwise wherever stdout goes.
mount -o rw,remount "$HERE" 2>/dev/null || true
if : >> "$HERE/tpms-touch.log" 2>/dev/null; then
    exec >> "$HERE/tpms-touch.log" 2>&1
fi
log() { printf '%s\n' "[tpms-touch] `cut -d' ' -f1 /proc/uptime 2>/dev/null` $1"; }
# The stick is FAT and gets pulled out with no warning, so whatever this
# wrote must be on it before we go - every way out (12 Oct: a cancelled run
# left no log at all).
trap 'sync' EXIT

popup() {            # an info box, no cancel button; stays until tapped
    killall -q jci-dialog 2>/dev/null || true
    "$DIALOG" --info --title="$T" --text="$1" --no-cancel > /dev/null 2>&1 &
}

log "=== TPMS touch installer ==="
if [ -f "$HERE/TPMS-BUILD-INFO.txt" ]; then cat "$HERE/TPMS-BUILD-INFO.txt"; else log "TPMS-BUILD-INFO.txt missing"; fi

# Not up yet, or not a car we know: say nothing and change nothing.
if [ ! -f "$BDS" ] || [ ! -f "$STAGE" ] || [ ! -x "$DIALOG" ]; then
    log "the car is not up (bds, stage_wifi.sh or jci-dialog missing) - nothing done"
    exit 0
fi

# Check before even the read-only status helper: a damaged helper is untrusted.
# Keep the old presence scan as log evidence; removal may still be possible.
for f in tpms-install.sh tpms-rollback.sh tpms-precheck.sh tpms-v3.sh tpms-kit/tpms-bds-wrapper.sh tpms-kit/libtpms-v3.so tpms-kit/ble.bts; do
    [ -f "$HERE/$f" ] || log "missing on the stick: $f"
done
KIT_RC=1
if [ -f "$HERE/tpms-kit-check.sh" ]; then
    KIT_REPORT=$(sh "$HERE/tpms-kit-check.sh" "$HERE" 2>&1)
    KIT_RC=$?
else
    KIT_REPORT="MISSING tpms-kit-check.sh
UNLISTED tpms-rollback.sh - cannot verify removal script"
fi
# A truncated checker can exit 0 without finishing verification.
if [ "$KIT_RC" = 0 ] && ! printf '%s\n' "$KIT_REPORT" | grep -Eq '^kit: [0-9]+ ok, 0 changed, 0 missing, 0 unlisted, 0 invalid$'; then
    KIT_RC=1
    KIT_REPORT="$KIT_REPORT
ERROR tpms-kit-check.sh - incomplete verification report"
fi
printf '%s\n' "$KIT_REPORT"
KIT_N=$(printf '%s\n' "$KIT_REPORT" | awk '/^(CHANGED|MISSING|UNLISTED|INVALID|ERROR) / {n++} END {print n+0}')
[ "$KIT_N" != 0 ] || KIT_N=1
KIT_EXAMPLE=$(printf '%s\n' "$KIT_REPORT" | awk '/^(CHANGED|MISSING|UNLISTED|INVALID|ERROR) / {print $2; exit}')
[ -n "$KIT_EXAMPLE" ] || KIT_EXAMPLE=tpms-kit-check.sh
kit_stop() {
    log "result: 12"
    popup "Bo cai TPMS tren USB bi sua hoac thieu file ($KIT_N tep).\nVi du: $KIT_EXAMPLE\nTai lai bo cai goc, giai nen vao USB sach.\nKhong co gi tren xe bi thay doi.\n\nThe TPMS kit on this USB was modified or is incomplete ($KIT_N files).\ne.g. $KIT_EXAMPLE\nDownload the original kit and unpack it to a clean USB.\nNothing on the car was changed."
    exit 12
}

# Diagnostics are collected only by the shared launcher's Log button.

# ------------------------------------------------------------- the status
if grep -q "$WSIG" "$BDS" 2>/dev/null; then
    STATE=installed
    IV=`ver "$DIR/hmi/tpms.js"`
    ST="DA CAI / INSTALLED${IV:+ $IV}"
    [ -f "$DIR/bds-off" ] && ST="$ST\nDANG TAT / switched OFF: `head -n 1 "$DIR/bds-off" 2>/dev/null`"
    TY=''
    [ "$KIT_RC" = 0 ] && TY=`sh "$HERE/tpms-v3.sh" 2>/dev/null | grep "tyres :" | head -n 1 | sed 's/^ *tyres : *//'`
    [ -n "$TY" ] && ST="$ST\n$TY"
elif grep -q "$TSIG" "$BDS" 2>/dev/null; then
    STATE=trial
    ST="BAN THU DANG BAT / a trial is armed"
else
    STATE=stock
    ST="CHUA CAI / not installed"
fi
[ "$KIT_RC" = 0 ] || ST="$ST\nBO CAI BI SUA / kit modified"
log "status: $STATE"

killall -q jci-dialog 2>/dev/null || true
"$DIALOG" --3-button-dialog --title="$T" \
    --text="$ST\nCAI DAT = Install.  GO BO = Remove.\nHUY = Cancel." \
    --ok-label="CAI DAT" --cancel-label="GO BO" --button3-label="HUY" \
    > /dev/null 2>&1
case "$?" in
    0) action=install ;;
    1) action=remove ;;
    *) log "cancelled"; exit 0 ;;
esac
log "action: $action"
if [ "$KIT_RC" != 0 ]; then
    [ "$action" != install ] || kit_stop
    # A healthy rollback can rescue an otherwise damaged kit. Without a
    # usable manifest/checker we cannot establish that it is healthy.
    if ! printf '%s\n' "$KIT_REPORT" | grep -Eq '^kit: [0-9]+ ok, [0-9]+ changed, [0-9]+ missing, [0-9]+ unlisted, [0-9]+ invalid$'; then
        kit_stop
    fi
    if printf '%s\n' "$KIT_REPORT" | grep -Eq '^(CHANGED|MISSING|UNLISTED) tpms-rollback[.]sh($| )|^(INVALID|ERROR) '; then
        kit_stop
    fi
fi

# The watchdog, off for the few seconds of writing, as the CarPlay kit does.
wd=0
if [ -e "$WDOG" ]; then
    echo 1 > "$WDOG" 2>/dev/null && wd=1
    log "watchdog disabled: $wd"
fi

rc=0
if [ "$action" = install ]; then
    if [ "$STATE" = trial ]; then
        popup "Dang tat ban thu... Dung rut USB.\nSwitching the trial off... do not remove the USB."
        log "trial armed: running tpms-v3.sh off"
        sh "$HERE/tpms-v3.sh" off
        if grep -q "$TSIG" "$BDS" 2>/dev/null; then
            log "the trial is still armed after its off"
            rc=10
        fi
    fi
    if [ "$rc" = 0 ] && [ "$STATE" != installed ]; then
        popup "Dang kiem tra xe...\nChecking the car..."
        log "running tpms-precheck.sh"
        R=/tmp/tpms-touch-precheck.txt
        rm -f "$R"
        sh "$HERE/tpms-precheck.sh" > "$R" 2>&1
        if ! grep -q "^RESULT: .*[Cc]lear to install" "$R" 2>/dev/null; then
            log "precheck did not clear the install:"
            grep -E "^  !!|^RESULT" "$R" 2>/dev/null
            rc=11
        fi
        rm -f "$R"
    fi
    if [ "$rc" = 0 ]; then
        popup "Dang cai TPMS... Dung rut USB.\nInstalling TPMS... do not remove the USB."
        log "running tpms-install.sh --sw --yes"
        sh "$HERE/tpms-install.sh" --sw --yes
        rc=$?
    fi
else
    popup "Dang go TPMS... Dung rut USB.\nRemoving TPMS... do not remove the USB."
    log "running tpms-rollback.sh"
    sh "$HERE/tpms-rollback.sh"
    rc=$?
fi
log "result: $rc"

[ "$wd" = 1 ] && { echo 0 > "$WDOG" 2>/dev/null; log "watchdog enabled again"; }
mount -o ro,remount / 2>/dev/null || true
sync

if [ "$rc" != 0 ]; then
    case "$rc" in
        10) W="Ban thu khong tat duoc. / The trial would not switch off." ;;
        11) W="Kiem tra xe khong dat (xem tpms-precheck-*.txt). / The car check did not pass." ;;
        *)  W="Chua xong (ma $rc). / Did not finish (code $rc)." ;;
    esac
    popup "$W\nKhong co gi bi khoi dong lai. Mang USB ve, xem tpms-touch.log.\nNothing was restarted. Bring the USB home: tpms-touch.log."
    exit "$rc"
fi

if [ "$action" = install ]; then
    popup "Da cai TPMS. Rut USB. Dang khoi dong lai...\n\nTPMS installed. Remove the USB. Restarting...\n\n- by dangkhoa116 -"
else
    popup "Da go TPMS. Rut USB. Dang khoi dong lai...\n\nTPMS removed. Remove the USB. Restarting..."
fi
sleep "$REBOOT_WAIT"
sync
# Mazda's managed reboot, as the CarPlay kit; plain reboot only if it is unavailable.
log "restarting"
if [ -x "$DBUS" ]; then
    "$DBUS" --address=unix:path=/tmp/dbus_service_socket --print-reply --reply-timeout=5000 \
        --type=method_call --dest=com.jci.blm.system /com/jci/blm/system \
        com.jci.blmsystem.Interface.SafeReboot > /dev/null 2>&1 || { log "SafeReboot failed: plain reboot"; sync; reboot; }
else
    log "no dbus-send: plain reboot"
    sync
    reboot
fi
# 75: the unit is restarting - the shared launcher ends the session here.
exit 75
