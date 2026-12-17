#!/bin/sh
# TPMS bds wrapper, production. Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
#
# Installed by tpms-install.sh --sw as /jci/bds/bds, with the real binary kept
# beside it as /jci/bds/bds.real, byte for byte. It sets LD_PRELOAD so
# libtpms-v3.so rides along inside bds, reads the TPMS box over BLE on bds's
# own UART, and writes the frames into the FIFO the daemon reads. Then it
# execs the real bds. bds keeps the radio the whole time, so the phone,
# hands-free and wireless CarPlay are untouched.
#
# THE SAFETY RULE: ONE TRY PER BOOT
#
# The loop the owner forbids has one shape on this car: bds dies, the service
# manager starts it again (retry_count 30 in sm.conf) and then resets the
# board (reset_board yes) - every boot. It always begins with a second bds
# start in the SAME boot. So the preload gets exactly one bds start per boot:
#   - a second start in this boot (bds crashed, was killed, or restarted for
#     any reason) runs stock for the rest of the boot;
#   - the watchdog below, finding bds hung with us inside, kills it, and the
#     restart is that second start.
# Both are written to /tmp, which every boot empties, so the next boot tries
# again by itself. At worst - a library that always kills bds - each boot
# costs one bds restart and then runs stock: never a loop, never a board
# reset, and no reinstall.
#
# Until 0.9.10 there was also a counter on flash: three starts in a row that
# did not live 120 s switched the preload off for good. It never caught a
# fault of ours, but an ignition switched off early, or a customer's reboots
# while installing other add-ons, counted as bad starts and took TPMS away
# until a reinstall. It is gone.
#
# Everything here fails OPEN. Every path that cannot do what it wanted ends
# at the same exec, so the worst this file can do is start bds without us.
#
# Switch the preload off without removing anything (owner's switch, stays
# until removed; tpms-rollback.sh --off sets it too):
#     touch /data_persist/tpms/bds-off      (then reboot)
#     rm -f /data_persist/tpms/bds-off      (then reboot) to switch it on
#
# Written for BusyBox ash.

D=/data_persist/tpms
# The library sits next to bds, not on /data_persist. /data_persist is mounted
# rw with no noexec, so it would probably work - but "probably" is the wrong
# word for the one file the add-on cannot run without, and /jci/bds is where
# six trips proved this library loads on this car. The rootfs is being
# remounted rw for the wrapper anyway, so it costs nothing to keep them together.
SO=/jci/bds/libtpms-v3.so
# The spliced service pack is data, not code, and the library opens it by
# path, so /data_persist is the right home for it: one less rootfs file.
BTS=$D/ble.bts
# Both of these are THIS boot only: /tmp is empty at every boot. (The start
# mark was on /data_persist until 17 Oct 2026, and every second drive after an
# install read as a restart and switched the add-on off for good.)
TS=/tmp/tpms/bds-when     # uptime of this boot's preloaded start
BOOTOFF=/tmp/tpms/bds-off # stock for the rest of this boot, and why
OFF=$D/bds-off            # the owner's switch: stock until removed
KEEPNEXT=$D/keep-next     # this boot had trouble: keep the next boot's logs
DISABLED=$D/disabled      # the add-on's own switch, which tpms-boot.sh obeys
REAL=/jci/bds/bds.real
BACKUP=/data_persist/tpms-backup/bds   # last resort if bds.real is gone
# The wrapper's own notes. The library itself logs only to /tmp/tpms (trip
# 14b: a write to flash from inside bds held its radio init for 86 s), and
# nothing here writes flash from inside bds - these lines are written by
# this shell before the exec, or by its helpers, which are processes of
# their own.
LOG=$D/wrapper.log

WD1=${TPMS_WD1:-100}                 # watchdog: first look
WD2=${TPMS_WD2:-40}                  # watchdog: and again, must have grown
WD3=${TPMS_WD3:-40}                  # watchdog: the pulse must change this often

mkdir -p "$D" 2>/dev/null
mkdir -p /tmp/tpms 2>/dev/null
rm -f /tmp/tpms/ble-control /tmp/tpms/ble-live 2>/dev/null
rm -f /tmp/tpms/radio-mode /tmp/tpms/ble-boot /tmp/tpms/ble-list /tmp/tpms/ble-error 2>/dev/null
# The library opens this O_WRONLY|O_NONBLOCK and drops frames while nobody is
# reading, which is correct - but it never creates it. Make it here, before
# bds starts, so it is ready the moment the daemon comes up twenty seconds
# later rather than the daemon racing the first frames.
[ -p /tmp/tpms/tpms.fifo ] || { rm -f /tmp/tpms/tpms.fifo; mkfifo /tmp/tpms/tpms.fifo 2>/dev/null; }

note() { echo "`cut -d. -f1 /proc/uptime 2>/dev/null` wrapper: $*" >> "$LOG" 2>/dev/null; }
# a few lines a start, for years: keep it bounded (this one and one old one)
LS=`wc -c < "$LOG" 2>/dev/null`
case "$LS" in ''|*[!0-9]*) LS=0 ;; esac
[ "$LS" -gt 65536 ] && mv -f "$LOG" "$LOG.old" 2>/dev/null

# ------------------------------------------------------------- the daemon too
# stage_wifi.sh starts tpms-boot.sh, but only while that file keeps its
# execute bit, and another kit's cp can take it (25 Oct 2026: no hook ran
# at all, so the screen had no data while the library read the box). bds
# starts on every boot, so start it from here as well; tpms-boot.sh keeps
# one copy only (boot.pid), so whichever comes second leaves. Before the
# export below, so it never carries the preload, and in the background, so
# bds is not held.
[ -f "$DISABLED" ] || [ ! -f "$D/tpms-boot.sh" ] || ( sh "$D/tpms-boot.sh" < /dev/null > /dev/null 2>&1 & )

# ---------------------------------------------------------------- the switches
# Any reason at all to not be here ends at the exec at the bottom.
[ -f "$OFF" ] && { note "switched off, running stock"; exec /jci/bds/bds.real "$@"; }
# The add-on's own documented one-command kill switch, the one tpms-boot.sh
# obeys and tpms-rollback.sh sets first. An owner who switched TPMS off and
# still found our library inside bds would be right to call that a bug, so
# this half honours it too.
[ -f "$DISABLED" ] && { note "$DISABLED is set, running stock"; exec /jci/bds/bds.real "$@"; }
[ -r "$SO" ] || { note "no $SO, running stock"; exec /jci/bds/bds.real "$@"; }
# bds.real gone is the one state with no good answer: bds cannot start, and
# the service manager will try thirty times and then reset the board, which
# is the loop the owner's first rule forbids. Install never creates this
# state (bds.real is written and verified BEFORE bds becomes the wrapper, and
# any failure puts both back) and rollback clears it, so it takes a
# deliberate hand to reach. Still, there is a real way out: the backup on
# /data_persist is a byte-exact copy of the same binary, and /data_persist is
# rw and not noexec. Start that instead of leaving the car with nothing.
if [ ! -x "$REAL" ]; then
    if [ -x "$BACKUP" ]; then
        note "$REAL is gone - starting the backup copy from $BACKUP"
        exec "$BACKUP" "$@"
    fi
    note "$REAL AND $BACKUP are both gone - there is no bds to start"
    exec /bin/true
fi

# ------------------------------------------------------------ one try per boot
[ -f "$BOOTOFF" ] && { note "off for this boot (`head -n 1 "$BOOTOFF" 2>/dev/null`), running stock"; exec /jci/bds/bds.real "$@"; }
# A second start in this boot: bds died or was restarted, with us inside or
# not. Stock for the rest of the boot; the next boot tries again.
if [ -f "$TS" ]; then
    note "bds started again in this boot (first at `cat "$TS" 2>/dev/null` s) - stock until the next boot"
    echo "bds restarted" > "$BOOTOFF" 2>/dev/null
    : > "$KEEPNEXT" 2>/dev/null
    exec /jci/bds/bds.real "$@"
fi
# No mark, no preload: a start we could not record would make the next one
# look like the first.
U=`cut -d. -f1 /proc/uptime 2>/dev/null`
if ! echo "${U:-0}" > "$TS" 2>/dev/null; then
    note "cannot write $TS - running stock rather than untracked"
    exec /jci/bds/bds.real "$@"
fi
note "start with the preload, one try this boot"
ME=$$

# --------------------------------------------------------------- the watchdog
# For a bds that HANGS rather than crashing: nobody restarts it in that case,
# so the radio would be dead for the whole drive. Started BEFORE the
# export, so it does not inherit the preload: a wedged library must not
# wedge its own watchdog. Two phases:
#
# 1. The start. The library writes a line every 10 s while it has work, and
#    a RESULT or an ABORT means it has stopped working on purpose. A log
#    that has not grown in WD2 seconds with neither of those means our code
#    is wedged.
# 2. The rest of bds's life - which is the whole drive, because the add-on
#    stays connected. The library rewrites its pulse file every 2 s, but
#    only while bds keeps calling into it (trip 13: bds's radio reader had
#    stopped and nothing else showed it). A pulse that has not changed in
#    WD3 seconds means bds stopped reading the radio. Phase 2 stands down
#    for good whenever the answer cannot be read: no pulse file, the filter
#    in pass-through (it stops ticking by design), or the uart closed by bds
#    itself.
#
# Either way: switch the preload off for this boot, keep the evidence, and
# kill bds so the service manager brings up a stock one. The next boot tries
# again; the kept logs say what happened.
( L1=/tmp/tpms/v3.log
  L2=/tmp/tpms/v3b.log
  PU=/tmp/tpms/v3.pulse
  # still OUR start? The service manager can have restarted bds since, and
  # killing a healthy bds of a later start would be us causing the outage
  # we are here to prevent. The cmdline check is against a reused pid.
  ours() {
      kill -0 $ME 2>/dev/null || exit 0
      grep -qa bds /proc/$ME/cmdline 2>/dev/null || exit 0
  }
  give_up() {
      ours
      echo "watchdog: $1" > "$BOOTOFF" 2>/dev/null
      : > "$KEEPNEXT" 2>/dev/null
      echo "`cut -d. -f1 /proc/uptime 2>/dev/null` wrapper: watchdog: $1 - stock until the next boot" >> "$LOG" 2>/dev/null
      cat "$L1" "$L2" > "$D/v3-watchdog.log" 2>/dev/null
      K=`ps 2>/dev/null | grep bds.real | grep -v grep | awk '{print $1}'`
      [ -n "$K" ] && kill $K 2>/dev/null
      exit 0
  }
  sleep "$WD1"
  [ -f "$L1" ] || [ -f "$L2" ] || exit 0
  if ! grep -qE "TPMS V3 RESULT|ABORT|FILTER STOPPED" "$L1" "$L2" 2>/dev/null; then
      A=`cat "$L1" "$L2" 2>/dev/null | wc -c`
      sleep "$WD2"
      if ! grep -qE "TPMS V3 RESULT|ABORT|FILTER STOPPED" "$L1" "$L2" 2>/dev/null; then
          B=`cat "$L1" "$L2" 2>/dev/null | wc -c`
          [ "$A" = "$B" ] && give_up "no sign of life for $WD2 s at $B bytes"
      fi
  fi
  while :; do
      [ -f "$PU" ] || exit 0
      grep -qE "FILTER STOPPED|# uart close" "$L1" "$L2" 2>/dev/null && exit 0
      ours
      A=`cat "$PU" 2>/dev/null`
      sleep "$WD3"
      [ -f "$PU" ] || exit 0
      grep -qE "FILTER STOPPED|# uart close" "$L1" "$L2" 2>/dev/null && exit 0
      B=`cat "$PU" 2>/dev/null`
      [ "$A" != "$B" ] && continue
      give_up "bds stopped calling in, pulse still for $WD3 s"
  done ) > /dev/null 2>&1 &

# ----------------------------------------------------------------- the keeper
# The library writes only to /tmp (rule 5: nothing slow inside bds), so a
# power-down would take every drive's evidence with it. This copies the live
# files to $D/log every KEEP seconds, only when they changed, from a process
# of its own - a write that waits on flash waits here, never inside bds. The
# copy from the start before is kept as .prev, so a bad start never erases
# the last good one. When this start's bds is gone it copies once more and
# leaves. Started before the export, like the watchdog.
#
# It runs only when there is something to learn, because an add-on that
# works has no business writing to flash every drive:
#   - the first starts after an install: tpms-install.sh writes a count to
#     $D/keep-logs and every start here takes one off (10 by default), and
#   - the first boot after one that had trouble (a second bds start or the
#     watchdog left $KEEPNEXT), so a problem that comes back is recorded.
# Otherwise the logs stay in /tmp only, and the last kept copies stay on
# flash untouched. The watchdog keeps its evidence whatever this says.
KEEP=${TPMS_KEEP:-60}
LD=$D/log
KL=$D/keep-logs
K=`cat "$KL" 2>/dev/null`
case "$K" in ''|*[!0-9]*) K=0 ;; esac
KEEPON=
if [ "$K" -gt 0 ]; then
    KEEPON="first starts after the install, $K left"
    K=`expr $K - 1`
    if [ "$K" -gt 0 ]; then echo "$K" > "$KL" 2>/dev/null; else rm -f "$KL"; fi
fi
[ -f "$KEEPNEXT" ] && { KEEPON="the boot before had trouble"; rm -f "$KEEPNEXT"; }
[ -n "$KEEPON" ] && note "keeping logs on flash this start: $KEEPON"
[ -n "$KEEPON" ] && ( mkdir -p "$LD" 2>/dev/null
  for F in v3.log v3b.log v3.pulse v3.mute boot.log mem.log; do
      [ -f "$LD/$F" ] && mv -f "$LD/$F" "$LD/$F.prev" 2>/dev/null
  done
  keep() {
      for F in v3.log v3b.log v3.pulse v3.mute boot.log mem.log; do
          [ -f "/tmp/tpms/$F" ] || continue
          cmp -s "/tmp/tpms/$F" "$LD/$F" 2>/dev/null && continue
          cat "/tmp/tpms/$F" > "$LD/$F.new" 2>/dev/null && mv -f "$LD/$F.new" "$LD/$F" 2>/dev/null
      done
  }
  while :; do
      sleep "$KEEP"
      kill -0 $ME 2>/dev/null || { keep; exit 0; }
      keep
  done ) > /dev/null 2>&1 &

# ------------------------------------------------------------------ the ride
# The spliced service pack - Mazda's own plus TI's BLE block - reaches bds
# through the library's open() hook, so nothing on the read-only rootfs
# changes. If it is missing the library falls back to Mazda's file by itself,
# which means a stock radio rather than a broken one.
# The whole chain, and stay on it for as long as bds runs: a dropped or
# silent link is closed and the box looked for again, with no limit on the
# scan rounds (each is a 15 ms window every 320 ms, passive, for 8 s).
TPMS_V3_STOP=all
TPMS_V3_RUNMS=0
TPMS_V3_ROUNDS=0
TPMS_V3_ACTIVE_SCAN=0
# A selected advertising receiver must not lose all scanning to an unrelated
# connectable THACO/ICAR nearby. Selection is read at bds start, never sourced.
SELECTION=`cat "$D/sensors" 2>/dev/null`
unset TPMS_V3_PIN TPMS_V3_DISCOVERY TPMS_V3_CONTROL TPMS_V3_DEFAULT_ACTIVE
BOOT=auto
case "$SELECTION" in
    gatt*|[[:space:]]*gatt*)
        # Invalid pin must never cause a connection to some other receiver.
        BOOT=invalid
        TPMS_V3_STOP=scan
        IFS=' ' read -r TAG TYPE ADDR PROFILE REST < "$D/sensors"
        case "$TYPE" in public) T=0 ;; static) T=1 ;; *) T= ;; esac
        case "$PROFILE" in auto) P=a ;; thaco) P=t ;; icar) P=i ;; tw50) P=v ;; *) P= ;; esac
        case "$ADDR" in *[!0-9a-f]*) T= ;; esac
        case "$T$ADDR" in 1[!cdef]*) T= ;; esac
        if [ -n "$T" ] && [ -n "$P" ] && [ "${#ADDR}" = 12 ] &&
           [ "$SELECTION" = "gatt $TYPE $ADDR $PROFILE" ]; then
            TPMS_V3_PIN=$T$P$ADDR
            export TPMS_V3_PIN
            TPMS_V3_STOP=all
            BOOT=$SELECTION
        fi ;;
    '70mai '????????????)
        ID=${SELECTION#70mai }
        case "$ID" in
            *[!0-9a-fA-F]*) ;;
            *) BOOT=70mai; TPMS_V3_STOP=scan; TPMS_V3_ACTIVE_SCAN=1
               note "70mai selection: scan responses enabled, no receiver GATT connection" ;;
        esac ;;
esac
# Only a software-route boot may consume the single-use discovery request.
# A failed removal must never turn discovery into a persistent mode.
if [ "`cat "$D/route" 2>/dev/null`" = sw ]; then
    TPMS_V3_CONTROL=/tmp/tpms/ble-control
    export TPMS_V3_CONTROL
    # A learned set of independent wheels also needs continuous scanning.
    case "$SELECTION" in
        'fl '*) if awk '
            NR!=1 || NF!=8 || $1!="fl" || $3!="fr" || $5!="rl" || $7!="rr" {bad=1}
            {for(i=2;i<=8;i+=2) if($i!="-") {
                if(length($i)!=12 || $i~/[^0-9a-fA-F]/) bad=1
                found=1
            }}
            END {exit (bad || !found)}' "$D/sensors"; then
                BOOT=sensors; TPMS_V3_STOP=scan; TPMS_V3_ACTIVE_SCAN=1
            fi ;;
    esac
    if [ -f "$D/scan-next" ]; then
        if [ "`cat "$D/scan-next" 2>/dev/null`" = 1 ] && rm -f "$D/scan-next"; then
            BOOT=discovery
            unset TPMS_V3_PIN
            TPMS_V3_DISCOVERY=1
            export TPMS_V3_DISCOVERY
            TPMS_V3_STOP=scan
            TPMS_V3_ACTIVE_SCAN=1
        else
            : > /tmp/tpms/ble-error
            note "could not consume BLE scan request"
        fi
    fi
    (umask 077; printf '%s\n' "$BOOT" > /tmp/tpms/ble-boot)
fi
# Explicit opt-in for sensors whose payload is in a scan response. Defaults
# remain passive for existing THACO/ICAR installations.
if [ "`cat "$D/active-scan" 2>/dev/null`" = 1 ]; then
    TPMS_V3_ACTIVE_SCAN=1
    TPMS_V3_DEFAULT_ACTIVE=1
    export TPMS_V3_DEFAULT_ACTIVE
fi
export TPMS_V3_STOP TPMS_V3_RUNMS TPMS_V3_ROUNDS TPMS_V3_ACTIVE_SCAN
printf '%s\n' "$TPMS_V3_STOP" > /tmp/tpms/radio-mode 2>/dev/null
if [ -r "$BTS" ]; then
    TPMS_V3_BTS=$BTS
    export TPMS_V3_BTS
else
    note "no $BTS - bds will read the car's own service pack (no BLE block)"
fi
LD_PRELOAD=$SO
export LD_PRELOAD

exec /jci/bds/bds.real "$@"
