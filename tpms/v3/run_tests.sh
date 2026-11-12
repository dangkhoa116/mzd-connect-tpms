#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
#
# run_tests.sh - build and test libtpms-v3 on the PC. Run it in WSL (or any
# Linux); nothing here needs the car.
#
#   sh run_tests.sh            x64 build + unit + integration + daemon chain
#   sh run_tests.sh --arm      also cross-build for the car, run the unit
#                              tests under qemu-arm, and check the car
#                              loader can take the library
#
# The car build uses GNU arm-linux-gnueabi-gcc ONLY: a zig/lld-linked
# library crashed bds on the car's glibc 2.11 (see ../../STATUS.md).

set -u
HERE=`dirname "$0"`
W=${TPMS_WORK:-/tmp/tpms-v3-build}
CC=${CC:-gcc}
ARMCC=${ARMCC:-arm-linux-gnueabi-gcc}
# Optional flags for a CMU-compatible sysroot/libdl when cross-compiling.
ARM_CFLAGS=${ARM_CFLAGS:-}
ARM_LDFLAGS=${ARM_LDFLAGS:-}
LUA=${LUA:-lua5.1}
WARN="-Wall -Wextra"
fails=0

mkdir -p "$W" || exit 1
echo "work dir: $W"

step() { echo; echo "== $*"; }
bad()  { echo "!! $*"; fails=`expr $fails + 1`; }

# ------------------------------------------------- the BLE service pack
# Synthetic scripts, so this needs no firmware and runs everywhere. Point
# BTS_REAL at a directory holding TI128x_INIT.bts and TI128x-INIT-BLE.bts
# to have the real spliced script checked as well.
step "bts splice (synthetic scripts; set BTS_REAL=<dir> for the real ones)"
PY=${PYTHON:-python3}
if command -v "$PY" > /dev/null 2>&1; then
    if [ -n "${BTS_REAL:-}" ]; then
        "$PY" "$HERE/../tools/test_bts_splice.py" --real "$BTS_REAL" \
            | grep -E '^(ok|!!|RESULT|[0-9]+ checks)' || bad "bts splice tests failed"
    else
        "$PY" "$HERE/../tools/test_bts_splice.py" \
            | grep -E '^(ok|!!|RESULT|[0-9]+ checks)' || bad "bts splice tests failed"
    fi
else
    echo "   (no $PY - skipped)"
fi

# ----------------------------------------------------------- x64 library
step "x64 library"
$CC -shared -fPIC -O2 $WARN -o "$W/libtpms-v3-x64.so" "$HERE/v3.c" -ldl \
    2> "$W/cc-x64.txt" || bad "x64 build failed"
[ -s "$W/cc-x64.txt" ] && { cat "$W/cc-x64.txt"; bad "x64 build had warnings"; }
ls -l "$W/libtpms-v3-x64.so" 2>/dev/null

# ------------------------------------------------------------ unit tests
step "unit tests (transparency, credit rewrite, ATT chain, aborts)"
$CC -g -O1 $WARN -DTPMS_V3_UNIT -I"$HERE" -o "$W/test_v3_unit" \
    "$HERE/test_v3_unit.c" 2> "$W/cc-unit.txt" || bad "unit build failed"
[ -s "$W/cc-unit.txt" ] && { cat "$W/cc-unit.txt"; bad "unit build had warnings"; }
[ -x "$W/test_v3_unit" ] && { "$W/test_v3_unit" || bad "unit tests failed"; }

# ----------------------------------------------------- integration test
step "integration test (real LD_PRELOAD, real tty, fake chip and box)"
$CC -g -O1 $WARN -o "$W/test_v3" "$HERE/test_v3.c" -lutil -lpthread \
    2> "$W/cc-int.txt" || bad "integration build failed"
[ -s "$W/cc-int.txt" ] && { cat "$W/cc-int.txt"; bad "integration build had warnings"; }
if [ -x "$W/test_v3" ]; then
    rm -f "$W/v3-int.log" "$W/tpms.fifo"
    mkfifo "$W/tpms.fifo" 2>/dev/null
    # keep the fifo drained so the library never finds it full. Both of its
    # streams are redirected, or a background job holding this script's
    # stdout would stop any pipe around it from ever closing.
    ( cat "$W/tpms.fifo" > "$W/fifo-lines.txt" 2>/dev/null < /dev/null ) &
    CATPID=$!
    sleep 1
    TPMS_V3_SO="$W/libtpms-v3-x64.so" TPMS_V3_LOGFILE="$W/v3-int.log" \
        TPMS_FIFO="$W/tpms.fifo" "$W/test_v3" || bad "integration test failed"
    kill $CATPID 2>/dev/null
    wait $CATPID 2>/dev/null
    echo "--- lines written for the daemon:"
    head -n 8 "$W/fifo-lines.txt" 2>/dev/null | sed 's/^/    /'
    grep -q "^F 55aa" "$W/fifo-lines.txt" 2>/dev/null \
        || bad "no frame lines reached the fifo"
    grep -qE "^H (up|connect) " "$W/fifo-lines.txt" 2>/dev/null \
        || bad "no heartbeat lines reached the fifo"
fi

# ------------------------- the real daemon, on the lines the library wrote
step "the real daemon turns those lines into data.json"
if command -v "$LUA" > /dev/null 2>&1; then
    if [ -s "$W/fifo-lines.txt" ]; then
        "$LUA" "$HERE/../daemon/tpmsd.lua" --once "$W/fifo-lines.txt" \
            > "$W/data.json" 2> "$W/lua-err.txt" || bad "tpmsd.lua failed"
        cat "$W/data.json" 2>/dev/null | sed 's/^/    /'
        grep -q '"p":2.3' "$W/data.json" 2>/dev/null \
            || bad "data.json has no 2.3 bar pressure"
        grep -q '"temp":30' "$W/data.json" 2>/dev/null \
            || bad "data.json has no 30 C temperature"
    else
        bad "no fifo lines to feed the daemon"
    fi
else
    echo "$LUA not installed - skipped (apt-get install lua5.1)"
fi

# ---------------------- the daemon reads a FIFO, not only a serial port
step "the daemon accepts a fifo as its source"
if command -v "$LUA" > /dev/null 2>&1; then
    rm -f "$W/d.fifo" "$W/live.json"
    mkfifo "$W/d.fifo" 2>/dev/null
    # no --dir: the daemon takes its log directory from --out
    "$LUA" "$HERE/../daemon/tpmsd.lua" --dev "$W/d.fifo" --out "$W/live.json" \
        --map "$W/none" --cfg "$W/none" > "$W/d.log" 2>&1 < /dev/null &
    DPID=$!
    sleep 1
    # the writer stays attached while we look: when it closes, the daemon
    # correctly reports the source as gone, which is not what we are testing
    ( printf 'H up 10 -58\nF 55AA001117171617\nF 55AA77881E1F1D1E\n'; sleep 4 ) \
        > "$W/d.fifo" 2>/dev/null &
    WPID=$!
    sleep 2
    if [ -f "$W/live.json" ]; then
        cp "$W/live.json" "$W/live-attached.json"
        head -c 300 "$W/live-attached.json" | sed 's/^/    /'; echo
        grep -q '"p":2.3' "$W/live-attached.json" || bad "the fifo-fed daemon lost the pressures"
        grep -q '"temp":30' "$W/live-attached.json" || bad "the fifo-fed daemon lost the temperatures"
        grep -q '"connected":true' "$W/live-attached.json" \
            || bad "the fifo-fed daemon did not report itself connected"
        grep -q '"bridge":"up"' "$W/live-attached.json" \
            || bad "the fifo-fed daemon did not see the heartbeat"
        # the same data as a script beside it, for the car's Opera
        grep -q '^TPMS_FEED({"connected":true' "$W/live.js" 2>/dev/null \
            && grep -q '"p":2.3.*);$' "$W/live.js" \
            || bad "the daemon wrote no live.js (TPMS_FEED) beside live.json"
    else
        bad "the daemon wrote no data.json from a fifo"
    fi
    kill $WPID 2>/dev/null
    wait $WPID 2>/dev/null
    sleep 1
    # and when the writer goes, it must say so rather than show stale data
    grep -q '"connected":false' "$W/live.json" 2>/dev/null \
        || bad "the daemon kept claiming a connection after the writer left"
    kill $DPID 2>/dev/null
    wait $DPID 2>/dev/null
else
    echo "$LUA not installed - skipped"
fi

# ------------------------------------------------------------- car build
if [ "${1:-}" = "--arm" ]; then
    step "car library (ARM, GNU gcc)"
    if command -v "$ARMCC" > /dev/null 2>&1; then
        # The library that runs on the car is built with Ubuntu 20.04's
        # arm-linux-gnueabi-gcc 9.4 (glibc 2.31 headers): main's v3.c rebuilt
        # with it is byte-identical to the shipped one. A GCC 13 build of the
        # same logic coincided with bds freezing in radio init (23 Oct 2026,
        # the watchdog's "no sign of life"), so anything else is refused
        # unless TPMS_ANY_ARMCC=1.
        ARMV=`$ARMCC -dumpversion 2>/dev/null`
        echo "car compiler: `$ARMCC --version 2>/dev/null | head -n 1`"
        case "$ARMV" in
            9|9.*) ;;
            *) [ -n "${TPMS_ANY_ARMCC:-}" ] \
                   || bad "car compiler is GCC $ARMV, not 9 - set ARMCC to Ubuntu 20.04's arm-linux-gnueabi-gcc-9" ;;
        esac
        # 32-bit time and file offsets, as the car's glibc 2.11 has: newer
        # armel toolchains default to 64-bit ones, which that glibc lacks.
        # No loops turned into memcpy/memset calls either, so the library
        # needs no libc symbol the one that ran on the car did not.
        $ARMCC -shared -fPIC -O2 $WARN -s -fno-stack-protector \
            -U_TIME_BITS -U_FILE_OFFSET_BITS -fno-tree-loop-distribute-patterns $ARM_CFLAGS \
            -o "$W/libtpms-v3.so" "$HERE/v3.c" $ARM_LDFLAGS -ldl 2> "$W/cc-arm.txt" \
            || bad "arm build failed"
        [ -s "$W/cc-arm.txt" ] && { cat "$W/cc-arm.txt"; bad "arm build had warnings"; }
        ls -l "$W/libtpms-v3.so" 2>/dev/null

        step "unit tests under qemu-arm (real ARM code, real syscall clock)"
        if command -v qemu-arm > /dev/null 2>&1; then
            $ARMCC -g -O1 -DTPMS_V3_UNIT -I"$HERE" -static \
                -o "$W/test_v3_unit_arm" "$HERE/test_v3_unit.c" \
                2> "$W/cc-unit-arm.txt" || bad "arm unit build failed"
            [ -x "$W/test_v3_unit_arm" ] && \
                { qemu-arm "$W/test_v3_unit_arm" || bad "arm unit tests failed"; }
        else
            echo "qemu-arm not installed - skipped"
        fi

        # The car's loader is glibc 2.11 and refuses anything modern: a
        # zig/lld-linked v1 crashed bds with "unexpected reloc type 0xe4".
        # libtpms-v1.so ran on the car for a whole drive, so it is the
        # reference: v3 must need nothing of the loader that v1 did not.
        step "car-loader compatibility (vs the v1 library that ran on the car)"
        V1="$HERE/../v1/libtpms-v1.so"
        RE=${ARMCC%-gcc}-readelf
        if [ -f "$V1" ] && command -v "$RE" > /dev/null 2>&1; then
            # A packaged readelf may exist but fail to load its own libraries.
            # Never compare two empty outputs and report compatibility.
            if ! "$RE" -h "$V1" > "$W/readelf-v1.txt" 2> "$W/readelf-error.txt" \
                || ! "$RE" -h "$W/libtpms-v3.so" > "$W/readelf-v3.txt" 2>> "$W/readelf-error.txt"; then
                cat "$W/readelf-error.txt"
                bad "readelf could not inspect the car libraries"
            else
            relof() { $RE -r "$1" | awk 'NF>2 && $3 ~ /^R_/ {print $3}' | sort -u; }
            undof() { $RE --dyn-syms -W "$1" | awk '$7=="UND" && $8!=""{print $8}' \
                      | sed 's/@.*//' | sort -u; }
            echo "relocation types: `relof "$W/libtpms-v3.so" | tr '\n' ' '`"
            echo "libc symbols:     `undof "$W/libtpms-v3.so" | tr '\n' ' '`"
            echo "glibc versions:   `$RE -V "$W/libtpms-v3.so" | grep -oE 'GLIBC_[0-9.]+' | sort -u | tr '\n' ' '`"
            relof "$V1" > "$W/r1.txt"; relof "$W/libtpms-v3.so" > "$W/r3.txt"
            undof "$V1" > "$W/u1.txt"; undof "$W/libtpms-v3.so" > "$W/u3.txt"
            $RE -V "$V1" | grep -oE 'GLIBC_[0-9.]+' | sort -u > "$W/g1.txt"
            $RE -V "$W/libtpms-v3.so" | grep -oE 'GLIBC_[0-9.]+' | sort -u > "$W/g3.txt"
            NEWREL=`comm -13 "$W/r1.txt" "$W/r3.txt"`
            NEWSYM=`comm -13 "$W/u1.txt" "$W/u3.txt"`
            NEWVER=`comm -13 "$W/g1.txt" "$W/g3.txt"`
            [ -z "$NEWREL" ] && echo "no relocation type v1 did not already use" \
                             || bad "new relocation types: $NEWREL"
            [ -z "$NEWSYM" ] && echo "no libc symbol v1 did not already need" \
                             || bad "new libc symbols: $NEWSYM"
            [ -z "$NEWVER" ] && echo "no glibc version v1 did not already need" \
                             || bad "new glibc versions: $NEWVER"
            F1=`$RE -h "$V1" | grep Flags`
            F3=`$RE -h "$W/libtpms-v3.so" | grep Flags`
            [ "$F1" = "$F3" ] && echo "same ELF flags as v1:$F3" \
                              || bad "ELF flags differ from v1: $F3 vs $F1"
            fi
        else
            echo "no v1 library or readelf to compare against - skipped"
        fi
    else
        bad "$ARMCC not found"
    fi
fi

echo
if [ "$fails" = 0 ]; then echo "ALL TESTS PASS"; else echo "$fails STEP(S) FAILED"; fi
exit "$fails"
