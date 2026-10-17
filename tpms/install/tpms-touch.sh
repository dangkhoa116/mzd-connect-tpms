#!/bin/sh
# tpms-touch.sh - the TPMS add-on's TOUCH installer: no keyboard, no typing.
# Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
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

# Not up yet, or not a car we know: say nothing and change nothing.
if [ ! -f "$BDS" ] || [ ! -f "$STAGE" ] || [ ! -x "$DIALOG" ]; then
    log "the car is not up (bds, stage_wifi.sh or jci-dialog missing) - nothing done"
    exit 0
fi

for f in tpms-install.sh tpms-rollback.sh tpms-precheck.sh tpms-v3.sh tpms-kit/tpms-bds-wrapper.sh tpms-kit/libtpms-v3.so tpms-kit/ble.bts; do
    if [ ! -f "$HERE/$f" ]; then
        log "missing on the stick: $f"
        popup "USB thieu tep TPMS ($f).\nChep lai ca bo kit vao USB.\n\nThe USB is missing a TPMS file ($f).\nCopy the whole kit again."
        exit 1
    fi
done

# ------------------------------------------------------------- the logs
# Every insertion takes the add-on's logs home, whatever is tapped next:
# the live ones from /tmp, the keeper's copies on flash (this start's and
# the one before), the wrapper's notes, a watchdog's evidence, and the
# install and rollback logs. None of them carries Bluetooth payload bytes.
SAVE="$HERE/tpms-logs-`date +%Y%m%d-%H%M%S 2>/dev/null`"
for f in /tmp/tpms/v3.log /tmp/tpms/v3b.log /tmp/tpms/v3.pulse /tmp/tpms/boot.log /tmp/tpms/mem.log \
         /tmp/tpms/data.json /tmp/tpms/data.js /tmp/tpms/hmi.log /tmp/tpms/tpmsd.log "$DIR"/log/* "$DIR/wrapper.log" "$DIR/v3-watchdog.log" \
         /data_persist/tpms-install.log /data_persist/tpms-rollback.log; do
    [ -f "$f" ] || continue
    mkdir -p "$SAVE" 2>/dev/null || break
    case "$f" in
        "$DIR"/log/*) n="flash-`basename "$f"`" ;;
        /tmp/*)       n="live-`basename "$f"`" ;;
        *)            n=`basename "$f"` ;;
    esac
    cp "$f" "$SAVE/$n" 2>/dev/null
done
# and what is in place right now, so a missing screen entry or a silent
# radio can be told apart at home: files, switches, processes
if mkdir -p "$SAVE" 2>/dev/null; then
    {
        echo "uptime `cat /proc/uptime 2>/dev/null`"
        for p in /data/integration /data_persist/tpms /data_persist/tpms/hmi /data_persist/tpms/log /tmp/tpms /jci/bds; do
            echo "--- ls $p"; ls -la "$p" 2>&1
        done
        echo "--- the screen loader"; cat /data/integration/developer_mode_GuiConfig.js 2>&1
        echo "--- stage_wifi.sh"; cat "$STAGE" 2>&1
        echo "--- bds, first lines"; head -n 3 "$BDS" 2>&1
        for s in route disabled bds-off bds-fails keep-logs cfg cfg.js; do
            [ -e "$DIR/$s" ] && echo "--- $s: `head -n 1 "$DIR/$s" 2>/dev/null`"
        done
        echo "--- processes"; ps 2>/dev/null | grep -E "bds|tpms|lua|tcpsvd|opera" | grep -v grep
        echo "--- mounts"; grep -E " / | /tmp/mnt/data | /tmp/mnt/data_persist " /proc/mounts 2>&1
        # a head unit that restarted by itself: sm.conf resets the board when
        # Opera (or any reset_board service) dies or stops answering, and
        # exports its reports to /data first; smevents.txt is this boot's
        echo "--- memory"; free 2>&1
        for p in `pidof opera 2>/dev/null`; do echo "--- opera $p"; grep -E "VmRSS|VmSize|Threads" /proc/$p/status 2>&1; done
        echo "--- ls /data"; ls -la /data/ 2>&1
        echo "--- smevents (this boot, tail)"; tail -n 60 /tmp/smevents.txt 2>&1
    } > "$SAVE/diag.txt" 2>&1
    for f in /data/*.out; do
        [ -f "$f" ] && cp "$f" "$SAVE/sm-`basename "$f"`" 2>/dev/null
    done
fi
[ -d "$SAVE" ] && log "logs saved to `basename "$SAVE"`"
# FAT on a stick the owner pulls out without warning: write it down now
sync

# ------------------------------------------------------------- the status
if grep -q "$WSIG" "$BDS" 2>/dev/null; then
    STATE=installed
    IV=`ver "$DIR/hmi/tpms.js"`
    ST="DA CAI / INSTALLED${IV:+ $IV}"
    [ -f "$DIR/bds-off" ] && ST="$ST\nDANG TAT / switched OFF: `head -n 1 "$DIR/bds-off" 2>/dev/null`"
    TY=`sh "$HERE/tpms-v3.sh" 2>/dev/null | grep "tyres :" | head -n 1 | sed 's/^ *tyres : *//'`
    [ -n "$TY" ] && ST="$ST\n$TY"
elif grep -q "$TSIG" "$BDS" 2>/dev/null; then
    STATE=trial
    ST="BAN THU DANG BAT / a trial is armed"
else
    STATE=stock
    ST="CHUA CAI / not installed"
fi
log "status: $STATE"

killall -q jci-dialog 2>/dev/null || true
"$DIALOG" --3-button-dialog --title="$T" \
    --text="Trang thai / Status:\n$ST\n\nCAI DAT = Install.  GO BO = Remove.  HUY = Cancel.\n\n- by dangkhoa116 -" \
    --ok-label="CAI DAT" --cancel-label="GO BO" --button3-label="HUY" \
    > /dev/null 2>&1
case "$?" in
    0) action=install ;;
    1) action=remove ;;
    *) log "cancelled"; exit 0 ;;
esac
log "action: $action"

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
