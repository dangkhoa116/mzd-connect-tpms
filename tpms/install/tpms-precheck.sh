#!/bin/sh
# TPMS pre-install check. Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
#
# Read-only. Changes NOTHING on the car. It answers, before you commit to an
# install, the few things that were never verified here: is tcpsvd really on
# this unit, is Lua, is the loopback port free, is the kit complete on the
# stick, and is stage_wifi.sh still stock.
#
# One command, because the car's keyboard cannot type the pipe character:
#     sh /tmp/mnt/sda1/tpms-precheck.sh

HERE=`dirname "$0"`
KIT="$HERE/tpms-kit"
OUT="$HERE"/tpms-precheck-`date +%Y%m%d-%H%M%S`.txt
T=/tmp/tpms-pre.$$
BAD=0
WARN=0

say() { echo "$*"; echo "$*" >>"$OUT"; }
ok()   { say "  ok    $*"; }
bad()  { say "  !!    $*"; BAD=`expr $BAD + 1`; }
warn() { say "  ?     $*"; WARN=`expr $WARN + 1`; }

mount -o rw,remount "$HERE" 2>/dev/null || true

# keep the report on the stick if the stick is there, otherwise in /tmp
[ -d "$HERE" ] || OUT=/tmp/tpms-precheck.txt
echo "=== tpms-precheck ===" >"$OUT" 2>/dev/null
[ -f "$OUT" ] || OUT=/tmp/tpms-precheck.txt
echo "=== tpms-precheck ===" >"$OUT"
say "date `date`"
say ""

say "1. programs the boot script needs"
w=`which lua 2>/dev/null`
[ -n "$w" ] || [ ! -x /usr/bin/lua ] || w=/usr/bin/lua
if [ -n "$w" ]; then ok "lua at $w"; else bad "lua NOT FOUND - the tyre daemon needs it"; fi
# tcpsvd only saves the tyre rotation, and insmod only serves the ESP32
# board: neither may stop an install of the software route
w=`which tcpsvd 2>/dev/null`
[ -n "$w" ] || { busybox --list 2>/dev/null | grep -qx tcpsvd && w="busybox tcpsvd"; }
if [ -n "$w" ]; then ok "tcpsvd at $w"; else warn "no tcpsvd - everything works except saving a tyre rotation"; fi
w=`which insmod 2>/dev/null`
if [ -n "$w" ]; then ok "insmod at $w"; else warn "no insmod - only the ESP32 board route needs it"; fi
say ""

say "2. the USB serial driver (ESP32 board route only)"
M=/lib/modules/3.0.35/kernel/drivers/usb/class/cdc-acm.ko
if [ -f "$M" ]; then ok "cdc-acm.ko present"; else warn "cdc-acm.ko missing at $M - only the ESP32 board route needs it"; fi
if [ -d /sys/module/cdc_acm ]; then ok "cdc-acm already loaded"; else say "        (not loaded yet - normal, the boot script insmods it)"; fi
say ""

say "3. loopback port 8766 (tyre rotation + alert settings)"
netstat -an >"$T" 2>/dev/null
if [ -s "$T" ]; then
    # ":8766" and not plain "8766", so a port like 48766 is not a false alarm
    if grep -q ":8766" "$T"; then
        bad "something already listens on 8766"
        grep ":8766" "$T" >>"$OUT"
    else
        ok "8766 is free"
    fi
else
    warn "netstat gave nothing - cannot tell; the install still works, rotation may not"
fi
rm -f "$T"
say ""

say "4. the kit on the stick"
if [ -f "$HERE/tpms-kit-check.sh" ]; then
    KIT_REPORT=$(sh "$HERE/tpms-kit-check.sh" "$HERE" 2>&1)
    KIT_RC=$?
    if [ "$KIT_RC" = 0 ] && ! printf '%s\n' "$KIT_REPORT" | grep -Eq '^kit: [0-9]+ ok, 0 changed, 0 missing, 0 unlisted, 0 invalid$'; then
        KIT_RC=1
        KIT_REPORT="$KIT_REPORT
ERROR tpms-kit-check.sh - incomplete verification report"
    fi
    say "$KIT_REPORT"
    if [ "$KIT_RC" = 0 ]; then ok "USB kit checksums match"
    else bad "the kit on the stick was modified or is incomplete"; fi
else
    bad "MISSING tpms-kit-check.sh - cannot verify the kit"
fi
N=0
for f in tpms-boot.sh tpms-loader.js tpmsd.lua tpms-cmd.lua \
         hmi/tpms.js hmi/tpms.css \
         hmi/car.png hmi/stage.png hmi/glow.png hmi/glow-bad.png \
         hmi/scan.png hmi/gear.png \
         hmi/carx-top.png hmi/carx-front.png
do
    # the x-ray files really are named with an underscore on disk; build them
    # back here rather than typing one at the terminal
    g=`echo "$f" | sed 's/carx-/carx_/'`
    if [ -f "$KIT/$g" ]; then N=`expr $N + 1`; else bad "missing from the kit: $g"; fi
done
[ $N -gt 0 ] && ok "$N kit files present"
if [ -f "$KIT/hmi/car.svg" ]; then
    warn "an old SVG kit is still on the stick - rebuild it on the PC"
fi
say ""

say "5. the one root-fs file the install touches"
S=/jci/scripts/stage_wifi.sh
if [ -f "$S" ]; then
    L=`wc -l <"$S"`
    say "        $S has $L line(s)"
    if grep -q "tpms" "$S"; then
        warn "it already mentions tpms - TPMS looks installed already"
    else
        ok "stock, no tpms hook yet"
    fi
    # the service manager execs it: without x, no line in it runs
    if [ -x "$S" ]; then ok "executable, as the firmware ships it"
    else warn "NOT executable (another kit's cp?) - nothing in it runs; the install sets 755 again"; fi
else
    bad "$S not found"
fi
say ""

say "6. the software route (only matters if you install with --sw)"
B=/jci/bds/bds
if [ -f "$B" ]; then
    if grep -q "tpms-v3 trial wrapper" "$B" 2>/dev/null; then
        bad "the TPMS trial is still armed - run tpms-v3.sh off first"
    elif grep -q "TPMS bds wrapper" "$B" 2>/dev/null; then
        warn "bds is already our wrapper - TPMS software route looks installed"
    else
        ok "bds is stock"
    fi
else
    bad "$B not found"
fi
if grep -q "tpms-v3 trial wrapper" "$B" 2>/dev/null; then
    :   # its bds.real is the trial's own, and its off command removes it
elif [ -e /jci/bds/bds.real ]; then
    bad "/jci/bds/bds.real is left over - run tpms-rollback.sh before installing"
else
    ok "no leftover bds.real"
fi
if [ -f "$KIT/ble.bts" ]; then
    ok "the spliced service pack is in the kit"
else
    say "        (no ble.bts in the kit - only the board route can be installed)"
fi
if [ -f "$KIT/libtpms-v3.so" ] && [ -f "$KIT/tpms-bds-wrapper.sh" ]; then
    ok "the library and the bds wrapper are in the kit"
else
    say "        (no library or wrapper in the kit - only the board route can be installed)"
fi
say ""

say "7. room on /data_persist"
D=`df /data_persist 2>/dev/null | tail -1`
if [ -n "$D" ]; then say "        $D"; ok "/data_persist readable"; else warn "df gave nothing"; fi
if [ -d /data_persist ]; then ok "/data_persist exists"; else bad "/data_persist missing"; fi
say ""

say "===================================================================="
if [ $BAD -gt 0 ]; then
    say "RESULT: $BAD problem(s). Do NOT install until they are sorted."
else
    if [ $WARN -gt 0 ]; then
        say "RESULT: clear to install ($WARN thing(s) could not be checked)."
    else
        say "RESULT: everything checks out. Clear to install."
    fi
fi
say ""
say "One thing no script can test from here: whether the browser will let"
say "the screen talk to 127.0.0.1:8766. If it will not, everything still"
say "works except the Rotate tyres button and the Alerts panel saving."
say ""
say "Saved to $OUT"
