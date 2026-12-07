#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
#
# tpms-install.sh - installs the TPMS add-on on Mazda Connect (CMU150, v74).
#
# What it changes:
#   1. /data_persist/tpms/                 the add-on's files (new folder)
#   2. /data/integration/developer_mode_GuiConfig.js
#                                          the marked tpms-loader block. /jci/gui/
#                                          index.html loads this optional file if it
#                                          exists, so no HMI file is edited. Other
#                                          add-ons' lines in it are kept as they are
#   3. /jci/scripts/stage_wifi.sh          ONE line added (the only root-fs change):
#                                          starts tpms-boot.sh in the background
#
# Safety:
#   - DRY RUN BY DEFAULT: shows the plan and changes nothing without --yes
#   - backs up stage_wifi.sh (and an existing developer_mode_GuiConfig.js) to
#     /data_persist/tpms-backup and the USB stick, never overwriting a backup
#   - checks every step and puts things back if one fails
#   - the hook line returns at once, so WiFi/CarPlay (which start after
#     stage_wifi) are never delayed; tpms-boot.sh waits 20 s before starting
#   - kill switch without a root-fs change: tpms-rollback.sh --off
#     (it creates /data_persist/tpms/disabled)
#   - undo: sh tpms-rollback.sh
#
# Running it again updates the add-on's files; the hook is never added twice.
#
# Usage (the kit folder tpms-kit/ must be next to this script):
#   sh /tmp/mnt/sda1/tpms-install.sh               dry run
#   sh /tmp/mnt/sda1/tpms-install.sh --yes         install (reboot to see it)
#   sh /tmp/mnt/sda1/tpms-install.sh --yes --start install and start the services now
#   --keep-route: an update keeps the route the car has (MZD Store uses it)
#
# Dev only: --no-kit-check bypasses USB checksums while editing a kit.
# Written for BusyBox ash. Read it before running.

STAGE=/jci/scripts/stage_wifi.sh
DEVJS=/data/integration/developer_mode_GuiConfig.js
DIR=/data_persist/tpms
PBACKUP=/data_persist/tpms-backup
BDS=/jci/bds/bds
BDSREAL=/jci/bds/bds.real
BDSSO=/jci/bds/libtpms-v3.so
WSIG="TPMS bds wrapper, production"   # marks our wrapper
SIG=tpms-boot               # marks our line in stage_wifi.sh
LSIG=tpms-loader            # marks our loader
HOOK='[ -f /data_persist/tpms/tpms-boot.sh ] && sh /data_persist/tpms/tpms-boot.sh > /dev/null 2>&1 &   # tpms-boot: TPMS add-on, undo with tpms-rollback.sh'

HERE=`dirname "$0"`
KIT="$HERE/tpms-kit"
FILES="tpms-boot.sh tpms-loader.js tpmsd.lua tpms-cmd.lua hmi/tpms.js hmi/tpms.css hmi/car.png hmi/stage.png hmi/glow.png hmi/glow-bad.png hmi/scan.png hmi/gear.png hmi/carx_top.png hmi/carx_front.png hmi/IcnTpmsLang_En.png hmi/IcnTpmsLang_Ds.png hmi/IcnTpmsSwap_En.png hmi/IcnTpmsSwap_Ds.png"

# The software route reads the tyres through the car's own Bluetooth chip,
# with libtpms-v3.so riding inside bds. It needs three more files and one more
# rootfs change (the bds wrapper), so it is opt-in: without --sw this installs
# the ESP32 board route exactly as before.
SWFILES="tpms-bds-wrapper.sh libtpms-v3.so ble.bts"

GO=0
START=0
SW=0
KEEP=0
KIT_CHECK=1
for a in "$@"; do
    case "$a" in
        --yes)   GO=1 ;;
        --start) START=1 ;;
        --sw)    SW=1 ;;
        --keep-route) KEEP=1 ;;
        --no-kit-check) KIT_CHECK=0 ;;
        --help|-h) sed -n '2,35p' "$0" | sed 's/^#//; s/^ //'; exit 0 ;;
        *) echo "unknown option: $a" >&2; exit 2 ;;
    esac
done
# MZD Store runs one fixed command for every car. --keep-route: a car on the
# software route stays on it; any other car gets the board route, as without
# the flag. The software route is known by our wrapper (or the trial's) in bds,
# or, once bds is stock again (the Store's Remove ran tpms-rollback.sh, or a
# firmware reflash), by the route file it left: putting that car on the board
# route would report success and show no tyres (1.0.13). A board install on top
# of the software route (no --sw, no --keep-route) is still refused below.
if [ "$KEEP" = 1 ] && [ "$SW" = 0 ]; then
    if grep -q -e "$WSIG" -e "tpms-v3 trial wrapper" "$BDS" 2>/dev/null \
            || [ "`cat "$DIR/route" 2>/dev/null`" = sw ]; then
        SW=1
        # once: in the run through tee below, which keeps it in the log
        { [ -n "${TPMS_TEE:-}" ] || ! command -v tee > /dev/null 2>&1; } && echo "the software route is installed: keeping it (--keep-route)"
    fi
fi

echo "=== tpms-install (dry-run=`[ $GO = 0 ] && echo yes || echo no`) ==="

# --- preflight: read-only checks -------------------------------------------
fail() { echo "!! $*" >&2; exit 1; }
# Before tee's fallback to flash, trial changes, writable probes or remounts.
if [ "$KIT_CHECK" = 1 ]; then
    KIT_RC=1
    if [ -f "$HERE/tpms-kit-check.sh" ]; then
        KIT_REPORT=$(sh "$HERE/tpms-kit-check.sh" "$HERE" 2>&1)
        KIT_RC=$?
    else
        KIT_REPORT="MISSING tpms-kit-check.sh"
    fi
    if [ "$KIT_RC" = 0 ] && ! printf '%s\n' "$KIT_REPORT" | grep -Eq '^kit: [0-9]+ ok, 0 changed, 0 missing, 0 unlisted, 0 invalid$'; then
        KIT_RC=1
        KIT_REPORT="$KIT_REPORT
ERROR tpms-kit-check.sh - incomplete verification report"
    fi
    printf '%s\n' "$KIT_REPORT"
    if [ "$KIT_RC" != 0 ]; then
        # Record a refusal on USB only: never use the flash-log fallback.
        mount -o rw,remount "$HERE" 2>/dev/null || true
        { printf '%s\n' "$KIT_REPORT" >> "$HERE/tpms-install.log"; } 2>/dev/null || true
        FIRST=$(printf '%s\n' "$KIT_REPORT" | sed -n '1,5p')
        fail "the kit on the stick was modified or is incomplete: $FIRST"
    fi
fi
# Everything this prints is kept as well: next to it on the stick when the
# stick takes a write, otherwise on /data_persist. The car's keyboard cannot
# type a pipe, so the script runs itself once more through tee.
if [ -z "${TPMS_TEE:-}" ] && command -v tee > /dev/null 2>&1; then
    TPMS_TEE=1; export TPMS_TEE
    mount -o rw,remount "$HERE" 2>/dev/null || true
    L="$HERE/tpms-install.log"
    { : >> "$L"; } 2>/dev/null || L=/data_persist/tpms-install.log
    echo "=== `date` up `cut -d' ' -f1 /proc/uptime 2>/dev/null` : $0 $*" >> "$L" 2>/dev/null
    RCF=/tmp/tpms-install.rc.$$
    { sh "$0" "$@"; echo $? > "$RCF"; } 2>&1 | tee -a "$L"
    R=`cat "$RCF" 2>/dev/null`; rm -f "$RCF"
    exit ${R:-1}
fi

CR=`printf '\r'`
for f in $FILES; do
    [ -f "$KIT/$f" ] || fail "$KIT/$f missing - copy the whole kit to the stick"
    # Pictures are binary and are full of 0x0d by nature; the line-ending trap
    # is for the shell, Lua, JS and CSS files only.
    case "$f" in
        *.png) ;;
        *) grep -q "$CR" "$KIT/$f" && fail "$KIT/$f has Windows line endings. Re-copy it without opening it." ;;
    esac
done
if [ "$SW" = 1 ]; then
    for f in $SWFILES; do
        [ -f "$KIT/$f" ] || fail "$KIT/$f missing - the software route needs it"
        case "$f" in
            *.so|*.bts) ;;
            *) grep -q "$CR" "$KIT/$f" && fail "$KIT/$f has Windows line endings. Re-copy it without opening it." ;;
        esac
    done
fi
grep -q "$CR" "$0" && fail "$0 has Windows line endings. Re-copy it."
grep -q "$SIG" "$KIT/tpms-boot.sh" || fail "$KIT/tpms-boot.sh is not the kit's boot script"
grep -q "^/\* $LSIG begin" "$KIT/tpms-loader.js" && grep -q "^/\* $LSIG end \*/" "$KIT/tpms-loader.js" \
    || fail "$KIT/tpms-loader.js is not the kit's loader"

[ -f "$STAGE" ] || fail "$STAGE missing - wrong unit or firmware"
[ -x /usr/bin/lua ] || which lua > /dev/null 2>&1 || fail "no lua on this unit"
if [ "$SW" = 1 ]; then
    # Nothing here needs cdc-acm: the radio is the car's own.
    [ -f "$BDS" ] || fail "$BDS missing - wrong unit or firmware"
    grep -q "$WSIG" "$KIT/tpms-bds-wrapper.sh" || fail "$KIT/tpms-bds-wrapper.sh is not the kit's wrapper (its signature line is missing - the kit was modified?)"
    [ "`head -c 4 "$KIT/ble.bts" 2>/dev/null`" = "BTSB" ] || fail "$KIT/ble.bts is not a BTS script"
    [ "`wc -c < "$KIT/ble.bts"`" -gt 40000 ] || fail "$KIT/ble.bts looks too small to be the spliced pack"
    # A wrapper already in place is fine to replace; a bds.real that does NOT
    # match the backup is not, because then we no longer know what the real
    # bds is and could wrap a wrapper.
    if grep -q "tpms-v3 trial wrapper" "$BDS" 2>/dev/null; then
        # the trip tool's wrapper, still armed: its own "off" restores bds
        # byte for byte, and this must start from that stock bds
        fail "the TPMS trial is still armed. Run first:
       sh `dirname "$0"`/tpms-v3.sh off
   then run this again."
    elif grep -q "$WSIG" "$BDS" 2>/dev/null; then
        BDSSTATE=ours
        [ -x "$BDSREAL" ] || fail "$BDS is our wrapper but $BDSREAL is missing - run tpms-rollback.sh first"
    elif [ -e "$BDSREAL" ]; then
        fail "$BDSREAL exists but $BDS is not our wrapper - run tpms-rollback.sh first"
    else
        BDSSTATE=stock
    fi
else
    [ -n "`find /lib/modules -name cdc-acm.ko 2>/dev/null`" ] || fail "cdc-acm.ko not found - the bridge can't work"
    # A board install on top of a software one would set the route back to
    # board and leave the bds wrapper running: the library would still
    # preload, still reach for the radio and still write to a FIFO nobody
    # reads. Half of each route is worse than either, so refuse and name the
    # way out. tpms-rollback.sh without --purge keeps the tyre rotation and
    # the alert settings, so this costs nothing but one more command.
    if [ -f "$BDS" ] && grep -q "$WSIG" "$BDS" 2>/dev/null; then
        fail "the software route is installed (the bds wrapper is in $BDS).
   Take it off first, which keeps your settings:
       sh `dirname "$0"`/tpms-rollback.sh
   then run this again. Or install the software route with --sw."
    fi
fi
[ -d /data ] || fail "/data missing - can't install the screen loader"
touch /data_persist/.tpms-w 2>/dev/null && rm -f /data_persist/.tpms-w || fail "/data_persist is not writable"

if which tcpsvd > /dev/null 2>&1 || busybox --list 2>/dev/null | grep -qx tcpsvd; then
    TCP=yes
else
    TCP=no
fi

# The screen loader file is shared: other add-ons (speedmap) keep their own
# "/* <name>-loader begin ... end */" block in it. Only our block, or the
# unmarked loader older kits wrote (its "/* tpms-loader:" header down to its
# tpms.js line), is ever taken out; every other line stays byte for byte.
# loader_ok refuses a file where one of ours is not closed, so a half block
# can never take another add-on's lines with it.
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
# other add-ons' blocks, which must all be there after we write the file
loader_others() {
    [ -f "$1" ] || { echo 0; return; }
    awk '/-loader begin/ && !/tpms-loader/ { n++ } END { print n + 0 }' "$1"
}

if grep -q "$SIG" "$STAGE"; then HOOKED=yes; else HOOKED=no; fi
if [ ! -f "$DEVJS" ]; then
    DEVSTATE=absent
elif grep -q "$LSIG" "$DEVJS"; then
    DEVSTATE=ours
    loader_ok "$DEVJS" || fail "the TPMS loader in $DEVJS is not closed (a begin line without its end, or the
   old loader without its tpms.js line). Nothing changed. Fix that file first."
else
    DEVSTATE=foreign
fi

# --- USB, for a second copy of the backups -----------------------------------
USB=""
usb_writable() {
    touch "$1/.w" 2>/dev/null && { rm -f "$1/.w"; return 0; }
    [ "$GO" = 1 ] || return 1
    mount -o remount,rw "$1" 2>/dev/null && touch "$1/.w" 2>/dev/null && { rm -f "$1/.w"; return 0; }
    return 1
}
if usb_writable "$HERE"; then USB="$HERE"; fi

echo "stage_wifi.sh hook : $HOOKED`[ -x "$STAGE" ] || echo ' (file NOT executable - nothing in it runs)'`"
echo "screen loader      : $DEVSTATE"
echo "tcpsvd             : $TCP`[ $TCP = no ] && echo ' (tyre rotation will not be saved)'`"
echo "USB backup copy    : ${USB:-<none, /data_persist only>}"
echo ""
echo "PLAN:"
echo "  1. back up $STAGE`[ $DEVSTATE = foreign ] && echo " and $DEVJS"` -> $PBACKUP ${USB:+and $USB/tpms-backup}"
echo "     (an existing backup is never overwritten)"
echo "  2. copy the kit to $DIR"
echo "  3. put the screen loader block in $DEVJS (other lines in it kept)"
if [ "$HOOKED" = yes ] && [ ! -x "$STAGE" ]; then
    echo "  4. stage_wifi.sh hook already there, but the file is NOT executable: remount / rw, chmod 755, remount ro"
elif [ "$HOOKED" = yes ]; then
    echo "  4. stage_wifi.sh hook already there - root fs not touched"
else
    echo "  4. remount / rw, add one line to $STAGE, check it, remount ro"
fi
[ "$START" = 1 ] && echo "  5. start the services now"
echo ""

if [ "$GO" != 1 ]; then
    echo "DRY RUN - nothing changed. Re-run with --yes to install."
    exit 0
fi

# --- 1. backups ----------------------------------------------------------------
mkdir -p "$PBACKUP" || fail "cannot create $PBACKUP"
if [ -f "$PBACKUP/stage_wifi.sh" ]; then
    echo "  kept existing backup $PBACKUP/stage_wifi.sh"
elif [ "$HOOKED" = no ]; then
    cp "$STAGE" "$PBACKUP/stage_wifi.sh" || fail "backup of $STAGE failed - nothing changed"
fi
if [ "$DEVSTATE" = foreign ] && [ ! -f "$PBACKUP/developer_mode_GuiConfig.js" ]; then
    cp "$DEVJS" "$PBACKUP/developer_mode_GuiConfig.js" || fail "backup of $DEVJS failed - nothing changed"
fi
# bds is stock here (not our wrapper, no bds.real), so it IS the real bds. A
# backup that differs was taken under an earlier firmware: a reflash keeps
# /data_persist. Restoring that one would put the old firmware's bds back, so
# it is set aside as bds.old and this bds becomes the backup (1.0.13).
if [ "$SW" = 1 ] && [ "$BDSSTATE" = stock ] && [ -f "$PBACKUP/bds" ] && ! cmp -s "$BDS" "$PBACKUP/bds"; then
    mv -f "$PBACKUP/bds" "$PBACKUP/bds.old" || fail "cannot set aside the old $PBACKUP/bds - nothing changed"
    [ -n "$USB" ] && rm -f "$USB/tpms-backup/bds"
    echo "  $PBACKUP/bds was another firmware's bds: kept as bds.old, backing up this one"
fi
if [ "$SW" = 1 ] && [ "$BDSSTATE" = stock ] && [ ! -f "$PBACKUP/bds" ]; then
    cp "$BDS" "$PBACKUP/bds" || fail "backup of $BDS failed - nothing changed"
    cmp -s "$BDS" "$PBACKUP/bds" || fail "backup of $BDS does not match - nothing changed"
fi
if [ -n "$USB" ]; then
    mkdir -p "$USB/tpms-backup"
    for f in "$PBACKUP"/*; do
        [ -f "$f" ] && [ ! -f "$USB/tpms-backup/`basename "$f"`" ] && cp "$f" "$USB/tpms-backup/"
    done
fi
echo "1. backups in $PBACKUP ${USB:+and $USB/tpms-backup}"

# --- 2. the kit ------------------------------------------------------------------
mkdir -p "$DIR/hmi" || fail "cannot create $DIR"
for f in $FILES; do
    cp "$KIT/$f" "$DIR/$f.new" && mv "$DIR/$f.new" "$DIR/$f" || fail "copy of $f failed"
    cmp -s "$KIT/$f" "$DIR/$f" || fail "$DIR/$f does not match the kit"
done
rm -f "$DIR/disabled"
if [ "$SW" = 1 ]; then
    for f in ble.bts; do
        cp "$KIT/$f" "$DIR/$f.new" && mv "$DIR/$f.new" "$DIR/$f" || fail "copy of $f failed"
        cmp -s "$KIT/$f" "$DIR/$f" || fail "$DIR/$f does not match the kit"
    done
    echo sw > "$DIR/route" || fail "cannot write $DIR/route"
    # A fresh install starts the wrapper's bad-start count from zero and
    # clears any self-disable a previous attempt left behind.
    rm -f "$DIR/bds-fails" "$DIR/bds-when" "$DIR/bds-off" "$DIR/keep-next"
    # The first starts after an install keep their logs on flash, so they
    # can be brought home; after that the wrapper stops writing them.
    echo "${TPMS_KEEP_STARTS:-10}" > "$DIR/keep-logs"
else
    echo board > "$DIR/route" || fail "cannot write $DIR/route"
fi
echo "2. kit copied to $DIR (route: `cat "$DIR/route"`)"

# --- 3. the screen loader -------------------------------------------------------
# What is there now, minus any loader of ours, then our block at the end.
mkdir -p "`dirname "$DEVJS"`" || fail "cannot create `dirname "$DEVJS"`"
LKEEP="$DEVJS.keep"
rm -f "$LKEEP" "$DEVJS.new" "$DEVJS.chk"
if [ -f "$DEVJS" ]; then
    loader_strip "$DEVJS" "$LKEEP" || { rm -f "$LKEEP"; fail "could not read $DEVJS - not changed"; }
else
    : > "$LKEEP" || fail "could not write $LKEEP"
fi
# a last line without its newline gets one, so our block starts a line
[ -s "$LKEEP" ] && [ -n "`tail -c 1 "$LKEEP"`" ] && echo "" >> "$LKEEP"
cat "$LKEEP" "$KIT/tpms-loader.js" > "$DEVJS.new" || { rm -f "$LKEEP" "$DEVJS.new"; fail "could not write $DEVJS.new - $DEVJS not changed"; }
# One block of ours, everyone else's blocks still there, and taking ours out
# again gives back exactly the lines that were kept.
N=`grep -c "^/\* $LSIG begin" "$DEVJS.new"`
if [ "$N" != 1 ] || [ "`loader_others "$DEVJS"`" != "`loader_others "$DEVJS.new"`" ] \
        || ! loader_strip "$DEVJS.new" "$DEVJS.chk" || ! cmp -s "$DEVJS.chk" "$LKEEP"; then
    rm -f "$LKEEP" "$DEVJS.new" "$DEVJS.chk"
    fail "$DEVJS.new check failed ($N blocks of ours) - $DEVJS not changed"
fi
rm -f "$LKEEP" "$DEVJS.chk"
mv "$DEVJS.new" "$DEVJS" || fail "could not write $DEVJS"
grep -q "$LSIG" "$DEVJS" || fail "$DEVJS check failed"
echo "3. screen loader block in $DEVJS (`loader_others "$DEVJS"` other add-on block(s) kept)"

# A running bds can keep the root mount busy until the requested reboot.
root_readonly() {
    if mount -o remount,ro /; then
        echo "root fs back to read-only"
    else
        echo "root fs remains writable until restart (remount read-only failed)"
    fi
}

# --- 4. the boot hook ---------------------------------------------------------------
# The service manager execs stage_wifi.sh itself, so without its execute bit
# no line in it runs - and the car's BusyBox 1.19.2 cp gives a file it
# overwrites the SOURCE's mode: a kit that writes its copy and cp's it over
# leaves 644 (25 Oct 2026, after another add-on's install, no hook ran at
# all). 755 is the firmware's own mode; it is put back on every install.
if [ "$HOOKED" = no ]; then
    mount -o remount,rw / || fail "remount,rw failed - root fs not touched. Files from steps 2-3 stay; run tpms-rollback.sh to remove them"
    echo "$HOOK" >> "$STAGE"
    N=`grep -c "$SIG" "$STAGE"`
    if [ "$N" != 1 ] || ! sh -n "$STAGE"; then
        echo "!! hook check failed ($N lines) - restoring $STAGE" >&2
        cp "$PBACKUP/stage_wifi.sh" "$STAGE"
        chmod 755 "$STAGE"
        sync
        root_readonly
        exit 1
    fi
    chmod 755 "$STAGE"
    sync
    root_readonly
    echo "4. boot hook added to $STAGE"
elif [ ! -x "$STAGE" ]; then
    mount -o remount,rw / || fail "remount,rw failed - $STAGE is not executable, so the boot hook cannot run. Files from steps 2-3 stay"
    chmod 755 "$STAGE"
    sync
    root_readonly
    [ -x "$STAGE" ] || fail "$STAGE is still not executable"
    echo "4. boot hook already in $STAGE; the file had lost its execute bit (no line in it ran) - 755 again"
else
    echo "4. boot hook already in $STAGE"
fi
sync

# --- 4b. the bds wrapper (software route only) --------------------------------------
# The same shape as the boot hook above: remount rw, make the change, check it,
# put the rootfs back read-only, and restore from the backup if the check fails.
# The order matters - bds.real must exist BEFORE bds becomes the wrapper, or a
# boot in between would exec a file that is not there.
if [ "$SW" = 1 ]; then
    mount -o remount,rw / || fail "remount,rw failed - the bds wrapper was not installed. The rest is in place; run tpms-rollback.sh to remove it"
    SWFAIL=
    if [ "$BDSSTATE" = stock ]; then
        cp -p "$BDS" "$BDSREAL" || SWFAIL="cannot write $BDSREAL"
        [ -n "$SWFAIL" ] || cmp -s "$PBACKUP/bds" "$BDSREAL" || SWFAIL="$BDSREAL does not match the backup"
    fi
    if [ -z "$SWFAIL" ]; then
        cp "$KIT/libtpms-v3.so" "$BDSSO.new" && mv "$BDSSO.new" "$BDSSO" || SWFAIL="cannot write $BDSSO"
        [ -n "$SWFAIL" ] || cmp -s "$KIT/libtpms-v3.so" "$BDSSO" || SWFAIL="$BDSSO does not match the kit"
    fi
    if [ -z "$SWFAIL" ]; then
        # bds is running, so it cannot be written in place (ETXTBSY): write
        # beside it and rename over, which is atomic.
        cp "$KIT/tpms-bds-wrapper.sh" "$BDS.new" && chmod 755 "$BDS.new"             && grep -q "$WSIG" "$BDS.new" && mv -f "$BDS.new" "$BDS" || SWFAIL="cannot install the wrapper"
        [ -n "$SWFAIL" ] || grep -q "$WSIG" "$BDS" 2>/dev/null || SWFAIL="$BDS is not the wrapper after installing it"
        [ -n "$SWFAIL" ] || [ -x "$BDS" ] || SWFAIL="$BDS is not executable"
    fi
    if [ -n "$SWFAIL" ]; then
        echo "!! $SWFAIL - putting bds back" >&2
        rm -f "$BDS.new" "$BDSSO.new"
        cp "$PBACKUP/bds" "$BDS.new" && chmod 755 "$BDS.new" && mv -f "$BDS.new" "$BDS"
        if ! cmp -s "$PBACKUP/bds" "$BDS"; then
            sync; mount -o remount,ro /
            fail "bds could NOT be restored. $BDSREAL and $PBACKUP are kept - run tpms-rollback.sh"
        fi
        rm -f "$BDSREAL" "$BDSSO"
        sync
        root_readonly
        fail "the bds wrapper was not installed, and bds is back to stock"
    fi
    sync
    root_readonly
    echo "4b. bds wrapper in $BDS, real bds kept as $BDSREAL"
fi

# --- 5. start now (optional) -------------------------------------------------------
if [ "$START" = 1 ]; then
    TPMS_BOOT_DELAY=0 sh "$DIR/tpms-boot.sh" > /dev/null 2>&1 &
    echo "5. services started (log: /tmp/tpms/boot.log)"
fi

echo ""
if [ "$SW" = 1 ]; then
    # the bds wrapper and the BLE service pack take effect at bds's next
    # start: a reboot (the touch kit does one itself), or a real power-down
    # if TPMS or Bluetooth is not back after it
    echo "DONE. Now: reboot. Then Applications -> Tyre pressure (TPMS)."
    echo "Not back after it: a real power-down (ignition off, open the door,"
    echo "wait for a dark screen + 30 s, start again)."
else
    echo "DONE. Reboot to show 'Tyre pressure (TPMS)' in Applications."
fi
if [ "$SW" = 1 ]; then
    echo "Software route: no board to plug in. The car's own Bluetooth reads"
    echo "the tyres, and the phone and CarPlay keep working as they do now."
    echo "If bds restarts with the library inside, the wrapper runs it stock for"
    echo "the rest of that boot and tries again the next; --off below for good."
else
    echo "Plug the ESP32 bridge into the USB port (not the CarPlay one)."
fi
echo "Switch off: sh tpms-rollback.sh --off   Undo: sh tpms-rollback.sh"
