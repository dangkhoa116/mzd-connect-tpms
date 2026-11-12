#!/bin/sh
# TPMS kernel-BlueZ probe. Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
#
# Runs INSIDE the bds wrapper, on the FIRST start only, BEFORE bds.real is
# exec'd. For a bounded number of seconds it hands /dev/ttymxc3 to the kernel's
# own Bluetooth stack instead of to bds, and asks the one question eleven trips
# through the LD_PRELOAD interposer could not answer:
#
#     with TI's own service pack - the one that HAS the BLE block - loaded by
#     the car's own hciattach, at init time rather than after it, does this
#     chip do Bluetooth Low Energy?
#
# Everything it uses is already on the car: bluetooth.ko, hci_uart.ko (HCILL
# compiled in), hciattach (type texas), hciconfig, hcitool, gatttool. The
# command is the one in TI's own README at /usr/share/ti/bluetooth/bt-readme.txt.
#
# Rules it keeps, in order of importance:
#   - It ALWAYS returns. The caller execs bds.real whatever happens here, so a
#     failure of ours costs a late Bluetooth, never a missing one.
#   - It is bounded twice: every step has its own wait, and a killer subshell
#     ends the whole thing at CAP seconds no matter where it is.
#   - It gives the radio back before returning: hciattach killed, hci0 down,
#     the bind mount undone, and the chip hard-reset over rfkill so bds starts
#     from the same state it always does.
#   - It writes nothing to the root filesystem. The spliced firmware is served
#     by a bind mount over /lib/firmware, which a reboot undoes by itself.
#
# Not called by hand. tpms-v3.sh installs it and the wrapper runs it.

D=${TPMS_DATA:-/data_persist/tpms}   # TPMS_DATA is for test-hci-probe.py; nothing on the car sets it
LOG=$D/hci.log
TTY=${TPMS_HCI_TTY:-/dev/ttymxc3}
# THE BUDGET, and why it is what it is. The service manager starts bds and
# waits for /tmp/bds_ready_flag; trip 5 measured its patience at about 45 s,
# after which it kills and restarts - and bds has reset_board="yes" with
# retry_count="30". So the whole probe has to be finished and the radio handed
# back well inside 45 s, or sm could kill the wrapper mid-probe, leave
# hciattach holding the port, and send thirty failing bds starts at a radio
# they cannot have. That is the bootloop the first rule forbids. Hence 30 s,
# a trap, and a killer that notices if its parent is gone.
CAP=${TPMS_HCI_CAP:-32}         # hard ceiling for the whole probe
SCAN=${TPMS_HCI_SCAN:-10}       # seconds of lescan, trimmed to what is left
AWAIT=${TPMS_HCI_AWAIT:-6}      # seconds to wait for the hci0 NODE, per attempt
UPWAIT=${TPMS_HCI_UPWAIT:-6}    # seconds to wait for it to actually come UP
# One attempt costs AWAIT + UPWAIT plus a little, so this is how much budget a
# further attempt needs before it is worth starting.
TRY_COST=${TPMS_HCI_TRYCOST:-14}
FW=$D/ble-fw.bts                # TI's pack with the BLE block, if staged
FWDST=${TPMS_HCI_FWDST:-/lib/firmware/TIInit_10.6.15.bts}
MODS=${TPMS_HCI_MODS:-/lib/modules/3.0.35/kernel}
# The car's own paths, overridable so test-hci-probe.py can point them at
# stubs. Nothing on the car sets these. hciconfig is in /usr/sbin here, NOT
# /bin - the precheck below is what proves it, and getting that wrong would
# make the whole probe a no-op.
HCIATTACH=${TPMS_HCI_ATTACH:-/usr/sbin/hciattach}
HCICONFIG=${TPMS_HCI_CONFIG:-/usr/sbin/hciconfig}
HCITOOL=${TPMS_HCI_TOOL:-/usr/bin/hcitool}
GATTTOOL=${TPMS_HCI_GATT:-/usr/bin/gatttool}
SYSBT=${TPMS_HCI_SYS:-/sys/class/bluetooth}
BOUND=0
ATTACHED=

mkdir -p "$D" 2>/dev/null || LOG=/tmp/tpms-hci.log
: > "$LOG" 2>/dev/null || LOG=/tmp/tpms-hci.log

log() { echo "$*" >> "$LOG" 2>/dev/null; }
run() { log "\$ $*"; "$@" >> "$LOG" 2>&1; log "  exit=$?"; }

# Seconds of budget still unspent. Every stage asks before it starts, so the
# cap is a wall the work fits itself inside rather than a sum I have to keep
# adding up by hand. That is what lets one boot try more than one thing.
left() {
    N=`cut -d. -f1 /proc/uptime 2>/dev/null`
    case "$N$UP1" in *[!0-9]*) echo "$CAP"; return ;; esac
    echo `expr $CAP - \( $N - $UP1 \)`
}

log "=== tpms-hci-probe ==="
UP1=`cut -d. -f1 /proc/uptime 2>/dev/null`
case "$UP1" in ''|*[!0-9]*) UP1=0 ;; esac
log "uptime ${UP1}s  cap=${CAP}s  scan=${SCAN}s  tty=$TTY"

# ---------------------------------------------------------------- the ceiling
# A killer that cannot be talked out of it. It takes the radio back and lets
# the wrapper get on with starting bds even if everything below is wedged.
rm -f "$D/hci.done" 2>/dev/null
ME=$$
( W=0
  while [ $W -lt $CAP ]; do
      sleep 2
      W=`expr $W + 2`
      [ -f "$D/hci.done" ] && exit 0
      # If the wrapper is gone, the service manager killed it mid-probe and
      # nobody else is going to give the radio back. Do not wait out the cap.
      kill -0 $ME 2>/dev/null || { echo "!! the wrapper went away - taking the radio back now" >> "$LOG" 2>&1; break; }
  done
  [ -f "$D/hci.done" ] && exit 0
  echo "!! cap reached - killing the probe" >> "$LOG" 2>&1
  for p in `ps 2>/dev/null | grep -E "hciattach|hcitool|gatttool" | grep -v grep | awk '{print $1}'`; do
      kill -9 $p 2>/dev/null
  done
  "$HCICONFIG" hci0 down >/dev/null 2>&1
  umount "$FWDST" >/dev/null 2>&1
) > /dev/null 2>&1 &
KILLER=$!

# ------------------------------------------------------------------- give up?
# bds must own the radio if anything here is not as expected. Each of these is
# a reason to do nothing at all rather than a reason to improvise.
giveup() {
    log "!! $* - leaving the radio to bds"
    finish
    exit 0
}

finish() {
    # Hand the radio back, in the reverse order it was taken.
    [ -n "$ATTACHED" ] && kill $ATTACHED 2>/dev/null
    for p in `ps 2>/dev/null | grep -E "hciattach|hcitool|gatttool" | grep -v grep | awk '{print $1}'`; do
        kill $p 2>/dev/null
    done
    "$HCICONFIG" hci0 down >/dev/null 2>&1
    [ "$BOUND" = 1 ] && { umount "$FWDST" >/dev/null 2>&1; log "firmware bind undone"; }
    # Hard-reset the chip over the enable line, the way TI's README says, so
    # bds starts against a radio in exactly the state it expects. Best effort:
    # if the rfkill node is not where we think, bds's own HCI_Reset will do.
    for R in /sys/class/rfkill_backport/rfkill0/state /sys/class/rfkill/rfkill0/state; do
        if [ -w "$R" ]; then
            echo 0 > "$R" 2>/dev/null
            sleep 1
            echo 1 > "$R" 2>/dev/null
            log "rfkill cycled at $R"
            break
        fi
    done
    sleep 1
    echo done > "$D/hci.done" 2>/dev/null
    log "probe took `expr \`cut -d. -f1 /proc/uptime 2>/dev/null\` - ${UP1:-0}`s of its ${CAP}s budget"
    kill $KILLER 2>/dev/null
    log "=== radio returned to bds ==="
}

# If anything signals us - above all the service manager losing patience -
# give the radio back on the way out instead of leaving hciattach on the port.
trap 'log "!! signalled - standing down"; finish; exit 0' TERM INT HUP

[ -c "$TTY" ] || giveup "$TTY is not there"
[ -x "$HCIATTACH" ] || giveup "no hciattach at $HCIATTACH"
[ -x "$HCICONFIG" ] || giveup "no hciconfig at $HCICONFIG"

# Nothing else may be holding the port. On the first wrapper start bds has not
# run yet. fuser is advisory here - on a char device it is not always right -
# so only a bds that is genuinely running stops us.
log "fuser $TTY: `fuser "$TTY" 2>/dev/null`"
RUNNING=`ps 2>/dev/null | grep "bds.real" | grep -v grep | head -1`
[ -n "$RUNNING" ] && giveup "bds is already running ($RUNNING)"

# ------------------------------------------------------------------- the pack
# TI's TI_P6_15.93 carries the BLE block and has exactly the filename hciattach
# computes for this chip, which is also the name already on the car. A bind
# mount puts it in place without touching the read-only rootfs; a reboot undoes
# it on its own, and so does finish().
log "stock pack: `ls -la $FWDST 2>/dev/null`"

bind_fw() {
    [ -f "$FW" ] || return 1
    mount -o bind "$FW" "$FWDST" 2>>"$LOG" || { log "!! bind mount failed"; return 1; }
    BOUND=1
    log "firmware: TI's BLE pack bound over $FWDST (`wc -c < "$FW"` bytes)"
    return 0
}

unbind_fw() {
    [ "$BOUND" = 1 ] || return 0
    umount "$FWDST" >/dev/null 2>&1 && { BOUND=0; log "firmware: back to the car's own pack"; }
}

# ------------------------------------------------------------------ the stack
# bluetooth.ko may load itself when hciconfig runs; hci_uart.ko generally does
# not. Failures are logged, not fatal: the module may be built in.
for M in net/bluetooth/bluetooth.ko drivers/bluetooth/hci_uart.ko; do
    [ -f "$MODS/$M" ] && run insmod "$MODS/$M"
done

# ----------------------------------------------------------------- the attach
# "texas" is the line from TI's own README for this board, at
# /usr/share/ti/bluetooth/bt-readme.txt, and it is the generic TI plugin: it
# reads the chip version and builds the firmware name from it.
#
# "texasalt" is the second one worth having. On the linux-bluetooth list, a
# team doing exactly this - Bluetooth Low Energy on a WL1283 - were told by TI
# support to use texasalt, and they had to add the WL1283 to the chip table in
# hciattach_tialt.c first, because bluez did not know the part. So texasalt may
# well refuse this chip outright, which is why it is the fallback and not the
# first try: if it does recognise it, it is the path TI pointed that team at.
kill_attach() {
    [ -n "$ATTACHED" ] && kill $ATTACHED 2>/dev/null
    for p in `ps 2>/dev/null | grep hciattach | grep -v grep | awk '{print $1}'`; do
        kill $p 2>/dev/null
    done
    ATTACHED=
    sleep 1
}

# The hci0 NODE appearing is not the chip answering. hciattach registers the
# transport as soon as it has pushed the service pack, and the first trip
# (9 Oct 2026) showed exactly what that costs: the node appeared after 5 s,
# `hciconfig hci0 up` then timed out, hciattach exited, the node vanished, and
# every command after it said "No such device" - which the old code read as
# "the controller reports no LE states" and printed RESULT: NO LE. The chip
# had never been asked. So an attempt only counts when the device is UP.
bringup() {
    log "\$ hciconfig hci0 up   (up to ${UPWAIT}s)"
    ( "$HCICONFIG" hci0 up >> "$LOG" 2>&1 ) &
    UPPID=$!
    I=0
    while [ $I -lt $UPWAIT ]; do
        if "$HCICONFIG" hci0 2>/dev/null | grep -q "UP RUNNING"; then
            log "  hci0 is UP after ${I}s"
            kill $UPPID 2>/dev/null
            return 0
        fi
        sleep 1
        I=`expr $I + 1`
    done
    kill $UPPID 2>/dev/null
    if [ -d "$SYSBT/hci0" ]; then
        log "!! hci0 exists but will not come UP after ${I}s"
    else
        log "!! hci0 went away while being brought up (hciattach exited?)"
    fi
    if kill -0 $ATTACHED 2>/dev/null; then
        log "   hciattach is still running"
    else
        log "   hciattach has exited - it gave up on the chip"
    fi
    return 1
}

# $1 = hciattach type, $2 = baud to switch to after the pack is loaded.
# A plain 115200 means "do not switch at all", which is the first thing to
# try when the switch is what is suspected.
attach() {
    log "\$ hciattach -s 115200 $TTY $1 $2"
    "$HCIATTACH" -s 115200 "$TTY" "$1" "$2" >> "$LOG" 2>&1 &
    ATTACHED=$!
    I=0
    NODE=
    while [ $I -lt $AWAIT ]; do
        [ -d "$SYSBT/hci0" ] && { NODE=1; log "hci0 node appeared after ${I}s with \"$1\" at $2"; break; }
        sleep 1
        I=`expr $I + 1`
    done
    if [ -z "$NODE" ]; then
        log "!! no hci0 node after ${I}s with \"$1\" at $2"
        kill_attach
        return 1
    fi
    SAW_NODE=1
    bringup && return 0
    kill_attach
    return 1
}

# The order matters, and it is why this is ONE boot and not two. TI's pack is
# the question; the car's own pack is only the control, and a control is only
# wanted when the question failed. So: ask first, and fall back to the control
# in the same boot - which costs nothing in the branch where the answer came.
# Ordered by what the first trip taught, and by what the budget can afford.
#
# ONLY TWO OF THESE FIT. The cap is 32 s, setup costs about 3, and an attempt
# costs AWAIT + UPWAIT plus the teardown - about 13. So the order is not a
# preference, it is the whole experiment.
#
# WHY THE FIRST RUN DIED, read out of the packs afterwards rather than
# guessed at. TI's own TIInit_10.6.15.bts ends with
#
#     cmd#265  0xFD0C  09 01 01 00    # HCILL enable
#
# and `hciattach texas` attaches H4, NOT the ll line discipline that this
# car's hci_uart.ko has compiled in. eHCILL on plus a host that does not
# speak it means the controller sleeps and stops answering - pack loaded,
# hci0 registered, HCIDEVUP times out, hciattach exits. That is the 9 Oct
# log line for line. (I had blamed the 3 Mbaud switch. That was wrong: bds
# makes the same switch successfully on every single boot.)
#
# So the staged pack is now the SPLICE, not TI's raw one. The splice is
# Mazda's own script plus TI's BLE block and LE enable, and it carries NO
# 0xFD0C - the sleep bracket around the block (0xFDA8 off ... 0xFDA8 on) is
# balanced and Mazda's script never enables eHCILL. It is the pack bds
# itself drives every boot, with BLE added.
#
# ONLY TWO ATTEMPTS FIT: cap 32 s, about 3 for setup, about 13 each. So
# attempt 1 is TI's README line verbatim against that splice - the closest
# thing to what bds already does successfully - and attempt 2 drops the baud
# switch. texasalt and the car's own pack are there for a raised cap.
VARIANTS="TI:texas:3000000 TI:texas:115200 TI:texasalt:3000000 CAR:texas:3000000"

PACK=
SAW_NODE=
HAVE_FW=
bind_fw && HAVE_FW=1
[ -n "$HAVE_FW" ] || log "firmware: none staged, using the car's own $FWDST (no BLE block in it)"

for V in $VARIANTS; do
    WANT=`echo "$V" | cut -d: -f1`
    TYPE=`echo "$V" | cut -d: -f2`
    BAUD=`echo "$V" | cut -d: -f3`
    # Without TI's pack staged there is only ever the car's own.
    [ -z "$HAVE_FW" ] && WANT=CAR
    if [ "$WANT" = CAR ] && [ "$BOUND" = 1 ]; then
        log ""
        log "Now the control, in this same boot: the car's own pack, so the"
        log "failures above mean one thing rather than two."
        unbind_fw
    fi
    if [ "`left`" -lt "$TRY_COST" ]; then
        log "(stopping here - ${TRY_COST}s needed for another attempt, `left`s left)"
        break
    fi
    log ""
    if attach "$TYPE" "$BAUD"; then
        PACK="$WANT"
        [ "$TYPE" = texasalt ] && PACK="${PACK}ALT"
        [ "$BAUD" = 115200 ] && PACK="${PACK} (no baud switch)"
        break
    fi
done

if [ -z "$PACK" ]; then
    log ""
    if [ -n "$SAW_NODE" ]; then
        log "RESULT: HCI0 WILL NOT INIT. The pack loaded and hciattach registered"
        log "hci0, but the controller never answered, so the device could not be"
        log "brought up. NOTHING HERE SAYS ANYTHING ABOUT LE - the chip was never"
        log "asked. This is a transport problem: baud, eHCILL or the line"
        log "discipline. Bring the log home."
    else
        log "RESULT: NO HCI0. hciattach took the port with no pack and no type."
        log "The kernel path does not come up on this unit at all, so nothing here"
        log "says anything about the BLE block one way or the other."
    fi
    finish
    exit 0
fi
case "$PACK" in
    CAR*)
        if [ -n "$HAVE_FW" ]; then
            log ""
            log "NOTE: hci0 came up with the CAR'S OWN pack after TI's would not."
            log "So hciattach works here and TI's BLE pack is what this chip would"
            log "not take. Anything below is measured on a pack with NO BLE block."
        fi
        ;;
esac
log "the pack behind hci0: $PACK"

run "$HCICONFIG" -a hci0
run "$HCICONFIG" hci0 features
run "$HCICONFIG" hci0 lestates

# The one line that matters: with LE off in the controller, hciconfig prints no
# LE states and lescan fails at once.
LE=no
"$HCICONFIG" hci0 lestates 2>/dev/null | grep -qi "supported states" && LE=yes
log "LE states readable: $LE"

# ------------------------------------------------------------------- the scan
# Whatever is left, minus the handback. Handing the radio back on time beats
# scanning for the full ten seconds.
S=`expr \`left\` - 4`
case "$S" in ''|*[!0-9-]*) S=0 ;; esac
[ "$S" -gt "$SCAN" ] && S=$SCAN
# It used to floor this at 5 s, which is how the first trip spent 38 s of a
# 32 s budget: with 3 s left it still slept 5. Handing the radio back on time
# beats scanning, so under 3 s of room means no scan at all.
if [ "$S" -lt 3 ]; then
    log ""
    log "(no scan - only `left`s of the ${CAP}s budget left, and the radio has"
    log " to go back to bds on time)"
    log "RESULT: LE IS UP, not scanned. The chip took the pack and hci0 came"
    log "up; there was no budget left to look for the box. Raise the cap."
    finish
    exit 0
fi
log "\$ hcitool -i hci0 lescan --duplicates   (${S}s of ${SCAN}s wanted, `left`s budget left)"
( "$HCITOOL" -i hci0 lescan --duplicates >> "$LOG" 2>&1 ) &
SP=$!
sleep $S
kill $SP 2>/dev/null
sleep 1

UP2=`cut -d. -f1 /proc/uptime 2>/dev/null`
BOX=`grep -oE "[0-9A-Fa-f:]{17} CX5-[0-9A-Za-z]+" "$LOG" 2>/dev/null | head -1 | cut -d' ' -f1`
if [ -z "$BOX" ]; then
    BOX=`grep -oE "48:[Aa]3:[Bb][Dd]:[0-9A-Fa-f:]{8}" "$LOG" 2>/dev/null | head -1`
fi

if [ -n "$BOX" ]; then
    log ""
    log "RESULT: LE WORKS. The scan saw the THACO box at $BOX."
    [ "$PACK" = TI ] || log "  ...and it did so WITHOUT TI's BLE pack, which is a surprise worth keeping."
    log "This chip does Bluetooth Low Energy with TI's pack. The route is open."
    # Free: ask the box what it has, so the handles are known before the next
    # trip. Bounded by the killer above.
    # Only if there is room inside the budget. Asking the box for its
    # services is a nice-to-have; handing the radio back before the service
    # manager loses patience is not.
    LEFT=`expr $CAP - \`expr ${UP2:-0} - ${UP1:-0}\`` 2>/dev/null || LEFT=0
    log "budget left: ${LEFT}s"
    if [ -x "$GATTTOOL" ] && [ "${LEFT:-0}" -ge 12 ]; then
        T=
        which timeout >/dev/null 2>&1 && T="timeout 5"
        log ""
        log "\$ gatttool -i hci0 -b $BOX --primary"
        $T "$GATTTOOL" -i hci0 -b "$BOX" --primary >> "$LOG" 2>&1
        log "\$ gatttool -i hci0 -b $BOX --characteristics"
        $T "$GATTTOOL" -i hci0 -b "$BOX" --characteristics >> "$LOG" 2>&1
    elif [ -x "$GATTTOOL" ]; then
        log "(skipping the service list - not enough of the budget left)"
    fi
    echo "$BOX" > "$D/hci.box" 2>/dev/null
elif [ "$LE" = yes ]; then
    log ""
    log "RESULT: LE IS UP but the scan saw no CX5- box in ${SCAN}s."
    log "The chip does LE. Either the box was out of range or asleep, or the"
    log "scan needs longer. Try again with the box's own app closed."
else
    log ""
    log "RESULT: NO LE. hci0 came UP - the controller answered - and it still"
    log "reports no LE states."
    case "$PACK" in TI) ;; *) log "  (on the car's own pack - TI's would not come up, see the NOTE above)" ;; esac
    log "Same answer as the eleven interposer trips, now with TI's own pack"
    log "loaded at init time - which is the strongest form of the question."
fi

finish
exit 0
