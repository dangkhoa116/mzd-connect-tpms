#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
#
# tpms-rollback.sh - removes the TPMS add-on installed by tpms-install.sh.
#
#   1. touch /data_persist/tpms/disabled (works even if the steps below fail)
#   2. stops tpmsd.lua, tpms-cmd.lua and tpms-boot.sh
#   3. takes the screen loader block out of developer_mode_GuiConfig.js; other
#      add-ons' lines stay, and a file left with nothing else in it is
#      deleted (or JCI's own developer-mode file put back)
#   4. takes the line out of /jci/scripts/stage_wifi.sh (restores the backup)
#   5. puts the real bds back, if the software route was installed
#
# /data_persist/tpms (and the tyre rotation map) stays unless --purge.
# Reboot afterwards to take the entry off the screen.
#
# Usage:
#   sh /tmp/mnt/sda1/tpms-rollback.sh
#   sh /tmp/mnt/sda1/tpms-rollback.sh --purge     also delete /data_persist/tpms
#   sh /tmp/mnt/sda1/tpms-rollback.sh --off       only steps 1-2: switch off, keep
#                                                 everything installed (undo: run
#                                                 tpms-install.sh --yes again)
#
# Written for BusyBox ash.

STAGE=/jci/scripts/stage_wifi.sh
DEVJS=/data/integration/developer_mode_GuiConfig.js
BDS=/jci/bds/bds
BDSREAL=/jci/bds/bds.real
BDSSO=/jci/bds/libtpms-v3.so
WSIG="TPMS bds wrapper, production"
DIR=/data_persist/tpms
PBACKUP=/data_persist/tpms-backup
SIG=tpms-boot
LSIG=tpms-loader

PURGE=0
OFF=0
for a in "$@"; do
    case "$a" in
        --purge) PURGE=1 ;;
        --off)   OFF=1 ;;
        --help|-h) sed -n '2,23p' "$0" | sed 's/^#//; s/^ //'; exit 0 ;;
        *) echo "unknown option: $a" >&2; exit 2 ;;
    esac
done
HERE=`dirname "$0"`
# Everything this prints is kept as well, like tpms-install.sh does: on the
# stick when it takes a write, otherwise on /data_persist.
if [ -z "${TPMS_TEE:-}" ] && command -v tee > /dev/null 2>&1; then
    TPMS_TEE=1; export TPMS_TEE
    L="$HERE/tpms-rollback.log"
    { : >> "$L"; } 2>/dev/null || L=/data_persist/tpms-rollback.log
    echo "=== `date` up `cut -d' ' -f1 /proc/uptime 2>/dev/null` : $0 $*" >> "$L" 2>/dev/null
    RCF=/tmp/tpms-rollback.rc.$$
    { sh "$0" "$@"; echo $? > "$RCF"; } 2>&1 | tee -a "$L"
    R=`cat "$RCF" 2>/dev/null`; rm -f "$RCF"
    exit ${R:-1}
fi
RC=0

echo "=== tpms-rollback ==="

# --- 1. kill switch -------------------------------------------------------------
if [ -d "$DIR" ]; then
    touch "$DIR/disabled" && echo "1. $DIR/disabled set (services won't start again)"
    # The bds wrapper reads its own switch, not this one, and it is the half
    # that touches Bluetooth. Set it here, first, so that even if every step
    # below fails the next boot gets a stock bds.
    if [ -f "$BDS" ] && grep -q "$WSIG" "$BDS" 2>/dev/null; then
        echo "rollback" > "$DIR/bds-off" 2>/dev/null             && echo "1b. bds wrapper switched off (next boot runs stock bds)"
    fi
fi

# --- 2. stop the services -------------------------------------------------------
for p in `ps | grep -e tpms-boot.sh -e tpmsd.lua -e tpms-cmd.lua -e "tcpsvd.*8766" | grep -v grep | awk '{print $1}'`; do
    kill "$p" 2>/dev/null
done
rm -f /tmp/tpms/boot.pid
echo "2. services stopped"
if [ "$OFF" = 1 ]; then
    sync
    echo ""
    echo "Switched off. Reboot to take it off the screen too."
    [ -f "$DIR/bds-off" ] && echo "The bds wrapper is off too, but still installed."
    exit 0
fi

# --- 3. screen loader -----------------------------------------------------------------
# The file is shared, as in tpms-install.sh: only our block, or the unmarked
# loader older kits wrote, comes out. Anything else in it is another add-on's
# (speedmap) or JCI's and stays as it is. Only a file with nothing else left
# goes, and then the backup goes back only if it really is JCI's own file,
# not one that already held a loader.
loader_ok() {
    awk '
        /^\/\* tpms-loader begin/ { if (b) bad = 1; b = 1; next }
        /^\/\* tpms-loader end \*\// { if (!b) bad = 1; b = 0; next }
        b { next }
        /^\/\* tpms-loader:/ { if (l) bad = 1; l = 1; next }
        l && /TPMS_BASE [+] .tpms[.]js./ { l = 0 }
        END { exit (bad || b || l) ? 1 : 0 }' "$1"
}
loader_strip() {
    loader_ok "$1" || return 1
    sed -e '/^\/\* tpms-loader begin/,/^\/\* tpms-loader end \*\//d' \
        -e "/^\/\* tpms-loader:/,/TPMS_BASE [+] .tpms[.]js./d" "$1" > "$2"
}
DEVBAK="$PBACKUP/developer_mode_GuiConfig.js"
if [ -f "$DEVJS" ] && grep -q "$LSIG" "$DEVJS"; then
    KEEP="$DEVJS.keep"
    rm -f "$KEEP"
    if ! loader_strip "$DEVJS" "$KEEP"; then
        rm -f "$KEEP"
        echo "!! the TPMS loader in $DEVJS is not closed - file left as it is" >&2
        RC=1
    elif grep -q '[^[:space:]]' "$KEEP"; then
        mv "$KEEP" "$DEVJS" && echo "3. screen loader block taken out of $DEVJS (the rest kept)" \
            || { rm -f "$KEEP"; echo "!! could not rewrite $DEVJS" >&2; RC=1; }
    elif [ -f "$DEVBAK" ] && ! grep -q -e "$LSIG" -e "-loader begin" "$DEVBAK"; then
        rm -f "$KEEP"
        cp "$DEVBAK" "$DEVJS.new" && mv "$DEVJS.new" "$DEVJS" && echo "3. JCI's developer-mode file put back" \
            || { echo "!! could not put $DEVBAK back" >&2; RC=1; }
    else
        rm -f "$KEEP" "$DEVJS" && echo "3. screen loader removed"
    fi
else
    echo "3. no screen loader (nothing to do)"
fi

# --- 4. boot hook -------------------------------------------------------------------------
if grep -q "$SIG" "$STAGE" 2>/dev/null; then
    # The backup goes back only if it is the current file minus our line;
    # if stage_wifi.sh changed since (firmware update), just drop the line.
    NOW=/tmp/tpms/stage-wifi.now
    mkdir -p /tmp/tpms 2>/dev/null
    grep -v "$SIG" "$STAGE" > "$NOW" 2>/dev/null
    if mount -o remount,rw /; then
        if [ -f "$PBACKUP/stage_wifi.sh" ] && ! grep -q "$SIG" "$PBACKUP/stage_wifi.sh" \
                && cmp -s "$NOW" "$PBACKUP/stage_wifi.sh"; then
            cp "$PBACKUP/stage_wifi.sh" "$STAGE"
        else
            sed -i "/$SIG/d" "$STAGE"
        fi
        # the firmware's own mode: BusyBox 1.19.2 cp gives the backup's
        # mode, and other kits' cp's have left this file 644 before
        chmod 755 "$STAGE"
        rm -f "$NOW"
        sync
        mount -o remount,ro /
        if grep -q "$SIG" "$STAGE"; then
            echo "!! hook still in $STAGE - the disabled flag keeps it off" >&2
            RC=1
        else
            echo "4. boot hook removed from $STAGE"
        fi
    else
        echo "!! remount,rw failed - hook left in $STAGE, but the disabled flag keeps it off" >&2
        RC=1
    fi
else
    echo "4. no boot hook (nothing to do)"
fi

# --- 5. the bds wrapper -----------------------------------------------------------------
# Byte for byte, from the backup, and the wrapper only goes away once the real
# bds is verifiably back. Getting this wrong means a car with no Bluetooth, so
# every branch that cannot finish leaves bds-off in place and says so.
if [ -f "$BDS" ] && grep -q "$WSIG" "$BDS" 2>/dev/null; then
    SRC=
    if [ -f "$PBACKUP/bds" ]; then
        SRC=$PBACKUP/bds
    elif [ -x "$BDSREAL" ]; then
        SRC=$BDSREAL
        echo "   no backup copy - using $BDSREAL"
    fi
    if [ -z "$SRC" ]; then
        echo "!! $BDS is our wrapper and there is NO real bds to put back." >&2
        echo "!! Left as it is, switched off, so bds still starts normally." >&2
        RC=1
    elif mount -o remount,rw /; then
        cp "$SRC" "$BDS.new" && chmod 755 "$BDS.new" && mv -f "$BDS.new" "$BDS"
        if cmp -s "$SRC" "$BDS"; then
            rm -f "$BDSREAL" "$BDSSO" "$BDS.new"
            sync
            mount -o remount,ro /
            echo "5. real bds back in $BDS, byte for byte; wrapper and library removed"
            rm -f "$DIR/bds-off" "$DIR/bds-fails" "$DIR/bds-when" "$DIR/keep-next"
        else
            rm -f "$BDS.new"
            sync
            mount -o remount,ro /
            echo "!! $BDS does not match $SRC after restoring. $BDSREAL kept." >&2
            echo "!! bds-off stays set, so the wrapper runs stock bds anyway." >&2
            RC=1
        fi
    else
        echo "!! remount,rw failed - the wrapper is still in $BDS." >&2
        echo "!! bds-off is set, so it runs stock bds. Try again after a reboot." >&2
        RC=1
    fi
elif [ -e "$BDSREAL" ] || [ -e "$BDSSO" ]; then
    # Leftovers with no wrapper: safe to clear, and confusing to leave.
    if mount -o remount,rw /; then
        rm -f "$BDSREAL" "$BDSSO"
        sync
        mount -o remount,ro /
        echo "5. leftover bds.real / library removed ($BDS was already stock)"
    fi
else
    echo "5. no bds wrapper (nothing to do)"
fi

# --- purge ------------------------------------------------------------------------------------
if [ "$PURGE" = 1 ]; then
    rm -rf "$DIR" && echo "   $DIR deleted (backups kept in $PBACKUP)"
fi
sync
echo ""
echo "Done. Reboot to take the add-on off the screen."
exit $RC
