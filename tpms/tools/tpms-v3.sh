#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
#
# tpms-v3.sh - the whole software-only TPMS chain, on the car.
#
# v1 listened to the Bluetooth chip. v2 spoke to it. v3 finishes the job: it
# scans for the THACO TPMS box, connects to it over Bluetooth LE, switches on
# its notifications, asks it to start streaming, and turns the frames into the
# same lines the ESP32 bridge would have sent - so the daemon and the tyre
# pressure screen that already exist can read them unchanged.
#
# It stays a transparent multiplexer: bds keeps its own byte stream exactly,
# and only what belongs to us is taken out of it. See ../v3/v3.c and
# ../v3/README.md.
#
# "on" changes (all reverted by "off"):
#   - /jci/bds/bds            -> a short wrapper (the original is kept as
#                                /jci/bds/bds.real, byte for byte)
#   - /jci/bds/libtpms-v3.so  (the preload, copied from the stick)
# The wrapper only sets LD_PRELOAD and execs the real bds, and it stops
# preloading itself after 5 starts - so even a crashing preload cannot
# bootloop the car.
#
# Usage (at the debug terminal; no _ or | needed):
#   sh /tmp/mnt/sda1/tpms-v3.sh             show status
#   sh /tmp/mnt/sda1/tpms-v3.sh on          the whole chain (recommended)
#   sh /tmp/mnt/sda1/tpms-v3.sh on-scan     stop after looking for the box
#   sh /tmp/mnt/sda1/tpms-v3.sh on-connect  connect, prove it, hang up
#   sh /tmp/mnt/sda1/tpms-v3.sh on-norf     only ask the chip questions
#   sh /tmp/mnt/sda1/tpms-v3.sh on-lecheck  ask, and change nothing at all
#   sh /tmp/mnt/sda1/tpms-v3.sh on-simul    like on-norf, other LE parameter
#   sh /tmp/mnt/sda1/tpms-v3.sh on-vsle     ask the chip for TI LE Enable
#   sh /tmp/mnt/sda1/tpms-v3.sh on-vsleall  the same, then the whole chain
#   sh /tmp/mnt/sda1/tpms-v3.sh on-bts      the BLE service pack, whole chain
#   sh /tmp/mnt/sda1/tpms-v3.sh on-btsask   the BLE service pack, ask only
#   sh /tmp/mnt/sda1/tpms-v3.sh on-btsone   the BLE pack, ONE question: LE host
#   sh /tmp/mnt/sda1/tpms-v3.sh off         collect the log + restore
#   sh /tmp/mnt/sda1/tpms-v3.sh live        watch the tyre data (after "on")
#
# The cautious modes exist so a trip can be narrowed down without a rebuild:
# "on-norf" never uses the radio at all, "on-scan" only listens, and
# "on-connect" proves a link can be held next to the phone without touching
# the box's data.
#
# Trip 6 (4 Oct) found the chip refusing every LE command with 0x0C, because
# bds never switches LE on for the host - it has no LE of its own. From this
# version the library switches it on itself (one HCI command, undone by the
# reset bds sends on every start). "on-lecheck" is the mode that does NOT:
# it reads the chip's answer and stops, changing nothing.
#
# Trips 8 and 11 then found the chip refusing Write LE Host Support itself,
# with both legal parameter values - because Mazda's service pack carries no
# BLE firmware. TI's own generic pack for the same ROM does. The "on-bts"
# modes stage the spliced script (tools/bts-splice.py) on /data_persist and
# let the library hand it to bds in place of /jci/bds/TI128x_INIT.bts.
# Nothing is written to the chip's flash - a .bts is a RAM patch, downloaded
# again after every reset - and nothing extra is written to the read-only
# rootfs either. "on-btsask" only asks the chip whether the bit moved;
# "on-bts" carries straight on to the tyre data if it did.
#
# If Bluetooth does NOT come up after the test boot: open the terminal,
# run "... off", power cycle - the car is then fully stock again.
#
# Written for BusyBox ash.

VERSION=22
HERE=`dirname "$0"`
BDS=/jci/bds/bds
REAL=/jci/bds/bds.real
SO_SRC="$HERE/libtpms-v3.so"
SO_DST=/jci/bds/libtpms-v3.so
# The library logs to /data_persist so the evidence survives the power
# cycle the trip ends with - trip 5 wedged bds and /tmp was wiped before
# the report could say what the library had done.
# Trip 14b (10 Oct 2026) moved the library's own writes to /tmp: a log write
# to flash from inside bds held one of its threads for 86 s. The wrapper, a
# process of its own, copies /tmp/tpms to /data_persist/tpms every 30 s. So
# the live log is in /tmp, and after a power cycle the saved copy is all
# there is - read the live one when it exists.
LIVE=/tmp/tpms
SAVED=/data_persist/tpms
LOG=$LIVE/v3.log
[ -f "$LOG" ] || [ ! -f "$SAVED/v3.log" ] || LOG="$SAVED/v3.log"
FIFO=/tmp/tpms/tpms.fifo
BACKUP="$HERE/tpms-v3-backup"
CNT=/data_persist/tpms/v3.count
MODE=/data_persist/tpms/v3.mode
# The spliced radio init script: Mazda's own, plus TI's BLE FW block. It is
# staged on /data_persist, NOT in /jci - the library opens it by absolute
# path, so the read-only rootfs keeps taking only the wrapper, bds.real and
# the preload.
BTS_SRC="$HERE/TI128x-INIT-BLE.bts"
BTS_DST=/data_persist/tpms/ble.bts
# Mode "on-hci" does not use the preload at all. It hands the radio to the
# car's own kernel Bluetooth stack for a bounded few seconds before bds
# starts, with TI's own generic service pack - the one that HAS the BLE block
# and whose filename is the one hciattach computes for this chip. See
# tpms/KERNEL-BLUEZ.md. Both are staged on /data_persist; nothing goes to the
# rootfs, and the firmware reaches /lib/firmware as a bind mount a reboot undoes.
HCI_SRC="$HERE/tpms-hci-probe.sh"
HCI_DST=/data_persist/tpms/hci-probe.sh
# The probe gets the SPLICE, not TI's raw pack (9 Oct 2026). TI's pack ends
# with "# HCILL enable" (0xFD0C) and hciattach attaches H4, not the ll line
# discipline - so the chip goes to sleep and stops answering, which is
# exactly how the first run died. The splice carries the BLE block and the
# LE enable but NOT 0xFD0C, because it is built on Mazda's script, and
# Mazda's script is the one bds drives successfully every single boot.
FW_SRC="$HERE/TI128x-INIT-BLE.bts"
FW_DST=/data_persist/tpms/ble-fw.bts
HCI_LOG=/data_persist/tpms/hci.log
# How long the car's error log was when the trip was armed. Trip 6's report
# printed 25 lines of trip 5's crashes: the car's clock restarts at 1970 on
# every boot, so they read exactly like the trip just run. Only lines added
# after this mark belong to the trip.
ERRM=/data_persist/tpms/v3.errmark

# the dry run points this at a stub: a BusyBox shell runs its own ps
# applet whatever PATH says. Nothing on the car sets it.
PS=${TPMS_PS:-ps}

say() { echo "$*"; }
# The latest tyre frames of a log, decoded as decoder.py does, on one line:
# " FL 2.3 FR 2.4 RL 2.3 RR 2.4 bar, 30 31 29 30 C"; -- = no reading (FF
# pressure, 0 temperature). A frame line is "<ts> N 55 aa t1 t2 b1 b2 b3 b4 ck".
tyres_now() {
    PL=`grep "^[0-9.]* N 55 aa [0-9a-f][0-9a-f] 11 " "$1" 2>/dev/null | tail -n 1`
    TL=`grep "^[0-9.]* N 55 aa 77 88 " "$1" 2>/dev/null | tail -n 1`
    [ -n "$PL$TL" ] || return 1
    P=" -- -- -- --"
    T=" -- -- -- --"
    if [ -n "$PL" ]; then
        set -- $PL
        P=
        for H in $7 $8 $9 ${10}; do
            if [ "$H" = ff ]; then P="$P --"
            else D=`printf '%d' 0x$H`; P="$P `expr $D / 10`.`expr $D % 10`"; fi
        done
    fi
    if [ -n "$TL" ]; then
        set -- $TL
        T=
        for H in $7 $8 $9 ${10}; do
            D=`printf '%d' 0x$H`
            [ "$D" = 0 ] && D=--
            T="$T $D"
        done
    fi
    set -- $P
    echo " FL $1 FR $2 RL $3 RR $4 bar,$T C"
}
die() { echo "!! $*" >&2; exit 1; }
# every car error-log line written since arming (text files only matter;
# the caller filters). Nothing without a mark.
new_errs() {
    [ -f "$ERRM" ] || return 0
    for F in `find /data_persist/log/error_logs/ -type f 2>/dev/null`; do
        M=`awk -v f="$F" '$1==f{print $2}' "$ERRM" 2>/dev/null | head -n 1`
        case "$M" in ''|*[!0-9]*) M=0 ;; esac
        T=`wc -l < "$F" 2>/dev/null`
        case "$T" in ''|*[!0-9]*) T=0 ;; esac
        [ "$T" -lt "$M" ] && M=0        # shorter than before: rotated
        [ "$T" -le "$M" ] && continue
        sed -n "`expr $M + 1`,\$p" "$F" 2>/dev/null
    done
}
# alive lines after the last RESULT or ABORT of the log
after_alive() {
    awk '/TPMS V3 RESULT|# ABORT/ { f = 1; c = 0; next } f && /# alive/ { c++ } END { print c + 0 }' "$1" 2>/dev/null
}

usb_writable() {
    touch "$1/.tpms-write-test" 2>/dev/null && { rm -f "$1/.tpms-write-test"; return 0; }
    mount -o remount,rw "$1" 2>/dev/null || return 1
    touch "$1/.tpms-write-test" 2>/dev/null && { rm -f "$1/.tpms-write-test"; return 0; }
    return 1
}
usb_writable "$HERE" || die "$HERE is not writable"

CR=`printf '\r'`
if grep -q "$CR" "$0" 2>/dev/null; then
    die "Windows line endings in this script - re-copy it"
fi

root_writable() {
    touch /jci/bds/.tpms-write-test 2>/dev/null && { rm -f /jci/bds/.tpms-write-test; return 0; }
    rw 2>/dev/null
    mount -o remount,rw / 2>/dev/null
    touch /jci/bds/.tpms-write-test 2>/dev/null && { rm -f /jci/bds/.tpms-write-test; return 0; }
    return 1
}
make_root_ro() {
    ro 2>/dev/null || mount -o remount,ro / 2>/dev/null
    return 0
}

abort_on() {
    rm -f "$SO_DST" "$SO_DST".new "$REAL" "$BDS".new 2>/dev/null
    rm -f "$CNT" "$MODE" "$ERRM" "$BTS_DST" "$BTS_DST".new /tmp/tpms/v3.when /data_persist/tpms/v3.when 2>/dev/null
    rm -f "$HCI_DST" "$HCI_DST".new "$FW_DST" "$FW_DST".new /data_persist/tpms/hci.done 2>/dev/null
    make_root_ro
    if [ -e "$SO_DST" ] || [ -e "$REAL" ]; then
        die "$1 - could not fully clean up; stick backup kept, run: sh $0 off"
    fi
    rm -rf "$BACKUP"
    die "$1"
}

cmd=`echo "$1" | tr -d '\r'`

# The add-on installed for good (tpms-install.sh --sw) uses the same
# library, so this check reads its log too. But its bds.real and its
# library are the install's, not a trip's: "off" here would take half of
# it away, and "on" would wrap its wrapper. Those belong to tpms-rollback.sh.
PROD=
grep -q "TPMS bds wrapper, production" "$BDS" 2>/dev/null && PROD=1
# the install's keeper saves its copies under log/
[ -n "$PROD" ] && [ ! -f "$LIVE/v3.log" ] && [ -f "$SAVED/log/v3.log" ] && LOG="$SAVED/log/v3.log"

# ------------------------------------------------------------ status
if [ -z "$cmd" ] || [ "$cmd" = "help" ] || [ "$cmd" = "-h" ] || [ "$cmd" = "--help" ]; then
    say "tpms-v3.sh v$VERSION (scan, connect, read the TPMS box)"
    if [ -n "$PROD" ]; then
        say "  state : INSTALLED for good - undo: sh $HERE/tpms-rollback.sh"
        [ -f /tmp/tpms/bds-off ] && say "  OFF   : this boot only (`head -n 1 /tmp/tpms/bds-off`) - the next boot tries again"
        [ -f /data_persist/tpms/bds-off ] && say "  OFF   : `head -n 1 /data_persist/tpms/bds-off` - bds runs stock until it is removed"
    elif [ -f "$BACKUP/bds" ]; then
        if [ -f "$MODE" ]; then
            say "  state : ARMED (`cat "$MODE"`) - run: sh $0 off after the drive"
        else
            say "  state : ARMED - run: sh $0 off after the drive"
        fi
    elif [ -x "$REAL" ]; then
        say "  state : leftover bds.real present - run: sh $0 off to clean up"
    else
        say "  state : stock"
    fi
    [ -f "$CNT" ] && say "  starts: `cat "$CNT"` of 5 used"
    # The check to run in the car a minute after the restart, so a missed
    # power-down is found on the spot instead of at home (9 Oct 2026 lost a
    # whole session to that). Plain "bds" means it was never restarted.
    if [ -f "$BACKUP/bds" ] || [ -n "$PROD" ]; then
        if $PS 2>/dev/null | grep -q "[b]ds.real"; then
            say "  bds   : running as bds.real - the wrapper ran this boot, good"
        elif $PS 2>/dev/null | grep -q "[/]jci/bds/bds -interface"; then
            say "  bds   : NOT RESTARTED since arming - the library is not running."
            say "          Ignition off, OPEN THE DOOR, screen fully dark, 30 s,"
            say "          start again, then run this check once more."
        else
            say "  bds   : not running right now"
        fi
    fi
    [ -f "$LOG" ] && say "  log   : $LOG (`wc -c < "$LOG"` bytes this trip)"
    if [ -f "$LOG" ]; then
        grep -E "# (bts swap: bds is reading|bts swap FAILED|service pack writes|first refusal|that is (the spliced|Mazda's))" "$LOG" 2>/dev/null | head -n 6 | sed 's/^[0-9.]* # /  pack  : /'
        grep -E "# (Write LE Host Support ACCEPTED|0x11 on Write LE Host Support|\.\.\.and it was refused)" "$LOG" 2>/dev/null | head -n 3 | sed 's/^[0-9.]* # /  LE    : /'
        grep -E "# (init reply fd5b|HARDWARE ERROR)" "$LOG" 2>/dev/null | head -n 3 | sed 's/^[0-9.]* # /  init  : /'
        for P in $LIVE/v3.pulse $SAVED/v3.pulse; do
            [ -f "$P" ] && say "  pulse : `head -n 1 "$P" | tr -s ' '`" && break
        done
        [ "$LOG" = "$SAVED/v3.log" ] && say "  (this is the copy saved before a power cycle; the last 30 s may be missing)"
        say "  box   : `grep -c "D MATCH" "$LOG" 2>/dev/null` sightings"
        if grep -q "stay connected for good (frames logged on change): 1" "$LOG" 2>/dev/null; then
            say "  frames: `grep -c "^[0-9.]* N " "$LOG" 2>/dev/null` changes of value (the run stays on until off)"
            LK=`grep -E "# (connected, handle|the link to the box is down|looking for the box again)" "$LOG" 2>/dev/null | tail -n 1 | sed 's/^[0-9.]* # //'`
            [ -n "$LK" ] && say "  link  : $LK (looked again `grep -c "looking for the box again" "$LOG" 2>/dev/null` times)"
        else
            say "  frames: `grep -c "^[0-9.]* N " "$LOG" 2>/dev/null` from the box"
        fi
        # trip 14b: the values are what a trip is for, so the check shows them
        TN=`tyres_now "$LOG"` && say "  tyres :$TN"
        grep -E "TPMS V3 RESULT" "$LOG" 2>/dev/null | tail -n 1 | sed 's/^[0-9.]* /  result: /'
        # trip 14: an ABORT has no RESULT line, and its reason scrolled off
        # the screen under the mode list. Say it here, with the status.
        grep -E "# reply status not zero" "$LOG" 2>/dev/null | tail -n 1 | sed 's/^[0-9.]* # /  status: /'
        grep -E "# ABORT" "$LOG" 2>/dev/null | tail -n 1 | sed 's/^[0-9.]* # /  abort : /'
        # trip 13: the answer came, and bds stopped reading the radio at that
        # moment. The library goes on writing a line every 10 s only while
        # bds keeps calling into it, so this number must keep climbing.
        if grep -qE "TPMS V3 RESULT|# ABORT" "$LOG" 2>/dev/null; then
            say "  after : `after_alive "$LOG"` alive lines since the run ended (must keep climbing, 1 per 10 s)"
        fi
        # the same evidence at one glance: the log's clock is the uptime clock
        LA=`grep "# alive" "$LOG" 2>/dev/null | tail -n 1 | cut -d' ' -f1`
        UP=`cut -d' ' -f1 /proc/uptime 2>/dev/null`
        [ -n "$LA" ] && say "  alive : `grep -c "# alive" "$LOG" 2>/dev/null` lines, the last at $LA s, now $UP s (under 15 s apart = bds reading)"
        # trip 14b: bds sat 86 s in radio init and the service manager said so
        # in its error log - seen only at home. Say it here.
        if [ -f "$ERRM" ]; then
            EB=`new_errs | grep -E '^[[:print:][:blank:]]*$' | grep -ci "bds"`
            ET=`new_errs | grep -E '^[[:print:][:blank:]]*$' | grep -ci "Service bds.*not started during timeout"`
            say "  errors: $EB bds lines in the car's error log since arming, $ET start timeouts (0 is good)"
        fi
    fi
    say ""
    # trip 14: this list pushed the check's own lines off the 480-line
    # screen, and the car keyboard cannot scroll. The check stays short.
    if [ -z "$cmd" ]; then
        say "more: sh $0 log (the log's last lines), sh $0 help (all modes)"
        exit 0
    fi
    say "on         = the whole chain: ask, look, connect, read"
    say "on-scan    = stop after looking for the box"
    say "on-connect = connect and hang up again, without reading"
    say "on-norf    = only ask the chip questions (no radio at all)"
    say "on-lecheck = ask about LE and change nothing on the chip"
    say "on-simul   = like on-norf, with the other LE parameter value"
    say "on-vsle    = ask the chip for TI LE Enable (changes no files)"
    say "on-vsleall = the same, then go all the way to the tyre data"
    say "on-bts     = load the BLE service pack, then the whole chain"
    say "on-btsask  = load the BLE service pack, ask the chip, stop"
    say "on-btsone  = the BLE pack, then ONLY Write LE Host Support, stop"
    say "on-hci     = the kernel's own stack: hciattach + TI's pack, no preload"
    say "on-hcibase = the same, with the car's own pack - does hciattach work at all"
    say "off        = save the log to the stick and restore bds"
    say "live       = show the tyre data as it arrives"
    say "log        = show the last lines of the log"
    exit 0
fi

# ------------------------------------------------------------ log
# The car keyboard cannot type "_" or "]", so the log's own path is out of
# reach by hand (trip 14). This prints its tail, nothing else.
if [ "$cmd" = "log" ]; then
    [ -f "$LOG" ] || die "no $LOG yet - is a trip armed and the car restarted?"
    N=`echo "$2" | tr -cd '0-9'`
    [ -n "$N" ] || N=12
    tail -n "$N" "$LOG"
    exit 0
fi

# ------------------------------------------------------------ live
if [ "$cmd" = "live" ]; then
    [ -f "$LOG" ] || die "no $LOG yet - is a trip armed and the car restarted?"
    say "Tyre data from the box (Ctrl+C does not work here; just close the menu)."
    say "Each line: 55 AA then the four tyres, FL FR RL RR."
    say ""
    grep -E "^[0-9.]* N |D MATCH|TPMS V3 RESULT|# connected" "$LOG" 2>/dev/null | tail -n 25
    say ""
    say "Run it again to see newer lines."
    exit 0
fi

# ------------------------------------------------------------ on
case "$cmd" in
on|on-scan|on-connect|on-norf|on-lecheck|on-simul|on-bts|on-btsask|on-btsone|on-vsle|on-vsleall|on-hci|on-hcibase)
    [ -n "$PROD" ] && die "the TPMS add-on is installed for good - no trial on top of it. Undo it first: sh $HERE/tpms-rollback.sh"
    [ -f "$SO_SRC" ] || die "libtpms-v3.so missing next to this script"
    [ -x "$BDS" ] || die "$BDS not found"
    [ -f "$BACKUP/bds" ] && die "a backup already exists - run first: sh $0 off"
    [ -x "$REAL" ] && die "$REAL already exists - run first: sh $0 off"
    for OLD in v1 v2; do
        [ -d "$HERE/tpms-$OLD-backup" ] && die "a $OLD trip is still armed - run first: sh $HERE/tpms-$OLD.sh off"
        [ -f "/jci/bds/libtpms-$OLD.so" ] && die "the $OLD preload is still installed - run first: sh $HERE/tpms-$OLD.sh off"
    done

    case "$cmd" in
        on)         STOP=all ;;
        on-scan)    STOP=scan ;;
        on-connect) STOP=connect ;;
        on-norf)    STOP=query ;;
        on-lecheck) STOP=lecheck ;;
        on-simul)   STOP=simul ;;
        on-vsle)    STOP=vsle ;;
        on-vsleall) STOP=vsleall ;;
        on-bts)     STOP=bts ;;
        on-btsask)  STOP=btsask ;;
        on-btsone)  STOP=btsone ;;
        on-hci)     STOP=hci ;;
        on-hcibase) STOP=hcibase ;;
    esac

    # The spliced service pack has to be there and has to be a BTS script
    # before anything is touched: an armed bts trip with no file would load
    # Mazda's own pack, get 0x11 again and waste the drive.
    case "$STOP" in bts|btsask|btsone)
        [ -f "$BTS_SRC" ] || die "TI128x-INIT-BLE.bts missing next to this script - build it with tools/bts-splice.py"
        [ "`head -c 4 "$BTS_SRC" 2>/dev/null`" = "BTSB" ] || die "TI128x-INIT-BLE.bts is not a BTS script"
        [ "`wc -c < "$BTS_SRC"`" -gt 40000 ] || die "TI128x-INIT-BLE.bts looks too small to be the spliced pack"
        ;;
    esac
    # Same rule for the kernel-stack trip. Without TI's own pack hciattach
    # would load the car's TI_P6_15.42, which has no BLE block, and the trip
    # would answer a question we already know the answer to.
    case "$STOP" in hci|hcibase)
        [ -f "$HCI_SRC" ] || die "tpms-hci-probe.sh missing next to this script"
        ;;
    esac
    case "$STOP" in hci)
        [ -f "$FW_SRC" ] || die "TI128x-INIT-BLE.bts missing next to this script - the spliced pack, Mazda's script plus TI's BLE block"
        [ "`head -c 4 "$FW_SRC" 2>/dev/null`" = "BTSB" ] || die "TI128x-INIT-BLE.bts is not a BTS script"
        [ "`wc -c < "$FW_SRC"`" -gt 50000 ] || die "TI128x-INIT-BLE.bts looks too small - the spliced pack is about 54 kB"
        ;;
    esac

    mkdir -p "$BACKUP" || die "cannot create $BACKUP"
    cp "$BDS" "$BACKUP/bds" || die "backup copy failed"
    cmp -s "$BDS" "$BACKUP/bds" || die "backup does not match"

    root_writable || { rm -rf "$BACKUP"; die "cannot make / writable - nothing changed"; }
    mkdir -p /data_persist/tpms 2>/dev/null
    cp "$SO_SRC" "$SO_DST".new 2>/dev/null || abort_on "cannot copy preload to /jci/bds"
    mv "$SO_DST".new "$SO_DST"
    rm -f "$CNT"
    for F in v3.log v3b.log v3.pulse v3.mute; do rm -f "$LIVE/$F" "$SAVED/$F" "$SAVED/$F.new"; done
    rm -f /tmp/tpms/v3.when /data_persist/tpms/v3.when
    # stage (or clear) the spliced service pack. Copy then verify, so a
    # half-written file can never be the thing bds downloads into the radio.
    rm -f "$BTS_DST" "$BTS_DST".new
    case "$STOP" in bts|btsask|btsone)
        cp "$BTS_SRC" "$BTS_DST".new 2>/dev/null || abort_on "cannot stage the BLE service pack"
        cmp -s "$BTS_SRC" "$BTS_DST".new || { rm -f "$BTS_DST".new; abort_on "staged BLE service pack does not match"; }
        mv "$BTS_DST".new "$BTS_DST" || abort_on "cannot put the BLE service pack in place"
        ;;
    esac
    # stage (or clear) the kernel-stack probe and TI's own pack. Same rule as
    # above: copy, verify, then move into place, so the wrapper can never run
    # half a script or feed the radio half a firmware.
    rm -f "$HCI_DST" "$HCI_DST".new "$FW_DST" "$FW_DST".new
    # Clear the probe's leftovers on EVERY arm, not just the hci ones. On
    # 9 Oct a bts trip reported a probe log from the run before it, RESULT
    # line and all, which read exactly like a fresh verdict - and the verdict
    # it repeated was the false "NO LE" that had already been retracted.
    rm -f "$HCI_LOG" /data_persist/tpms/hci.box /data_persist/tpms/hci.done
    case "$STOP" in hci|hcibase)
        [ -f "$HCI_SRC" ] || abort_on "tpms-hci-probe.sh is not next to this script"
        cp "$HCI_SRC" "$HCI_DST".new 2>/dev/null || abort_on "cannot stage the probe"
        cmp -s "$HCI_SRC" "$HCI_DST".new || { rm -f "$HCI_DST".new; abort_on "staged probe does not match"; }
        mv "$HCI_DST".new "$HCI_DST" || abort_on "cannot put the probe in place"
        chmod 755 "$HCI_DST" 2>/dev/null
        ;;
    esac
    # Only the "hci" run gets TI's pack. "hcibase" deliberately leaves it off,
    # so hciattach loads the car's own TI_P6_15.42 and the run answers the
    # narrower question first: does the kernel path come up on this unit at
    # all? Without that baseline, a failed attach with TI's pack loaded could
    # mean either "the pack is rejected" or "hciattach never works here".
    case "$STOP" in hci)
        [ -f "$FW_SRC" ] || abort_on "TI128x-INIT-BLE.bts is not next to this script"
        cp "$FW_SRC" "$FW_DST".new 2>/dev/null || abort_on "cannot stage the spliced service pack"
        cmp -s "$FW_SRC" "$FW_DST".new || { rm -f "$FW_DST".new; abort_on "staged service pack does not match"; }
        mv "$FW_DST".new "$FW_DST" || abort_on "cannot put the spliced service pack in place"
        ;;
    esac
    # how long each error log is NOW, so "off" can tell this trip's lines
    # from the ones a previous trip left behind
    : > "$ERRM" 2>/dev/null
    for F in `find /data_persist/log/error_logs/ -type f 2>/dev/null`; do
        echo "$F `wc -l < "$F" 2>/dev/null`" >> "$ERRM" 2>/dev/null
    done
    cmp -s "$SO_SRC" "$SO_DST" || abort_on "preload copy does not match"
    echo "$STOP" > "$MODE" 2>/dev/null || abort_on "cannot write the mode marker"

    cp -p "$BDS" "$REAL" || abort_on "cannot copy bds"
    cmp -s "$BDS" "$REAL" || abort_on "bds.real does not match"

    # bds is running, so its own file cannot be opened for writing
    # (ETXTBSY): write the wrapper next to it and rename it over bds.
    rm -f "$BDS.new"
    cat > "$BDS.new" <<'WRAPPER'
#!/bin/sh
# tpms-v3 trial wrapper. Self-disables: it counts its own starts in
# /data_persist/tpms/v3.count and after 5 starts (or if the counter cannot
# be written) it runs bds WITHOUT the preload - so even if the preload made
# bds crash, the service manager's retries reach a clean start within
# seconds and the board can never reset-loop.
CNT=/data_persist/tpms/v3.count
# Only compare starts from this boot. Uptime repeats after a power cycle;
# a timestamp on flash made the next drive look like a rapid bds restart.
TS=/tmp/tpms/v3.when
# the library's log lives in /tmp (RAM) since trip 14b; this wrapper's notes
# go in the same file, and the keeper below saves it all to flash
LOG=/tmp/tpms/v3.log
mkdir -p /data_persist/tpms /tmp/tpms 2>/dev/null
N=`cat "$CNT" 2>/dev/null`
case "$N" in ''|*[!0-9]*) N=0 ;; esac
# Restarting fast means bds is crashing or timing out, not working: the
# service manager gave us 45 s five times over on trip 5 before the count
# ran out, five minutes with no Bluetooth. A third start less than 90 s
# after the one before it says that is happening again, so stop preloading
# now rather than at five. One quick restart on its own is left alone: the
# stack being reset is a normal thing and must not cost a trip.
# seconds since boot; TPMS_NOW is the dry run's clock, unset on the car
U=${TPMS_NOW:-`cut -d. -f1 /proc/uptime 2>/dev/null`}
W=`cat "$TS" 2>/dev/null`
case "$U" in ''|*[!0-9]*) U= ;; esac
case "$W" in ''|*[!0-9]*) W= ;; esac
if [ "$N" -ge 2 ] && [ -n "$U" ] && [ -n "$W" ] && [ "$U" -ge "$W" ] && [ `expr $U - $W` -lt 90 ]; then
    echo 99 > "$CNT" 2>/dev/null
    echo "# wrapper: restarted `expr $U - $W` s after the last try - preload off" >> "$LOG" 2>/dev/null
    N=99
fi
[ -n "$U" ] && echo "$U" > "$TS" 2>/dev/null
# /tmp/tpms must exist BEFORE LD_PRELOAD is exported: helper commands
# started after that inherit the preload (trip 3: the loader check's own
# mkdir died with a broken library and its redirect failed).
mkdir -p /tmp/tpms 2>/dev/null
N=`expr $N + 1`
if echo "$N" > "$CNT" 2>/dev/null && [ "$N" -le 5 ]; then
    M=`cat /data_persist/tpms/v3.mode 2>/dev/null`
    case "$M" in
        query|scan|connect|all) TPMS_V3_STOP="$M"; export TPMS_V3_STOP ;;
        # the read-only look at the chip: ask about LE, change nothing
        lecheck) TPMS_V3_STOP=query; TPMS_V3_LEHOST=0
                 export TPMS_V3_STOP TPMS_V3_LEHOST ;;
        # trip 8 got 0x11 for Write LE Host Support with the second parameter
        # at 0; this is the same run with it at 1, which is one byte different
        # The question worth a trip, asked first and on its own: one command,
        # one reply, stand down - the shape that worked perfectly on trip 8.
        # Everything AFTER a first exchange is what keeps stopping, and the
        # pulse file is there to say why.
        simul)   TPMS_V3_STOP=query; TPMS_V3_LESIMUL=1; TPMS_V3_LEFIRST=1
                 export TPMS_V3_STOP TPMS_V3_LESIMUL TPMS_V3_LEFIRST ;;
        # Mazda's service pack has no BLE firmware in it, which is the whole
        # reason Write LE Host Support comes back 0x11. These two hand bds the
        # spliced pack instead - TI's own BLE block, same ROM - and the
        # library falls back to Mazda's file if ours will not open, so a
        # missing splice leaves the radio stock rather than broken.
        # The cheapest question in the whole route: does this ROM know
        # the vendor command TI's BLE add-on opens with? No file on the car
        # changes - the stock service pack is used - and a refusal just
        # aborts us, the way every other refused command has.
        vsle)    TPMS_V3_STOP=query; TPMS_V3_VSLE=1
                 export TPMS_V3_STOP TPMS_V3_VSLE ;;
        # If the vendor command works post-init and LE then comes up, the
        # library alone is the whole solution - no service pack swapped, no
        # file on the car changed at all. This mode does not stop to ask.
        vsleall) TPMS_V3_STOP=all; TPMS_V3_VSLE=1
                 export TPMS_V3_STOP TPMS_V3_VSLE ;;
        # 11 Oct: a 3-minute read right after boot ends before the car
        # has rolled, and parked sensors barely transmit - every value was
        # "--". So the trip now runs exactly what the install will: stay
        # connected for good (look again after a drop, log on change).
        bts)     TPMS_V3_STOP=all; TPMS_V3_BTS=/data_persist/tpms/ble.bts
                 TPMS_V3_RUNMS=0; TPMS_V3_ROUNDS=0
                 export TPMS_V3_STOP TPMS_V3_BTS TPMS_V3_RUNMS TPMS_V3_ROUNDS ;;
        btsask)  TPMS_V3_STOP=query; TPMS_V3_BTS=/data_persist/tpms/ble.bts
                 export TPMS_V3_STOP TPMS_V3_BTS ;;
        # 10 Oct: the pack loaded (188 of 188) and then the run froze after
        # its first exchange, as trips 7, 9 and 10 did. Trips 8 and 11 asked
        # one thing and stood down, and ran clean. So: the pack, then the one
        # question that decides the route, asked first and alone.
        btsone)  TPMS_V3_STOP=query; TPMS_V3_BTS=/data_persist/tpms/ble.bts
                 TPMS_V3_LEFIRST=1; TPMS_V3_ONESHOT=1
                 export TPMS_V3_STOP TPMS_V3_BTS TPMS_V3_LEFIRST TPMS_V3_ONESHOT ;;
        # Not our library at all. The kernel's own stack takes the radio for a
        # bounded few seconds and gives it back, then bds starts as usual. The
        # probe always returns; the exec below happens whatever it found.
        # First start only - a retry means something went wrong on the start
        # before it, and then bds must simply have the radio.
        hci|hcibase) [ "$N" -eq 1 ] && [ -r /data_persist/tpms/hci-probe.sh ] &&                      /bin/sh /data_persist/tpms/hci-probe.sh >> "$LOG" 2>&1
                 NOPRELOAD=1 ;;
    esac
    # No preload in that mode, so no watchdog either: there is nothing of ours
    # left inside bds to watch.
    if [ -n "$NOPRELOAD" ]; then
        exec /jci/bds/bds.real "$@"
    fi
    # Watchdog for a bds that HANGS instead of crashing: the count above
    # never moves in that case, so the radio would stay dead for the whole
    # drive. The library writes a "# alive" line every 10 s for as long as
    # it has work left, so a log that stops growing while there is no
    # RESULT and no ABORT means our code is wedged. An ABORT is our own
    # safe shutdown - we are back to plain pass-through and have nothing left
    # to log - so it stands the watchdog down rather than tripping it. Then:
    # take the preload away and let
    # the service manager bring up a stock bds. Started here, BEFORE the
    # export, so the subshell does not inherit the preload; it acts at most
    # once, and only while the counter still says this start is ours.
    # Trip 7 is why these are shorter than they were. The watchdog fired for
    # real and was right to, but 150+60 s meant bds spent nearly two and a
    # half minutes out of action first. The library writes a line every 10 s
    # while it has work, and a RESULT or an ABORT stands the watchdog down, so
    # 40 s of a completely static log is already far beyond normal.
    WD1=${TPMS_WD1:-100}
    WD2=${TPMS_WD2:-40}
    # Trip 13 (10 Oct) is why there is a second phase. The run stopped by
    # design at 88 s, the RESULT line stood this watchdog down, and bds's
    # radio reader had in fact stopped at that same moment (the fault is in
    # libtpms-v3's select hook, fixed since): five minutes later the phone
    # came, bds's commands went unanswered, and bds aborted. The library
    # now keeps rewriting its pulse file after the run is over, but only
    # while bds keeps calling into it - so after a RESULT or an ABORT, a
    # pulse that stops changing for WD3 s means bds stopped reading the
    # radio, and we take the preload away exactly as for a wedged run.
    WD3=${TPMS_WD3:-40}
    # BOTH logs: the library moves to a second file if the first stops taking
    # writes, and watching only the dead half is how trip 9 got a healthy bds
    # killed while it was still working. The live ones, in /tmp: the copies
    # on flash are up to 30 s old.
    ( L1=/tmp/tpms/v3.log
      L2=/tmp/tpms/v3b.log
      P1=/tmp/tpms/v3.pulse
      P2=/tmp/tpms/v3.pulse
      give_up() {
          C=`cat "$CNT" 2>/dev/null`
          [ "$C" = "$N" ] || exit 0
          echo 99 > "$CNT" 2>/dev/null
          W=$L1
          [ -f "$W" ] || W=$L2
          echo "# watchdog: $1 - preload disabled" >> "$W" 2>/dev/null
          P=`ps 2>/dev/null | grep bds.real | grep -v grep | awk '{print $1}'`
          [ -n "$P" ] && kill $P 2>/dev/null
          exit 0
      }
      sleep $WD1
      [ -f "$L1" ] || [ -f "$L2" ] || exit 0
      if ! grep -qE "TPMS V3 RESULT|ABORT|FILTER STOPPED" "$L1" "$L2" 2>/dev/null; then
          A=`cat "$L1" "$L2" 2>/dev/null | wc -c`
          sleep $WD2
          if ! grep -qE "TPMS V3 RESULT|ABORT|FILTER STOPPED" "$L1" "$L2" 2>/dev/null; then
              B=`cat "$L1" "$L2" 2>/dev/null | wc -c`
              [ "$A" != "$B" ] && exit 0
              give_up "no sign of life for $WD2 s at $B bytes"
          fi
      fi
      # Phase 2: the run is over; is bds still reading the radio? Stand
      # down for good whenever the answer cannot be read: no pulse file,
      # the filter in pass-through (it stops ticking by design), the uart
      # closed by bds itself, or this start no longer the current one.
      while :; do
          [ -f "$P1" ] || [ -f "$P2" ] || exit 0
          grep -qE "FILTER STOPPED|# uart close" "$L1" "$L2" 2>/dev/null && exit 0
          C=`cat "$CNT" 2>/dev/null`
          [ "$C" = "$N" ] || exit 0
          A=`cat "$P1" "$P2" 2>/dev/null`
          sleep $WD3
          [ -f "$P1" ] || [ -f "$P2" ] || exit 0
          grep -qE "FILTER STOPPED|# uart close" "$L1" "$L2" 2>/dev/null && exit 0
          B=`cat "$P1" "$P2" 2>/dev/null`
          [ "$A" != "$B" ] && continue
          give_up "bds stopped calling in after the run, pulse still for $WD3 s"
      done ) > /dev/null 2>&1 &
    # The keeper. The library writes only to /tmp, so a power cycle would
    # take the trip's evidence with it; this copies it to flash every
    # TPMS_KEEP s. It is a process of its own, so a write to flash that
    # waits on the journal waits here and never inside bds. It runs while
    # this start is the current one (or the watchdog's 99), copies once more
    # when that changes or when this start's bds is gone, and stops when
    # "off" takes the counter away. $$ is this shell, which becomes bds.
    KEEP=${TPMS_KEEP:-30}
    ME=$$
    ( keep() {
          for F in v3.log v3b.log v3.pulse v3.mute; do
              [ -f /tmp/tpms/$F ] || continue
              cat /tmp/tpms/$F > /data_persist/tpms/$F.new 2>/dev/null &&
                  mv -f /data_persist/tpms/$F.new /data_persist/tpms/$F 2>/dev/null
          done
      }
      while :; do
          sleep $KEEP
          C=`cat "$CNT" 2>/dev/null`
          [ -n "$C" ] || exit 0
          keep
          [ "$C" = "$N" ] || [ "$C" = 99 ] || exit 0
          kill -0 $ME 2>/dev/null || exit 0
      done ) > /dev/null 2>&1 &
    LD_PRELOAD=/jci/bds/libtpms-v3.so
    export LD_PRELOAD
    if [ "$N" -eq 1 ]; then
        # First start only: prove the preload can be loaded, keeping the
        # loader's own error text (normally it goes nowhere). dbus-send is
        # an ordinary dynamic binary that exits at once; the fallback is
        # the dynamic loader itself. Read-only, one small file in /tmp.
        if [ -x /usr/bin/dbus-send ]; then
            LD_PRELOAD=/jci/bds/libtpms-v3.so /usr/bin/dbus-send --usage > /tmp/tpms/ldcheck.txt 2>&1
        elif [ -x /lib/ld-linux.so.3 ]; then
            LD_PRELOAD=/jci/bds/libtpms-v3.so /lib/ld-linux.so.3 --list /jci/bds/bds.real > /tmp/tpms/ldcheck.txt 2>&1
        fi
    fi
fi
exec /jci/bds/bds.real "$@"
WRAPPER
    chmod 755 "$BDS.new" && grep -q "tpms-v3 trial wrapper" "$BDS.new" && mv -f "$BDS.new" "$BDS"
    if ! grep -q "tpms-v3 trial wrapper" "$BDS" 2>/dev/null || [ ! -x "$BDS" ]; then
        rm -f "$BDS.new"
        cmp -s "$BDS" "$BACKUP/bds" || { cp "$BACKUP/bds" "$BDS.new" && chmod 755 "$BDS.new" && mv -f "$BDS.new" "$BDS"; }
        cmp -s "$BDS" "$BACKUP/bds" || { make_root_ro; die "wrapper install failed AND restore failed - bds.real and $BACKUP kept, run: sh $0 off"; }
        rm -f "$SO_DST" "$REAL" "$MODE" "$ERRM" "$BTS_DST" "$HCI_DST" "$FW_DST"
        make_root_ro
        rm -rf "$BACKUP"
        die "wrapper install failed - restored"
    fi
    make_root_ro
    sync
    say "DONE. The v3 wrapper is armed for the next boot (mode: $STOP)."
    case "$STOP" in bts|btsask|btsone)
        say ""
        say "This trip loads the BLE service pack into the radio."
        say "It is a RAM patch: a power cycle always puts the stock one back."
        say "PLEASE DO NOT MAKE A PHONE CALL on this drive - wideband speech"
        say "reuses the same memory, and the test ends the moment it loads."
        ;;
    esac
    say ""
    say "Now:"
    say " 1. Ignition OFF, open and close the driver door,"
    say "    wait until the screen has been fully dark for 30 s."
    if [ "$STOP" = bts ]; then
        say " 2. Start the car and DRIVE OFF: the box is read from about"
        say "    2 minutes after the start until \"off\", and the tyre"
        say "    sensors only send while the wheels turn."
    else
        say " 2. Start the car and wait about 3 minutes without touching it."
    fi
    say " 3. CHECK: your phone connects and wireless CarPlay works,"
    say "    and in the terminal this must say \"running as bds.real\":"
    say "      sh /tmp/mnt/sda1/tpms-v3.sh"
    say "    If it says NOT RESTARTED, power down properly and start again."
    case "$STOP" in
        bts|btsask|btsone) say " 4. Drive 10-15 minutes. Music is fine. NO phone calls." ;;
        *)          say " 4. Drive 10-15 minutes. A phone call and some music are useful." ;;
    esac
    if [ "$STOP" = all ]; then
        say "    To peek at the tyre data during the drive:"
        say "      sh /tmp/mnt/sda1/tpms-v3.sh live"
    fi
    say " 5. Open the terminal and type:"
    say ""
    say "      sh /tmp/mnt/sda1/tpms-v3.sh off"
    say ""
    say "If Bluetooth does NOT come up: just run the off command"
    say "and power cycle - everything is restored to stock."
    exit 0
    ;;
esac

# ------------------------------------------------------------ off
if [ "$cmd" = "off" ]; then
    [ -n "$PROD" ] && die "the TPMS add-on is installed for good - this off is for trials only. Switch it off with: sh $HERE/tpms-rollback.sh --off"
    STAMP=`date +%Y%m%d-%H%M%S 2>/dev/null` || STAMP=unknown-time
    OUT="$HERE/tpms-v3-$STAMP"
    mkdir -p "$OUT" || die "cannot create $OUT"
    LOGF="$OUT/report.txt"
    note() { echo "$*"; echo "$*" >> "$LOGF"; }

    note "tpms-v3 off v$VERSION - `date`"
    note "uptime: `cat /proc/uptime 2>/dev/null`"
    MODEV=`cat "$MODE" 2>/dev/null`
    [ -n "$MODEV" ] && note "mode: $MODEV"
    note "bds processes:"
    $PS 2>/dev/null | grep bds | grep -v grep >> "$LOGF"
    CNTV=`cat "$CNT" 2>/dev/null`
    [ -n "$CNTV" ] && note "wrapper starts used: $CNTV of 5"
    [ "$CNTV" = 99 ] && note "*** the wrapper or the watchdog switched the preload OFF early:"
    [ "$CNTV" = 99 ] && note "    bds was restarting fast, or it stopped showing signs of life."
    [ "$CNTV" = 99 ] && note "    Bluetooth was handed back to a stock bds without waiting."

    if [ -f /tmp/tpms/ldcheck.txt ]; then
        cp /tmp/tpms/ldcheck.txt "$OUT/ldcheck.txt"
        if grep -qiE "error|cannot|undefined symbol|not found|relocat" /tmp/tpms/ldcheck.txt 2>/dev/null; then
            note "loader self-check: THE LOADER COMPLAINED - first lines:"
            head -n 4 /tmp/tpms/ldcheck.txt | sed 's/^/  /' >> "$LOGF"
        else
            note "loader self-check: clean (the library loads on this car)"
        fi
    else
        note "no /tmp/tpms/ldcheck.txt - the wrapper never ran a preloaded start"
    fi
    note "kernel log, bds-related tail:"
    dmesg 2>/dev/null | grep -iE "bds|segfault|ld\.so|preload" | tail -n 20 | sed 's/^/  /' >> "$LOGF"
    # text lines only: the folder also holds binary dumps that can match
    if [ -s "$ERRM" ]; then
        note "car error logs, bds-related, ADDED SINCE THE TRIP WAS ARMED:"
        new_errs | grep -iE "bds|ld\.so|preload" | grep -E '^[[:print:][:blank:]]*$' | tail -n 25 | cut -c1-200 | sed 's/^/  /' >> "$LOGF"
    else
        note "car error logs, bds-related tail - CAUTION, MAY INCLUDE EARLIER"
        note "BOOTS (no mark from arming time; the car's clock restarts at 1970"
        note "every boot, so older crash lines look like this trip's):"
        grep -rhiE "bds|ld\.so|preload" /data_persist/log/error_logs/ 2>/dev/null | grep -E '^[[:print:][:blank:]]*$' | tail -n 25 | cut -c1-200 | sed 's/^/  /' >> "$LOGF"
    fi

    # The kernel-stack probe keeps its own log, because in that mode the
    # library never runs and v3.log stays empty. Its RESULT line is the whole
    # point of the trip, so it goes into the report as well as being copied.
    for H in /data_persist/tpms/hci.log /tmp/tpms-hci.log; do
        [ -f "$H" ] || continue
        cp "$H" "$OUT/hci.log" 2>/dev/null
        note ""
        note "kernel Bluetooth probe ($H, `wc -l < "$H"` lines):"
        grep -E "^(RESULT|!!|hci0|LE states|firmware|fuser)" "$H" 2>/dev/null | sed 's/^/  /' >> "$LOGF"
        break
    done
    [ -f /data_persist/tpms/hci.box ] && note "box seen at: `cat /data_persist/tpms/hci.box`"

    # Both halves, oldest first: the library moves to v3b.log when v3.log
    # stops taking writes, and trip 9's evidence was lost because only the
    # dead half was collected. From /tmp while this boot is still running;
    # after a power cycle, the keeper's copies on flash are all there is.
    RLOG="$OUT/v3.log"
    : > "$RLOG" 2>/dev/null
    FROM=$LIVE
    [ -f "$LIVE/v3.log" ] || [ -f "$LIVE/v3b.log" ] || FROM=$SAVED
    for L in "$FROM/v3.log" "$FROM/v3b.log"; do
        [ -f "$L" ] || continue
        cat "$L" >> "$RLOG" 2>/dev/null
    done
    if [ -s "$RLOG" ]; then
        LOG="$RLOG"
        note ""
        note "log saved: `wc -c < "$LOG"` bytes, `wc -l < "$LOG"` lines"
        if [ "$FROM" = "$SAVED" ]; then
            note "the log came from the copy saved before a power cycle (up to 30 s missing)"
        fi
        if [ -f "$FROM/v3b.log" ]; then
            note "the log is in two halves: it moved to v3b.log part way through"
        fi
        # The pulse file is written straight to disk from the tick, with no part of
    # the logging in the way, so it says whether the library was still running
    # after the log went quiet. The mute marker says the log itself gave up.
    for P in $FROM/v3.pulse; do
        [ -f "$P" ] || continue
        note "pulse ($P):"
        cat "$P" 2>/dev/null | sed 's/^/  /' >> "$LOGF"
        cp "$P" "$OUT/" 2>/dev/null
    done
    if [ -f "$FROM/v3.mute" ]; then
        note "*** the log itself gave up: the library went mute, it did not stop"
        note "    (that is what the mute marker means - compare the pulse above)"
    fi
    note "space left where the log goes:"
        df /data_persist 2>/dev/null | tail -n 1 | sed 's/^/  /' >> "$LOGF"
        df /tmp 2>/dev/null | tail -n 1 | sed 's/^/  /' >> "$LOGF"
        note "library loads, by process (bds.real = a real bds start):"
        grep "^comm " "$LOG" 2>/dev/null | sort | uniq -c | sed 's/^/  /' >> "$LOGF"
        note "bds loads     : `grep -c "^comm bds" "$LOG" 2>/dev/null`"
        note "our commands  : `grep -c "^[0-9.]* Q " "$LOG" 2>/dev/null`"
        note "chip replies  : `grep -c "^[0-9.]* A " "$LOG" 2>/dev/null`"
        note "advertisers   : `grep -c "^[0-9.]* D " "$LOG" 2>/dev/null`"
        note "box sightings : `grep -c "D MATCH" "$LOG" 2>/dev/null`"
        note "frames read   : `grep -c "^[0-9.]* N " "$LOG" 2>/dev/null`"

        note ""
        note "what we asked and what the chip said (first lines):"
        grep -E "^[0-9.]* (Q|A) " "$LOG" 2>/dev/null | head -n 30 | sed 's/^/  /' >> "$LOGF"

        if grep -q "D MATCH" "$LOG" 2>/dev/null; then
            note ""
            note "the TPMS box, as the car's own radio saw it:"
            grep "D MATCH" "$LOG" 2>/dev/null | head -n 10 | sed 's/^/  /' >> "$LOGF"
        fi
        if grep -q "^[0-9.]* N " "$LOG" 2>/dev/null; then
            note ""
            note "tyre data frames (55 AA then FL FR RL RR):"
            grep "^[0-9.]* N " "$LOG" 2>/dev/null | head -n 20 | sed 's/^/  /' >> "$LOGF"
        fi

        note ""
        note "how to read the lines below: in a Command Complete"
        note "  A 04 0e <len> <n> <op> <op> <STATUS> <payload...>"
        note "the 7th byte is the status (00 = accepted). Bytes after it are"
        note "the answer, NOT a status - page 1 reading 01 means Secure Simple"
        note "Pairing, with LE host support clear, and that reply SUCCEEDED."
        note ""
        note "what the chip says about Bluetooth LE:"
        grep -E "# (page 1 of|chip LE command|LE host support|switching the chip|leaving LE host|cannot confirm|0x0[0-9A-F] |0x11 )" "$LOG" 2>/dev/null | head -n 12 | sed 's/^/  /' >> "$LOGF"

        # The BLE service pack. The one thing a bts trip must never come back
        # ambiguous about is whether bds actually read our file - trips 7, 9
        # and 10 were all spent on reports that could not say what happened.
        note ""
        note "TI LE Enable (0xFD5B), the vendor command:"
        grep -E "# (asking the chip for TI|the chip ACCEPTED TI|TI's LE Enable was REFUSED)" "$LOG" 2>/dev/null | head -n 4 | sed 's/^/  /' >> "$LOGF"

        note ""
        note "did the chip ACCEPT the pack? (counted off bds's own stream)"
        # This is the half of the question that is measurable on its own.
        # Every patch write is an HCI_VS_Write_Memory_Block answered with a
        # status, so a spliced boot reporting 188 accepted has proved the
        # radio took the BLE block - whatever LE does afterwards. The count
        # also says which file bds really used: 121 is Mazda's, 188 is ours.
        # bds does not stop on a refused write (it checks only that a reply
        # came), so a refusal shows up as accepted + refused = 188.
        grep -E "# (service pack (writes|count)|first refusal|  with status|that is (the spliced|Mazda's))" "$LOG" 2>/dev/null | head -n 7 | sed 's/^/  /' >> "$LOGF"
        if ! grep -q "# service pack writes" "$LOG" 2>/dev/null; then
            # the pulse carries the same two counters, written outside the log
            PK=`cat "$FROM/v3.pulse" 2>/dev/null | sed -n 's/.*\(pack ok [0-9]* bad [0-9]*\).*/\1/p' | head -n 1`
            if [ -n "$PK" ]; then
                note "  (not in the log - from the pulse file: $PK)"
            else
                note "  (no count - the library saw no patch writes at all)"
            fi
        fi

        note ""
        note "the init script's own vendor replies (opcode, status; 00 = ok):"
        grep -E "# (init reply|HARDWARE ERROR|  ... and the same again)" "$LOG" 2>/dev/null | head -n 48 | sed 's/^/  /' >> "$LOGF"
        grep -q "# init reply fd5b" "$LOG" 2>/dev/null ||             note "  (no reply to the pack's LE Enable 0xFD5B was seen)"

        note ""
        note "the BLE service pack:"
        grep -E "# (bts swap|wbs patch|standing down|Write LE Host Support ACCEPTED|\.\.\.(and|but) )" "$LOG" 2>/dev/null | head -n 10 | sed 's/^/  /' >> "$LOGF"
        if grep -q "# bts swap: bds is reading" "$LOG" 2>/dev/null; then
            note "  -> bds DID read the spliced pack: this trip tested the BLE add-on"
        elif grep -q "# bts swap armed" "$LOG" 2>/dev/null; then
            note "  -> ARMED BUT NEVER USED: bds did not open the path we watch."
            note "     Check patchFile= in /jci/bds/BdsConfiguration.xml against"
            note "     TPMS_V3_PATCH. The BLE add-on was NOT tested this trip."
        fi
        if grep -q "# wbs patch opened" "$LOG" 2>/dev/null; then
            note "  -> wideband speech loaded and took the BLE core's memory."
            note "     A phone call ends this test; try again without one."
        fi

        note ""
        note "how our own traffic went (one 'command written' per command):"
        grep -E "# (bds reads this fd|command written|log moved here)" "$LOG" 2>/dev/null | head -n 20 | sed 's/^/  /' >> "$LOGF"
        note "commands written : `grep -c "# command written" "$LOG" 2>/dev/null`"

        note ""
        note "wrapper and watchdog notes (empty is good):"
        grep -E "^# (wrapper|watchdog):" "$LOG" 2>/dev/null | head -n 6 | sed 's/^/  /' >> "$LOGF"
        note "proof-of-life lines: `grep -c "# alive" "$LOG" 2>/dev/null` (one per 10 s of work)"
        if grep -qE "TPMS V3 RESULT|# ABORT" "$LOG" 2>/dev/null; then
            AFT=`after_alive "$LOG"`
            note "  of them after the run ended: $AFT (bds still calling in = still reading the radio)"
            [ "$AFT" = 0 ] && note "  !! NONE after the run: bds stopped reading the radio (trip 13's fault)"
        fi
        note ""
        note "trouble lines (should be none):"
        grep -E "ABORT|FILTER STOPPED|BROKEN|OUT BUFFER|log full" "$LOG" 2>/dev/null | head -n 20 | sed 's/^/  /' >> "$LOGF"

        note ""
        note "summary counters:"
        sed -n '/--- summary ---/,$p' "$LOG" 2>/dev/null | head -n 24 | sed 's/^/  /' >> "$LOGF"

        # ----------------------------------------------------- verdict
        note ""
        if ! grep -q "^comm bds" "$LOG" 2>/dev/null; then
            note "*** The library never ran inside bds. Nothing was tested. ***"
        elif grep -q "TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack" "$LOG" 2>/dev/null; then
            note "*** YES: with the BLE pack loaded, the chip ACCEPTS LE host ***"
            note "    support. That is the answer trips 8 and 11 could not get."
            note "    The software route is open. Next: the full chain."
        elif grep -q "TPMS V3 RESULT: TYRE DATA READ" "$LOG" 2>/dev/null; then
            note "*** IT WORKS: the car read the tyres from the box itself. ***"
            note "    No extra hardware is needed. Next: make it permanent."
        elif grep -q "TPMS V3 RESULT: connected and set up" "$LOG" 2>/dev/null; then
            note "*** Connected and set up, but the box sent no data. ***"
            note "    Was the THACO phone app connected to the box? It only"
            note "    accepts one connection at a time. Close it and retry."
        elif grep -q "TPMS V3 RESULT: THE BOX WAS SEEN" "$LOG" 2>/dev/null; then
            note "*** The box was seen. Connecting was not part of this trip. ***"
            note "    Next: run a full 'on' trip."
        elif grep -q "TPMS V3 RESULT: scanning finished, the box was not seen" "$LOG" 2>/dev/null; then
            note "*** Scanning worked, but the box was not seen. ***"
            note "    Either the box was quiet (phone app connected to it?) or"
            note "    it needs a longer listen."
        elif grep -q "TPMS V3 RESULT: LE REACHABLE" "$LOG" 2>/dev/null; then
            note "*** The chip answered every LE question (no-radio mode). ***"
            note "    Next: run 'on' so it looks for the box."
        elif grep -q "will not be talked into LE" "$LOG" 2>/dev/null && \
             grep -q "# bts swap: bds is reading" "$LOG" 2>/dev/null; then
            # Not trips 8 and 11 again: this time the radio was handed the
            # BLE block, so the same 0x11 is a new answer and must not be
            # read out as the old one.
            note "*** bds loaded the BLE pack, and the chip STILL refuses LE ***"
            note "    (status 0x11). Read 'did the chip ACCEPT the pack?' above:"
            note "    188 accepted and 0 refused means the block went in and LE"
            note "    stayed off anyway; any refusal means it did not go in."
            note "    This is a NEW answer. Bring the whole folder home."
        elif grep -q "will not be talked into LE" "$LOG" 2>/dev/null && \
             { [ "$MODEV" = bts ] || [ "$MODEV" = btsask ] || [ "$MODEV" = btsone ]; }; then
            note "*** 0x11 again, but bds did NOT read the BLE pack this boot. ***"
            note "    So this run asked the old question again and says nothing"
            note "    about the BLE add-on. 'the BLE service pack' above says"
            note "    why the swap did not happen."
        elif grep -q "will not be talked into LE" "$LOG" 2>/dev/null; then
            note "*** The chip refuses to switch LE on (status 0x11). ***"
            note "    Settled on trips 8 and 11: BOTH legal values of the"
            note "    second parameter were refused the same way, and the"
            note "    chip's own command list claims it supports the command."
            note "    So its ROM advertises LE that the loaded firmware does"
            note "    not have - the service pack on this car carries no BLE"
            note "    add-on. There is no HCI way in. The software-only route"
            note "    is closed; the ESP32 bridge is how to do this."
        elif grep -q "could not be written in time" "$LOG" 2>/dev/null; then
            note "*** The chip would not take a command from us. ***"
            note "    The uart refused to accept the bytes within 100 ms, so we"
            note "    gave up rather than hold bds inside our hook waiting."
            note "    Harmless to the car, but it means the chip was busy or"
            note "    its flow control was holding us off."
        elif grep -q "log moved here" "$LOG" 2>/dev/null; then
            note "*** The log had to move to /tmp part way through. ***"
            note "    The persistent log stopped taking writes. Both halves are"
            note "    in this folder; read them in timestamp order."
        elif grep -q "would not switch LE host support on" "$LOG" 2>/dev/null; then
            note "*** The chip would not switch LE on for the host. ***"
            note "    So no LE is possible from inside bds. The 'chip LE"
            note "    command bits' line above says whether the firmware has"
            note "    the LE commands at all - all zeroes means it does not,"
            note "    and the software-only route ends here."
        elif grep -q "0x0C on an LE command with LE host support ON" "$LOG" 2>/dev/null; then
            note "*** LE is ON, and the chip refused one LE command anyway ***"
            note "    (0x0C, disallowed in the state it was in). Not the host"
            note "    bit: 'what we asked' above names the command. Bring the"
            note "    whole folder home."
        elif grep -q "0x0C on an LE command means" "$LOG" 2>/dev/null; then
            note "*** The chip refuses LE while LE is switched off for the ***"
            note "    host. Expected in on-lecheck, which changes nothing."
            note "    Next: run on-norf, which switches it on and asks again."
        elif grep -q "ABORT" "$LOG" 2>/dev/null; then
            note "*** Stopped early on purpose. The reason is above (ABORT). ***"
            note "    bds was left alone from that moment on."
        else
            note "*** The library ran but never got to speak. ***"
            note "    Most likely the uart was never quiet enough, or the drive"
            note "    was too short. The log's timestamps say which."
        fi
    else
        note "no $LOG - the library never ran at all"
        # Name the usual cause instead of hinting at it. If bds is running as
        # plain "bds" rather than "bds.real", the wrapper was not in place
        # when it started, and the overwhelmingly likely reason is that the
        # car was never actually powered down between arming and this "off".
        # 9 Oct 2026 lost a whole session to exactly that.
        if $PS 2>/dev/null | grep -q "[/]jci/bds/bds -interface"; then
            note "  bds is running as /jci/bds/bds, NOT bds.real - so the wrapper"
            note "  was not in place when bds started. The car was almost certainly"
            note "  not powered down after arming. Ignition off, OPEN THE DOOR,"
            note "  wait 30 s in the dark, then restart - the head unit stays awake"
            note "  for a while on ignition alone, and that is not enough."
        elif [ -f "$BACKUP/bds" ]; then
            note "  (was the wrapper armed before this boot? see the steps card)"
        fi
    fi
    # the copy in $OUT is the record from here on, so leave the car clean.
    # Named explicitly: $LOG now points at the collected copy, not the car's.
    for F in v3.log v3b.log v3.pulse v3.mute; do rm -f "$LIVE/$F" "$SAVED/$F" "$SAVED/$F.new"; done

    put_back() {
        cmp -s "$1" "$BDS" && return 0
        rm -f "$BDS.new"
        cp "$1" "$BDS.new" && chmod 755 "$BDS.new" && mv -f "$BDS.new" "$BDS"
    }
    if [ -f "$BACKUP/bds" ]; then
        root_writable || die "cannot make / writable - bds NOT restored, run this again"
        put_back "$BACKUP/bds" || { make_root_ro; die "restore copy failed - backup kept, run: sh $0 off"; }
        cmp -s "$BDS" "$BACKUP/bds" || { make_root_ro; die "restore does not match - backup kept, run: sh $0 off"; }
        rm -f "$REAL" "$SO_DST" "$CNT" "$MODE" "$ERRM" "$BTS_DST" /tmp/tpms/v3.when /data_persist/tpms/v3.when
        rm -f "$HCI_DST" "$FW_DST" /data_persist/tpms/hci.done
        make_root_ro
        note "bds restored to stock (wrapper and preload removed)"
    elif [ -x "$REAL" ]; then
        root_writable || die "cannot make / writable - bds NOT restored, run this again"
        put_back "$REAL" || { make_root_ro; die "restore copy failed - bds.real kept, run: sh $0 off"; }
        cmp -s "$BDS" "$REAL" || { make_root_ro; die "restore does not match - bds.real kept, run: sh $0 off"; }
        rm -f "$REAL" "$SO_DST" "$CNT" "$MODE" "$ERRM" "$BTS_DST" /tmp/tpms/v3.when /data_persist/tpms/v3.when
        rm -f "$HCI_DST" "$FW_DST" /data_persist/tpms/hci.done
        make_root_ro
        note "bds restored from bds.real (no backup folder was found)"
    else
        note "nothing to restore (bds was already stock)"
    fi
    rm -rf "$BACKUP"
    rm -f "$FIFO"
    sync
    note ""
    note "DONE. Results in $OUT"
    note "Power cycle when convenient - the next boot is fully stock."
    say ""
    say "DONE. Results in $OUT"
    say "Take the stick to the PC and read the tpms-v3-* folder."
    exit 0
fi

die "unknown option: $1 (use: on, on-scan, on-connect, on-norf, on-lecheck, on-simul, on-vsle, on-vsleall, on-bts, on-btsask, on-btsone, on-hci, on-hcibase, off or live)"
