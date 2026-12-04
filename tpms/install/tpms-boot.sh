#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
#
# tpms-boot.sh - starts the TPMS add-on's two services at boot:
#   tpmsd.lua    reads the ESP32 bridge, writes /tmp/tpms/data.json
#   tpms-cmd.lua saves tyre rotation (tcpsvd on 127.0.0.1:8766)
#
# Installed in /data_persist/tpms by tpms-install.sh. One line in
# /jci/scripts/stage_wifi.sh runs it in the background at every boot, so it
# never holds up the services that wait for stage_wifi (WiFi, CarPlay).
#
# Switch it off without touching the root file system:
#   touch /data_persist/tpms/disabled        (then reboot)
#
# Written for BusyBox ash.

DIR=/data_persist/tpms
RUN=/tmp/tpms
PORT=8766
# Which way the tyre data arrives. "board" is the ESP32 on /dev/ttyACM0;
# "sw" is the car's own radio, with libtpms-v3.so inside bds writing the same
# lines into a FIFO. tpms-install.sh writes this file; anything else is board,
# because that is the route that was here first and the safer default.
ROUTE=`cat "$DIR/route" 2>/dev/null`
[ "$ROUTE" = sw ] || ROUTE=board
DELAY=${TPMS_BOOT_DELAY:-20}    # let the head unit finish booting first

[ -f "$DIR/disabled" ] && exit 0
mkdir -p "$RUN" || exit 1
LOG="$RUN/boot.log"
log() { echo "`cut -d' ' -f1 /proc/uptime 2>/dev/null` $*" >> "$LOG"; }

# One copy only.
if [ -f "$RUN/boot.pid" ] && kill -0 "`cat "$RUN/boot.pid"`" 2>/dev/null; then
    log "already running"
    exit 0
fi
echo $$ > "$RUN/boot.pid"

# --- screen loader repair
# A factory reset of the screen ends in `rm -rf /data/*` at the next boot
# (/sbin/init_cmu, [fw] 74.00.331): developer_mode_GuiConfig.js goes, our
# block with it, while /data_persist and the stage_wifi.sh hook stay. The
# TPMS row was then gone for good (reported, 4 Dec 2026). Put our block back
# when neither it nor the unmarked loader of older kits is in the file;
# every other line is kept. Before the delay, so the screen usually reads it
# on this boot already (otherwise from the next one). tpms-rollback.sh stops
# this script before it takes the block out.
DEVJS=${TPMS_DEVJS:-/data/integration/developer_mode_GuiConfig.js}
if [ -f "$DIR/tpms-loader.js" ] && ! grep -q -e '^/\* tpms-loader begin' -e '^/\* tpms-loader:' "$DEVJS" 2>/dev/null; then
    if mkdir -p "`dirname "$DEVJS"`" && {
            if [ -f "$DEVJS" ]; then
                cat "$DEVJS"
                [ -s "$DEVJS" ] && [ -n "`tail -c 1 "$DEVJS"`" ] && echo ""
            fi
            cat "$DIR/tpms-loader.js"
        } > "$DEVJS.tpms-new" && mv -f "$DEVJS.tpms-new" "$DEVJS"; then
        log "screen loader block was missing (factory reset?) - put back"
    else
        rm -f "$DEVJS.tpms-new"
        log "screen loader block missing, could not put it back"
    fi
fi
# --- end of screen loader repair

log "tpms-boot start, waiting $DELAY s"
sleep "$DELAY"

LUA=/usr/bin/lua
[ -x "$LUA" ] || LUA=lua

# Where the frames come from, and what that needs.
if [ "$ROUTE" = sw ]; then
    SRC=$RUN/tpms.fifo
    # The bds wrapper makes this before bds starts, so normally it is already
    # here. Make it anyway: the daemon needs something to open, and a boot
    # where the wrapper did not run should still give a working screen that
    # says "no connection" rather than a daemon that exits.
    [ -p "$SRC" ] || { rm -f "$SRC"; mkfifo "$SRC" 2>> "$LOG"; }
    log "software route: reading $SRC"
else
    SRC=/dev/ttyACM0
    # The ESP32 bridge needs the kernel's CDC-ACM driver (on disk, not loaded
    # by JCI). Nothing to load on the software route - the radio is bds's.
    if [ ! -d /sys/module/cdc_acm ]; then
        KO=`find /lib/modules -name cdc-acm.ko 2>/dev/null | head -n 1`
        if [ -n "$KO" ] && insmod "$KO" 2>> "$LOG"; then
            log "cdc-acm loaded"
        else
            log "cdc-acm NOT loaded"
        fi
    fi
fi

# Tyre rotation service, loopback only.
TCPSVD=`which tcpsvd 2>/dev/null`
[ -n "$TCPSVD" ] || { busybox --list 2>/dev/null | grep -qx tcpsvd && TCPSVD="busybox tcpsvd"; }
if [ -n "$TCPSVD" ]; then
    (
        while [ ! -f "$DIR/disabled" ]; do
            $TCPSVD -E 127.0.0.1 "$PORT" "$LUA" "$DIR/tpms-cmd.lua" --map "$DIR/map" 2>> "$LOG"
            log "tcpsvd exited, restart in 10 s"
            sleep 10
        done
    ) &
    log "rotation service on 127.0.0.1:$PORT"
else
    log "no tcpsvd: tyre rotation can't be saved"
fi

# Memory, every 10 s, for a head unit that restarts by itself: sm.conf
# resets the board when Opera (or bds, or ~30 others) dies or hangs, and
# Opera runs the add-on all drive long. One line: uptime, free and cached kB,
# opera's resident and virtual kB, bds's resident kB. Every 10 s because
# minute samples missed the final interval of a reported freeze (18 Oct
# 2026). The old sm report is reused: its ~495 MB is VSZ, and ~400 MB
# Active(anon) belongs to the whole system, not Opera's measured RSS.
# /tmp only; the wrapper's keeper takes it to flash with the other logs.
# The same loop keeps the screen's own log (hmi.log, from tpms-cmd.lua) on
# flash when it changes, and the last start's as .prev: what the screen did
# just before a freeze survives the restart.
(
    MEM="$RUN/mem.log"
    LD="$DIR/log"
    mkdir -p "$LD" 2>/dev/null
    rm -f "$LD/hmi.log.prev" "$LD/hmi.log.1.prev"
    for H in hmi.log hmi.log.1; do
        [ -f "$LD/$H" ] && mv -f "$LD/$H" "$LD/$H.prev" 2>/dev/null
    done
    # by /proc/*/comm, read by the shell itself (no pidof needed, no forks):
    # vm FIELD NAME [OTHER-NAME]
    vm() {
        for P in /proc/[0-9]*; do
            read N < "$P/comm" 2>/dev/null || continue
            [ "$N" = "$2" ] || [ "$N" = "${3:-$2}" ] || continue
            R=`sed -n "s/^$1:[[:space:]]*\([0-9][0-9]*\).*/\1/p" "$P/status" 2>/dev/null`
            [ -n "$R" ] || continue     # the process may have exited
            echo "$R"
            return
        done
        echo -
    }
    while [ ! -f "$DIR/disabled" ]; do
        F=`sed -n 's/^MemFree:[[:space:]]*\([0-9][0-9]*\).*/\1/p' /proc/meminfo 2>/dev/null`
        C=`sed -n 's/^Cached:[[:space:]]*\([0-9][0-9]*\).*/\1/p' /proc/meminfo 2>/dev/null`
        # bds renames its main thread after startup; its wrapper shells are "bds".
        echo "`cut -d' ' -f1 /proc/uptime 2>/dev/null` free $F cached $C opera `vm VmRSS opera` vsz `vm VmSize opera` bds `vm VmRSS BdsMainThread bds.real`" >> "$MEM"
        # an hour of it at most
        if [ `wc -l < "$MEM" 2>/dev/null || echo 0` -gt 400 ]; then
            tail -n 360 "$MEM" > "$MEM.new" 2>/dev/null && mv -f "$MEM.new" "$MEM"
        fi
        for H in hmi.log hmi.log.1; do
            [ -f "$RUN/$H" ] || continue
            [ "`wc -c < "$RUN/$H"`" = "`wc -c < "$LD/$H" 2>/dev/null`" ] || cp -f "$RUN/$H" "$LD/$H" 2>/dev/null
        done
        sleep 10
    done
) > /dev/null 2>&1 &

# The daemon, restarted if it ever stops.
while [ ! -f "$DIR/disabled" ]; do
    "$LUA" "$DIR/tpmsd.lua" --dev "$SRC" --out "$RUN/data.json" --map "$DIR/map" 2>> "$LOG"
    log "tpmsd exited ($?), restart in 10 s"
    sleep 10
done
log "disabled, stopping"
rm -f "$RUN/boot.pid"
