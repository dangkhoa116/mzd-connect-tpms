#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
# SPDX-License-Identifier: MIT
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

# Memory, once a minute, for a head unit that restarts by itself: sm.conf
# resets the board when Opera (or bds, or ~30 others) dies, and Opera runs
# the add-on all drive long. One line: uptime, free and cached kB, then the
# resident kB of opera and bds. /tmp only; the wrapper's keeper takes it to
# flash with the other logs, so the drive before a restart is still there.
(
    MEM="$RUN/mem.log"
    # by /proc/*/comm, read by the shell itself (no pidof needed, no forks)
    rss() {
        for P in /proc/[0-9]*; do
            read N < "$P/comm" 2>/dev/null || continue
            [ "$N" = "$1" ] || [ "$N" = "${2:-$1}" ] || continue
            R=`sed -n 's/^VmRSS:[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$P/status" 2>/dev/null`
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
        echo "`cut -d' ' -f1 /proc/uptime 2>/dev/null` free $F cached $C opera `rss opera` bds `rss BdsMainThread bds.real`" >> "$MEM"
        # four hours of it at most
        if [ `wc -l < "$MEM" 2>/dev/null || echo 0` -gt 300 ]; then
            tail -n 240 "$MEM" > "$MEM.new" 2>/dev/null && mv -f "$MEM.new" "$MEM"
        fi
        sleep 60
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
