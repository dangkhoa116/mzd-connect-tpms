#!/bin/sh
# TPMS bds wrapper, production. Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
#
# Installed by tpms-install.sh --sw as /jci/bds/bds, with the real binary kept
# beside it as /jci/bds/bds.real, byte for byte. It sets LD_PRELOAD so
# libtpms-v3.so rides along inside bds, reads the TPMS box over BLE on bds's
# own UART, and writes the frames into the FIFO the daemon reads. Then it
# execs the real bds. bds keeps the radio the whole time, so the phone,
# hands-free and wireless CarPlay are untouched.
#
# HOW THIS DIFFERS FROM THE TRIAL WRAPPER (tpms-v3.sh)
#
# The trial wrapper allows five preloaded starts EVER and then runs stock
# forever. That is right for an experiment and useless for a car you drive:
# on the sixth start the add-on would be gone for good.
#
# So this one counts CONSECUTIVE BAD starts instead of total starts. A start
# that survives GOOD_AFTER seconds resets the counter to zero, which almost
# every real drive does. Only FAILS_MAX bad starts in a row - no good one in
# between - switch the preload off, and then it stays off until somebody
# clears it on purpose. The safety property the owner asked for is unchanged:
# bds can never be stuck in a loop of our making, because after at most
# FAILS_MAX starts the service manager is given a completely stock bds.
#
# Everything here fails OPEN. Every path that cannot do what it wanted ends
# at the same exec, so the worst this file can do is start bds without us.
#
# Switch the preload off without removing anything:
#     touch /data_persist/tpms/bds-off      (then reboot)
# Clear a self-disable and try again:
#     rm -f /data_persist/tpms/bds-fails /data_persist/tpms/bds-off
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
CNT=$D/bds-fails          # consecutive bad starts
# uptime at the last start, THIS boot only: /tmp is empty at every boot.
# It was on /data_persist until 17 Oct 2026, and since bds always starts
# ~24 s after power-up, every second drive after an install read as "restarted
# 0 s after the last start" and switched the add-on off for good.
TS=/tmp/tpms/bds-when
OFF=$D/bds-off            # the owner's or our own kill switch
DISABLED=$D/disabled      # the add-on's own switch, which tpms-boot.sh obeys
REAL=/jci/bds/bds.real
BACKUP=/data_persist/tpms-backup/bds   # last resort if bds.real is gone
# The wrapper's own notes. The library itself logs only to /tmp/tpms (trip
# 14b: a write to flash from inside bds held its radio init for 86 s), and
# nothing here writes flash from inside bds - these lines are written by
# this shell before the exec, or by its helpers, which are processes of
# their own.
LOG=$D/wrapper.log

FAILS_MAX=${TPMS_FAILS_MAX:-3}
GOOD_AFTER=${TPMS_GOOD_AFTER:-120}   # alive this long = that start was fine
FAST_S=${TPMS_FAST_S:-90}            # restarted sooner than this = trouble
WD1=${TPMS_WD1:-100}                 # watchdog: first look
WD2=${TPMS_WD2:-40}                  # watchdog: and again, must have grown
WD3=${TPMS_WD3:-40}                  # watchdog: the pulse must change this often

mkdir -p "$D" 2>/dev/null
mkdir -p /tmp/tpms 2>/dev/null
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

N=`cat "$CNT" 2>/dev/null`
case "$N" in ''|*[!0-9]*) N=0 ;; esac

# The counter is read, incremented and written without a lock. Two wrappers
# starting at the same instant could lose one increment, which costs at worst
# one extra preloaded start before the limit bites - bounded, and far cheaper
# than a lock file that could itself be left behind by a power cut.
#
# Restarting fast means bds is crashing or being killed, not working. Trip 5
# cost five minutes of no Bluetooth because the count was the only brake and
# it took five starts to bite. A second start within FAST_S of the one before
# IN THE SAME BOOT says it is happening again, so stop now rather than at
# FAILS_MAX. Across boots the bad-start counter (on flash) is the brake.
U=${TPMS_NOW:-`cut -d. -f1 /proc/uptime 2>/dev/null`}
W=`cat "$TS" 2>/dev/null`
case "$U" in ''|*[!0-9]*) U= ;; esac
case "$W" in ''|*[!0-9]*) W= ;; esac
if [ -n "$U" ] && [ -n "$W" ] && [ "$U" -ge "$W" ] && [ `expr $U - $W` -lt "$FAST_S" ]; then
    note "restarted `expr $U - $W` s after the last start - preload off for good"
    echo "fast restart" > "$OFF" 2>/dev/null
    exec /jci/bds/bds.real "$@"
fi
[ -n "$U" ] && echo "$U" > "$TS" 2>/dev/null

N=`expr $N + 1`
if ! echo "$N" > "$CNT" 2>/dev/null; then
    note "cannot write $CNT - running stock rather than untracked"
    exec /jci/bds/bds.real "$@"
fi
if [ "$N" -gt "$FAILS_MAX" ]; then
    note "$FAILS_MAX bad starts in a row - preload off until cleared"
    echo "too many bad starts" > "$OFF" 2>/dev/null
    exec /jci/bds/bds.real "$@"
fi
note "start $N of $FAILS_MAX before the preload gives up"

# ------------------------------------------------------- was this start good?
# We cannot know at start time, so leave somebody behind to say so. exec below
# replaces this shell, so $$ IS the pid bds will run under: if it is still
# alive and still a bds after GOOD_AFTER seconds, this start was fine and the
# counter goes back to zero. The cmdline check is against a reused pid.
ME=$$
( sleep "$GOOD_AFTER"
  kill -0 $ME 2>/dev/null || exit 0
  grep -qa bds /proc/$ME/cmdline 2>/dev/null || exit 0
  echo 0 > "$CNT" 2>/dev/null
  echo "`cut -d. -f1 /proc/uptime 2>/dev/null` wrapper: alive ${GOOD_AFTER}s, counter cleared" >> "$LOG" 2>/dev/null
) > /dev/null 2>&1 &

# --------------------------------------------------------------- the watchdog
# For a bds that HANGS rather than crashing: the counter never moves in that
# case, so the radio would be dead for the whole drive. Started BEFORE the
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
# Either way: switch the preload off, keep the evidence, and let the service
# manager bring up a stock bds. Off means off until somebody clears it - a
# bds that hung once with us inside it does not get to try again on its own.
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
      echo "watchdog: $1" > "$OFF" 2>/dev/null
      echo "`cut -d. -f1 /proc/uptime 2>/dev/null` wrapper: watchdog: $1 - preload off" >> "$LOG" 2>/dev/null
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
#   - any start that follows a bad one (N > 1: the start before did not
#     survive GOOD_AFTER), so a problem is always recorded.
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
[ "$N" -gt 1 ] && KEEPON="the start before did not last"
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
export TPMS_V3_STOP TPMS_V3_RUNMS TPMS_V3_ROUNDS
if [ -r "$BTS" ]; then
    TPMS_V3_BTS=$BTS
    export TPMS_V3_BTS
else
    note "no $BTS - bds will read the car's own service pack (no BLE block)"
fi
LD_PRELOAD=$SO
export LD_PRELOAD

exec /jci/bds/bds.real "$@"
