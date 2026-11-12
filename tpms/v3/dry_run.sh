#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
#
# dry_run.sh - exercise ../tools/tpms-v3.sh against a FAKE CMU, under real
# BusyBox ash, before it is ever run on the car. It checks the things that
# would hurt: the backup is byte-exact, the wrapper self-disables after 5
# starts, a counter it cannot write means no preload at all, each mode
# reaches the library as the right setting, and "off" restores bds byte for
# byte and leaves nothing behind.
#
# Run as root in WSL (it writes /jci/bds and /data_persist, which do not
# exist there, so nothing real is touched):
#   ASH="busybox sh" sh dry_run.sh
#
# Needs a built x64 library to stand in for the car's ARM one:
#   sh run_tests.sh      (leaves it in /tmp/tpms-v3-build)

set -u
HERE=`dirname "$0"`
REPO=`cd "$HERE/../.." && pwd`
SH=${ASH:-sh}
W=${TPMS_WORK:-/tmp/tpms-v3-build}
D=/tmp/v3dry
fails=0

ck() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=`expr $fails + 1`; fi; }

[ -f "$W/libtpms-v3-x64.so" ] || { echo "run run_tests.sh first"; exit 1; }

rm -rf $D /tmp/tpms /jci/bds /data_persist/tpms
mkdir -p $D/stick $D/bin /data_persist/tpms /jci/bds || exit 1
cp "$REPO/tpms/tools/tpms-v3.sh" $D/stick/
cp "$REPO/tpms/tools/tpms-hci-probe.sh" $D/stick/
cp "$W/libtpms-v3-x64.so" $D/stick/libtpms-v3.so

# a stub bds that records the environment of each start (DRY_HOLD: and
# stays up that long, the way a real bds does)
cat > /jci/bds/bds <<'B'
#!/bin/sh
echo "start pre=${LD_PRELOAD:-none} stop=${TPMS_V3_STOP:-none} lehost=${TPMS_V3_LEHOST:-none} simul=${TPMS_V3_LESIMUL:-none} first=${TPMS_V3_LEFIRST:-none} oneshot=${TPMS_V3_ONESHOT:-none} bts=${TPMS_V3_BTS:-none} runms=${TPMS_V3_RUNMS:-none} rounds=${TPMS_V3_ROUNDS:-none} args=$*" >> /tmp/v3dry/starts.txt
[ -n "$DRY_HOLD" ] && sleep "$DRY_HOLD"
exit 0
B
chmod 755 /jci/bds/bds
cp /jci/bds/bds $D/bds.orig

for c in ro rw mount; do
    printf '#!/bin/sh\necho "%s $*" >> /tmp/v3dry/stubs.txt\nexit 0\n' $c > $D/bin/$c
    chmod 755 $D/bin/$c
done
# a real wc that first records the preload it was started with. The
# watchdog calls it, so this is how we see whether that subshell inherited
# LD_PRELOAD - it must not, or a wedged library would wedge the watchdog.
WCREAL=`command -v wc`
{ echo "#!/bin/sh"
  echo 'echo "wc pre=${LD_PRELOAD:-none}" >> /tmp/v3dry/wcenv.txt'
  echo "exec $WCREAL " '"$@"'
} > $D/bin/wc
chmod 755 $D/bin/wc
PATH="$D/bin:/usr/sbin:/usr/bin:/sbin:/bin"; export PATH
# every wrapper start leaves a keeper behind; outside its own section it must
# not wake up and copy one test's /tmp log over the next test's files
TPMS_KEEP=100000; export TPMS_KEEP

echo "== syntax and line endings"
ck "sh -n" "$SH -n $D/stick/tpms-v3.sh"
ck "no CR bytes" "[ \$(tr -cd '\r' < $D/stick/tpms-v3.sh | wc -c) = 0 ]"
ck "no underscore in what the owner types" \
   "! grep -qE '^#   sh .*tpms-v3.sh [a-z-]*_' $D/stick/tpms-v3.sh"

echo "== status on a stock car"
$SH $D/stick/tpms-v3.sh > $D/st1.txt 2>&1
ck "says stock" "grep -q 'state : stock' $D/st1.txt"

echo "== on (the whole chain)"
$SH $D/stick/tpms-v3.sh on > $D/on.txt 2>&1
ck "wrapper installed" "grep -q 'tpms-v3 trial wrapper' /jci/bds/bds"
ck "bds.real is the original, byte for byte" "cmp -s /jci/bds/bds.real $D/bds.orig"
ck "stick backup is the original" "cmp -s $D/stick/tpms-v3-backup/bds $D/bds.orig"
ck "preload copied" "cmp -s /jci/bds/libtpms-v3.so $D/stick/libtpms-v3.so"
ck "mode marker says all" "[ \"\$(cat /data_persist/tpms/v3.mode)\" = all ]"
ck "status says armed" "$SH $D/stick/tpms-v3.sh | grep -q 'state : ARMED'"
ck "on twice is refused" "! $SH $D/stick/tpms-v3.sh on > /dev/null 2>&1"
ck "/ left read-only" "grep -q '^ro' $D/stubs.txt"

echo "== 7 starts through the wrapper"
T=100
for i in 1 2 3 4 5 6 7; do
    TPMS_NOW=$T TPMS_WD1=9999 /jci/bds/bds -interface dbus -wcp
    T=`expr $T + 100`                        # slow, unsuspicious restarts
done
ck "starts 1-5 preloaded" "[ \$(grep -c 'pre=/jci/bds/libtpms-v3.so' $D/starts.txt) = 5 ]"
ck "starts 6-7 run stock" "[ \$(grep -c 'pre=none' $D/starts.txt) = 2 ]"
ck "the mode reached the library" "[ \$(grep -c 'stop=all' $D/starts.txt) = 5 ]"
ck "arguments passed through" "grep -q 'args=-interface dbus -wcp' $D/starts.txt"
ck "counter reached 7" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 7 ]"

echo "== a counter it cannot write means no preload (fail closed)"
rm -f /data_persist/tpms/v3.count $D/starts.txt
mkdir /data_persist/tpms/v3.count
/jci/bds/bds
ck "no preload when the counter is unwritable" "grep -q 'pre=none' $D/starts.txt"
rmdir /data_persist/tpms/v3.count

echo "== a third start right after the second stops preloading"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
rm -rf /tmp/tpms; mkdir -p /tmp/tpms
T=1000
for i in 1 2 3 4; do
    TPMS_NOW=$T TPMS_WD1=9999 /jci/bds/bds
    T=`expr $T + 10`                         # straight back again
done
ck "two fast starts are still trusted" "[ \$(grep -c 'pre=/jci/bds/libtpms-v3.so' $D/starts.txt) = 2 ]"
ck "the third fast start runs stock" "[ \$(grep -c 'pre=none' $D/starts.txt) = 2 ]"
ck "the counter is parked out of range" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 100 ]"
ck "the reason is written down" "grep -q '^# wrapper: restarted' /tmp/tpms/v3.log"

echo "== a new boot does not look like a fast restart"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when
TPMS_NOW=1000 TPMS_WD1=9999 /jci/bds/bds
TPMS_NOW=1010 TPMS_WD1=9999 /jci/bds/bds
# Simulate /tmp being cleared at power-down. A marker left by the old
# wrapper on flash must not make the next boot disable the preload either.
rm -f /tmp/tpms/v3.when
echo 1000 > /data_persist/tpms/v3.when
TPMS_NOW=1020 TPMS_WD1=9999 /jci/bds/bds
ck "the first start of the next boot still preloads" "[ \$(grep -c 'pre=/jci/bds/libtpms-v3.so' $D/starts.txt) = 3 ]"
ck "the trial counter still bounds starts across boots" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 3 ]"

echo "== the watchdog takes the preload away from a wedged bds"
rm -f $D/starts.txt $D/wcenv.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD2=1 /jci/bds/bds
sleep 4
ck "a log that stopped growing disables the preload" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 99 ]"
ck "the watchdog says why" "grep -q '^# watchdog: no sign of life' /tmp/tpms/v3.log"
ck "the watchdog never inherited the preload" "! grep -q 'pre=/jci/bds/libtpms-v3.so' $D/wcenv.txt"

echo "== a library that is still working is left alone"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD2=3 /jci/bds/bds
( sleep 2; echo "2.0 # alive, state 3" >> /tmp/tpms/v3.log ) &
sleep 6
ck "a log that keeps growing keeps the preload" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 1 ]"

echo "== our own abort stands the watchdog down"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
rm -f /tmp/tpms/v3.pulse
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
echo "1.0 # ABORT the box did not answer ATT" >> /tmp/tpms/v3.log
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD2=1 /jci/bds/bds
sleep 4
ck "an abort is not mistaken for a wedged bds" \
   "[ \"\$(cat /data_persist/tpms/v3.count)\" = 1 ]"

echo "== a finished run is left alone"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
rm -f /tmp/tpms/v3.pulse
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
echo "1.0 # TPMS V3 RESULT: TYRE DATA READ FROM THE BOX" >> /tmp/tpms/v3.log
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD2=1 /jci/bds/bds
sleep 4
ck "a RESULT line stops the watchdog from acting" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 1 ]"

# Trip 13: the run ended by design, and bds stopped reading the radio at
# that same moment. After a RESULT the watchdog watches the pulse, which
# the library keeps rewriting only while bds keeps calling into it.
echo "== after the run, a bds that stopped calling in is caught"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
echo "88.3 # TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack (one exchange, stopped)" >> /tmp/tpms/v3.log
echo "ticks 30 ms 87749 state 6" > /tmp/tpms/v3.pulse
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD3=1 /jci/bds/bds
sleep 4
ck "a still pulse after the run disables the preload" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 99 ]"
ck "the watchdog says it was after the run" "grep -q '^# watchdog: bds stopped calling in after the run' /tmp/tpms/v3.log"

echo "== after the run, a pulse that keeps moving is left alone"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
echo "88.3 # TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack (one exchange, stopped)" >> /tmp/tpms/v3.log
echo "ticks 1" > /tmp/tpms/v3.pulse
( i=2; while [ $i -le 14 ]; do sleep 0.5; echo "ticks $i" > /tmp/tpms/v3.pulse; i=`expr $i + 1`; done ) &
PW=$!
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD3=1 /jci/bds/bds
sleep 5
ck "a moving pulse after the run keeps the preload" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 1 ]"
wait $PW 2>/dev/null
rm -f /data_persist/tpms/v3.count                # ends that watchdog's watch
sleep 2

echo "== after the run, a filter in pass-through is left alone"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
: > /tmp/tpms/v3.log
echo "0.1 comm bds.real" >> /tmp/tpms/v3.log
echo "50.0 # FILTER STOPPED, pass-through from here: read loop ran away" >> /tmp/tpms/v3.log
echo "50.0 # ABORT filter stopped" >> /tmp/tpms/v3.log
echo "ticks 9" > /tmp/tpms/v3.pulse
TPMS_NOW=500 TPMS_WD1=1 TPMS_WD3=1 /jci/bds/bds
sleep 4
ck "pass-through stops the after-run watch (it no longer ticks)" "[ \"\$(cat /data_persist/tpms/v3.count)\" = 1 ]"
rm -f /tmp/tpms/v3.pulse /data_persist/tpms/v3.count
sleep 2

# Trip 14b: the library writes only to /tmp now, and the wrapper's keeper
# - a process of its own, never bds - copies it to flash every TPMS_KEEP s
echo "== the keeper saves the live log to flash, from outside bds"
rm -f $D/starts.txt /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when
rm -f /data_persist/tpms/v3.log /data_persist/tpms/v3.pulse /tmp/tpms/v3.pulse
mkdir -p /tmp/tpms
printf '0.1 comm bds.real\n1.0 # TPMS V3 RESULT: TYRE DATA READ FROM THE BOX\n' > /tmp/tpms/v3.log
echo "ticks 3" > /tmp/tpms/v3.pulse
DRY_HOLD=12 TPMS_NOW=500 TPMS_WD1=9999 TPMS_KEEP=1 /jci/bds/bds &
HOLD=$!
sleep 3
ck "the keeper copies the log to flash" "cmp -s /tmp/tpms/v3.log /data_persist/tpms/v3.log"
ck "the keeper copies the pulse to flash" "cmp -s /tmp/tpms/v3.pulse /data_persist/tpms/v3.pulse"
echo "2.0 # alive, state 6" >> /tmp/tpms/v3.log
sleep 3
ck "the keeper keeps copying" "cmp -s /tmp/tpms/v3.log /data_persist/tpms/v3.log"
rm -f /data_persist/tpms/v3.count               # what "off" does first
sleep 2
echo "3.0 # after off" >> /tmp/tpms/v3.log
sleep 3
ck "the keeper stops once the counter is gone" "! grep -q 'after off' /data_persist/tpms/v3.log"
kill $HOLD 2>/dev/null; wait $HOLD 2>/dev/null
echo "== the keeper stops when its bds is gone"
rm -f /data_persist/tpms/v3.count /tmp/tpms/v3.when /data_persist/tpms/v3.when /data_persist/tpms/v3.log
printf '0.1 comm bds.real\n' > /tmp/tpms/v3.log
DRY_HOLD=2 TPMS_NOW=500 TPMS_WD1=9999 TPMS_KEEP=1 /jci/bds/bds
sleep 3
ck "a bds that is gone gets one last copy" "grep -q '^0.1 comm bds.real' /data_persist/tpms/v3.log"
echo "5.0 # after bds went" >> /tmp/tpms/v3.log
sleep 3
ck "and nothing after it" "! grep -q 'after bds went' /data_persist/tpms/v3.log"
ck "the library writes nothing to flash itself" "! grep -E 'define (LOG_DEFAULT|LOG_FALLBACK|PULSE_PATH|MUTE_PATH)' $REPO/tpms/v3/v3.c | grep -q data_persist"
rm -f /data_persist/tpms/v3.log /data_persist/tpms/v3.pulse /tmp/tpms/v3.pulse
rm -f /tmp/tpms/v3.log

echo "== off"
rm -f $D/starts.txt
$SH $D/stick/tpms-v3.sh off > $D/off.txt 2>&1
ck "bds restored byte for byte" "cmp -s /jci/bds/bds $D/bds.orig"
ck "bds.real removed" "[ ! -e /jci/bds/bds.real ]"
ck "preload removed" "[ ! -e /jci/bds/libtpms-v3.so ]"
ck "counter removed" "[ ! -e /data_persist/tpms/v3.count ]"
ck "mode marker removed" "[ ! -e /data_persist/tpms/v3.mode ]"
ck "backup folder removed" "[ ! -d $D/stick/tpms-v3-backup ]"
ck "report saved" "ls $D/stick/tpms-v3-*/report.txt > /dev/null 2>&1"
ck "the log was taken off the car" "[ ! -e /data_persist/tpms/v3.log ]"
ck "the restart marker is gone" "[ ! -e /tmp/tpms/v3.when ] && [ ! -e /data_persist/tpms/v3.when ]"
ck "status is stock again" "$SH $D/stick/tpms-v3.sh | grep -q 'state : stock'"

echo "== the cautious modes each set their own marker"
for m in scan connect norf; do
    case $m in norf) want=query ;; *) want=$m ;; esac
    rm -rf $D/stick/tpms-v3-* $D/starts.txt
    $SH $D/stick/tpms-v3.sh on-$m > /dev/null 2>&1
    ck "on-$m marks mode $want" "[ \"\$(cat /data_persist/tpms/v3.mode)\" = $want ]"
    /jci/bds/bds
    ck "on-$m reaches the library as $want" "grep -q 'stop=$want' $D/starts.txt"
    $SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
done

echo "== on-lecheck is the mode that changes nothing on the chip"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-lecheck > /dev/null 2>&1
ck "on-lecheck marks mode lecheck" \
   "[ \"\$(cat /data_persist/tpms/v3.mode)\" = lecheck ]"
/jci/bds/bds
ck "on-lecheck asks the queries only" "grep -q 'stop=query' $D/starts.txt"
ck "on-lecheck forbids touching LE host support" \
   "grep -q 'lehost=0' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== on-simul is the same run with the other LE parameter"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-simul > /dev/null 2>&1
ck "on-simul marks mode simul"    "[ \"\$(cat /data_persist/tpms/v3.mode)\" = simul ]"
/jci/bds/bds
ck "on-simul asks the queries only" "grep -q 'stop=query' $D/starts.txt"
ck "on-simul sets the second parameter" "grep -q 'simul=1' $D/starts.txt"
ck "on-simul still allows the write" "grep -q 'lehost=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the other modes leave the LE decision to the library's own default"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
/jci/bds/bds
ck "on does not set the LE knob" "grep -q 'lehost=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== a junk mode marker is ignored rather than passed on"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
echo "rm -rf /" > /data_persist/tpms/v3.mode
/jci/bds/bds
ck "junk mode not exported" "grep -q 'stop=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the car's error log is reported for THIS trip, not the last one"
# Trip 6's report printed trip 5's five bds crashes. The car's clock restarts
# at 1970 every boot, so they read as if they had just happened.
rm -rf $D/stick/tpms-v3-* /data_persist/log
mkdir -p /data_persist/log/error_logs
{ echo "00:01:27 bds.real: a crash from the PREVIOUS trip"
  echo "00:02:12 Service bds was not started during timeout (45000 ms)!"
  echo "00:02:28 bds: HCI Failure Event, aborting BDS"; } \
  > /data_persist/log/error_logs/err.txt
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
ck "arming records how long the error log is" \
   "[ -s /data_persist/tpms/v3.errmark ]"
echo "00:00:41 bds.real: THIS trip said something" \
  >> /data_persist/log/error_logs/err.txt
printf 'comm bds.real\n3.1 # ABORT the chip refused our command\n' \
  > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "this trip's error lines are reported" \
   "grep -q 'THIS trip said something' $D/stick/tpms-v3-*/report.txt"
ck "the previous trip's crashes are not" \
   "! grep -q 'PREVIOUS trip' $D/stick/tpms-v3-*/report.txt"
ck "the mark is cleaned up with everything else" \
   "[ ! -e /data_persist/tpms/v3.errmark ]"

echo "== a rotated error log is shown in full rather than skipped"
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
echo "00:00:09 bds.real: the log was rotated and this is all of it" \
  > /data_persist/log/error_logs/err.txt
printf 'comm bds.real\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "a shorter log than the mark is read from the start" \
   "grep -q 'the log was rotated' $D/stick/tpms-v3-*/report.txt"

echo "== without a mark the report says it cannot tell the boots apart"
rm -rf $D/stick/tpms-v3-*
printf 'comm bds.real\n' > /data_persist/tpms/v3.log
rm -f /data_persist/tpms/v3.errmark
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "the warning is printed instead" \
   "grep -q 'MAY INCLUDE EARLIER' $D/stick/tpms-v3-*/report.txt"
rm -rf /data_persist/log

echo "== the loader self-check is read, not just copied"
rm -rf $D/stick/tpms-v3-* /tmp/tpms; mkdir -p /tmp/tpms /data_persist/tpms
printf 'comm bds.real\n' > /data_persist/tpms/v3.log
printf 'Usage: dbus-send [--help]\n' > /tmp/tpms/ldcheck.txt
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "a quiet loader reads as clean" \
   "grep -q 'loader self-check: clean' $D/stick/tpms-v3-*/report.txt"
rm -rf $D/stick/tpms-v3-* /tmp/tpms; mkdir -p /tmp/tpms /data_persist/tpms
printf 'comm bds.real\n' > /data_persist/tpms/v3.log
printf 'libtpms-v3.so: cannot open shared object file\n' > /tmp/tpms/ldcheck.txt
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "a complaining loader is called out" \
   "grep -q 'THE LOADER COMPLAINED' $D/stick/tpms-v3-*/report.txt"
rm -rf /tmp/tpms; mkdir -p /tmp/tpms

echo "== the verdict lines a real log would produce"
run_verdict() {
    rm -rf $D/stick/tpms-v3-* /tmp/tpms
    mkdir -p /tmp/tpms /data_persist/tpms
    printf '%s\n' "$1" > /data_persist/tpms/v3.log
    $SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
    grep -q "$2" $D/stick/tpms-v3-*/report.txt
}
ck "tyre data reads as success" \
   "run_verdict 'comm bds.real
3.0 N 55 aa 00 11 17 17 16 17
3.1 # TPMS V3 RESULT: TYRE DATA READ FROM THE BOX' 'IT WORKS'"
ck "connected but silent explains the phone app" \
   "run_verdict 'comm bds.real
3.1 # TPMS V3 RESULT: connected and set up, but no frames came' 'accepts one connection'"
ck "seen but not connected is reported" \
   "run_verdict 'comm bds.real
3.1 # TPMS V3 RESULT: THE BOX WAS SEEN (stopped before connecting)' 'box was seen'"
ck "scanned but not seen is reported" \
   "run_verdict 'comm bds.real
3.1 # TPMS V3 RESULT: scanning finished, the box was not seen' 'was not seen'"
ck "no-radio mode is reported" \
   "run_verdict 'comm bds.real
3.1 # TPMS V3 RESULT: LE REACHABLE (stopped after the queries)' 'answered every LE question'"
ck "a chip that refuses LE is explained" \
   "run_verdict 'comm bds.real
3.0 # LE host support bit: 0
3.1 # 0x0C on an LE command means the chip has LE switched off for the host - see TPMS_V3_LEHOST
3.2 # ABORT the chip refused our command' 'refuses LE while LE is switched off'"
ck "a refusal with LE on does not blame the host bit"    "run_verdict 'comm bds.real
3.0 # LE host support bit: 1
3.1 # 0x0C on an LE command with LE host support ON: not the host bit - this command, in this state
3.2 # ABORT the chip refused our command' 'LE is ON, and the chip refused'"
ck "a chip that does not support the command at all is explained"    "run_verdict 'comm bds.real
3.0 # chip LE command bits 24-31: 00 00 00 00 00 00 00 00
3.1 # 0x11 means the chip does not support that command, or not that value of the parameter
3.2 # 0x11 on Write LE Host Support: this chip will not be talked into LE - see the command bits logged above
3.3 # ABORT the chip refused our command' 'does not support'"
ck "that verdict says both parameter values were refused"    "run_verdict 'comm bds.real
3.2 # 0x11 on Write LE Host Support: this chip will not be talked into LE - see the command bits logged above' 'BOTH legal values'"
ck "a chip that will not switch LE on is explained" \
   "run_verdict 'comm bds.real
3.0 # chip LE command bits 24-31: 00 00 00 00 00 00 00 00
3.1 # ABORT the chip would not switch LE host support on' 'would not switch LE on'"
ck "the LE answers are quoted in the report" \
   "run_verdict 'comm bds.real
3.0 # page 1 of the chip features: 01 01 01 00 00 00 00 00 00 00
3.1 # LE host support bit: 1
3.2 # TPMS V3 RESULT: LE REACHABLE (stopped after the queries)' 'LE host support bit: 1'"
ck "a command that could not be written is explained"    "run_verdict 'comm bds.real
3.0 # command written
3.1 # ABORT our command could not be written in time' 'would not take a command'"
ck "a log that had to move is called out"    "run_verdict 'comm bds.real
3.0 # log moved here: the first log stopped taking writes' 'log had to move'"
ck "the fd mode and the write breadcrumbs are quoted"    "run_verdict 'comm bds.real
3.0 # bds reads this fd blocking
3.1 # command written
3.2 # TPMS V3 RESULT: LE REACHABLE (stopped after the queries)' 'reads this fd blocking'"
ck "an abort is reported with its reason" \
   "run_verdict 'comm bds.real
3.1 # ABORT the box did not answer ATT' 'Stopped early on purpose'"
ck "a boot without bds is reported" "run_verdict 'comm dbus-send' 'never ran inside bds'"

echo "== on-simul asks the one question first, on its own"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-simul > /dev/null 2>&1
/jci/bds/bds
ck "on-simul still sets the second parameter" "grep -q 'simul=1' $D/starts.txt"
ck "on-simul asks the write first" "grep -q 'first=1' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
rm -f $D/starts.txt
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
/jci/bds/bds
ck "the other modes do not ask the write first" "grep -q 'first=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== on-vsle asks for TI's LE Enable and changes no files"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-vsle > /dev/null 2>&1
/jci/bds/bds
ck "on-vsle turns the vendor-command probe on" "grep -q 'TPMS_V3_VSLE' $D/stick/tpms-v3.sh"
ck "on-vsle only asks the chip" "grep -q 'stop=query' $D/starts.txt"
ck "on-vsle stages no service pack" "[ ! -f /data_persist/tpms/ble.bts ]"
ck "on-vsle needs no .bts on the stick" "[ ! -f $D/stick/TI128x-INIT-BLE.bts ]"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the report quotes the vendor-command answer"
rm -rf $D/stick/tpms-v3-* /data_persist/tpms/v3.log
mkdir -p /data_persist/tpms
printf 'comm bds.real\n3.0 # asking the chip for TI LE Enable (0xFD5B 01 01)\n3.1 # the chip ACCEPTED TI LE Enable - the command is real on this ROM\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "an accepted LE Enable is reported" \
   "grep -q 'ACCEPTED TI' $D/stick/tpms-v3-*/report.txt"

echo "== on-vsleall goes all the way with no file changed"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-vsleall > /dev/null 2>&1
/jci/bds/bds
ck "on-vsleall runs the whole chain" "grep -q 'stop=all' $D/starts.txt"
ck "on-vsleall still asks for LE Enable" "grep -q 'vsleall' $D/stick/tpms-v3.sh"
ck "on-vsleall stages no service pack" "[ ! -f /data_persist/tpms/ble.bts ]"
ck "on-vsleall leaves the bts path unset" "grep -q 'bts=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the BLE service pack: arming refuses anything but a real splice"
# This is the check that protects a whole drive. Trips 7, 9 and 10 were spent
# on runs that could not say what they had tested; an on-bts trip armed with
# a missing or truncated splice would load Mazda's own pack, get 0x11 again
# and look exactly like trip 8.
BTS=$D/stick/TI128x-INIT-BLE.bts
rm -f "$BTS"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-bts > $D/btsout.txt 2>&1
ck "on-bts refuses to arm with no spliced pack" "grep -q 'missing next to this script' $D/btsout.txt"
ck "a refused on-bts leaves bds stock" "cmp -s /jci/bds/bds $D/bds.orig"
ck "a refused on-bts stages nothing" "[ ! -f /data_persist/tpms/ble.bts ]"

printf 'NOTBTSB' > "$BTS"
$SH $D/stick/tpms-v3.sh on-bts > $D/btsout.txt 2>&1
ck "on-bts refuses a file that is not a BTS script" "grep -q 'not a BTS script' $D/btsout.txt"
ck "a bad magic leaves bds stock" "cmp -s /jci/bds/bds $D/bds.orig"

{ printf 'BTSB'; dd if=/dev/zero bs=1024 count=2 2>/dev/null; } > "$BTS"
$SH $D/stick/tpms-v3.sh on-bts > $D/btsout.txt 2>&1
ck "on-bts refuses a truncated splice" "grep -q 'too small' $D/btsout.txt"
ck "a truncated splice leaves bds stock" "cmp -s /jci/bds/bds $D/bds.orig"

echo "== the BLE service pack reaches the library, and only in the bts modes"
{ printf 'BTSB'; dd if=/dev/zero bs=1024 count=45 2>/dev/null; } > "$BTS"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-bts > $D/btsout.txt 2>&1
ck "on-bts arms" "grep -q 'armed for the next boot' $D/btsout.txt"
ck "on-bts warns not to make a phone call" "grep -q 'DO NOT MAKE A PHONE CALL' $D/btsout.txt"
ck "the spliced pack is staged off the rootfs" "[ -f /data_persist/tpms/ble.bts ]"
ck "the staged pack is byte for byte the one on the stick" "cmp -s $BTS /data_persist/tpms/ble.bts"
ck "nothing extra was put in /jci/bds" "[ ! -f /jci/bds/TI128x-INIT-BLE.bts ]"
/jci/bds/bds
ck "the library is told where the spliced pack is" "grep -q 'bts=/data_persist/tpms/ble.bts' $D/starts.txt"
ck "on-bts runs the whole chain" "grep -q 'stop=all' $D/starts.txt"
ck "on-bts stays connected, as the install will" "grep -q 'runms=0 rounds=0' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "off removes the staged pack" "[ ! -f /data_persist/tpms/ble.bts ]"

rm -f $D/starts.txt
$SH $D/stick/tpms-v3.sh on-btsask > /dev/null 2>&1
/jci/bds/bds
ck "on-btsask also loads the pack" "grep -q 'bts=/data_persist/tpms/ble.bts' $D/starts.txt"
ck "on-btsask only asks the chip" "grep -q 'stop=query' $D/starts.txt"
ck "only on-bts changes the read time" "grep -q 'runms=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

rm -f $D/starts.txt
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
/jci/bds/bds
ck "the ordinary modes do not load the pack" "grep -q 'bts=none' $D/starts.txt"
ck "the ordinary modes stage nothing" "[ ! -f /data_persist/tpms/ble.bts ]"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the report always says whether the splice was actually used"
rm -rf $D/stick/tpms-v3-* /tmp/tpms /data_persist/tpms/v3.log
mkdir -p /tmp/tpms /data_persist/tpms
printf 'comm bds.real\n# bts swap armed: /data_persist/tpms/ble.bts\n# bts swap: bds is reading /data_persist/tpms/ble.bts\n# Write LE Host Support ACCEPTED with the spliced service pack - the BLE add-on took\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "a served splice is reported as tested" \
   "grep -q 'bds DID read the spliced pack' $D/stick/tpms-v3-*/report.txt"

rm -rf $D/stick/tpms-v3-* /data_persist/tpms/v3.log
printf 'comm bds.real\n# bts swap armed: /data_persist/tpms/ble.bts\n3.0 A 04 0e 04 01 6d 0c 11\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "an armed but unused splice is called out, not glossed over" \
   "grep -q 'ARMED BUT NEVER USED' $D/stick/tpms-v3-*/report.txt"

rm -rf $D/stick/tpms-v3-* /data_persist/tpms/v3.log
printf 'comm bds.real\n# bts swap: bds is reading /data_persist/tpms/ble.bts\n# wbs patch opened: the BLE core RAM is being reused\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "a wideband call that ended the test is explained" \
   "grep -q 'A phone call ends this test' $D/stick/tpms-v3-*/report.txt"
rm -f "$BTS"

echo "== on-hci: the kernel's own stack, and no preload of ours at all"
# The one thing this mode must never do is leave our library inside bds: it
# does not use the library at all, and a preload that slipped through would
# put us back inside the process this route exists to stay out of.
# on-hci is given the SPLICE now (9 Oct 2026), not TI's raw pack: TI's ends
# with 0xFD0C eHCILL, which is what stopped the chip answering on the car.
FW=$D/stick/TI128x-INIT-BLE.bts
rm -f "$FW"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-hci > $D/hciout.txt 2>&1
ck "on-hci refuses to arm without the spliced pack" "grep -q 'TI128x-INIT-BLE.bts missing' $D/hciout.txt"
ck "a refused on-hci leaves bds stock" "cmp -s /jci/bds/bds $D/bds.orig"
ck "a refused on-hci stages nothing" "[ ! -f /data_persist/tpms/ble-fw.bts ]"

printf 'NOTBTSB' > "$FW"
$SH $D/stick/tpms-v3.sh on-hci > $D/hciout.txt 2>&1
ck "on-hci refuses a file that is not a BTS script" "grep -q 'not a BTS script' $D/hciout.txt"

{ printf 'BTSB'; dd if=/dev/zero bs=1024 count=10 2>/dev/null; } > "$FW"
$SH $D/stick/tpms-v3.sh on-hci > $D/hciout.txt 2>&1
ck "on-hci refuses a pack too small to carry the BLE block" "grep -q 'looks too small' $D/hciout.txt"
ck "a refused pack leaves bds stock" "cmp -s /jci/bds/bds $D/bds.orig"

{ printf 'BTSB'; dd if=/dev/zero bs=1024 count=53 2>/dev/null; } > "$FW"
rm -rf $D/stick/tpms-v3-* $D/starts.txt
$SH $D/stick/tpms-v3.sh on-hci > $D/hciout.txt 2>&1
ck "on-hci arms" "grep -q 'armed for the next boot' $D/hciout.txt"
ck "the mode marker says hci" "[ \"\$(cat /data_persist/tpms/v3.mode)\" = hci ]"
ck "the probe is staged off the rootfs" "[ -f /data_persist/tpms/hci-probe.sh ]"
ck "the staged probe matches the stick" "cmp -s $D/stick/tpms-hci-probe.sh /data_persist/tpms/hci-probe.sh"
ck "the spliced pack is staged off the rootfs" "[ -f /data_persist/tpms/ble-fw.bts ]"
ck "the staged pack is byte for byte the one on the stick" "cmp -s $FW /data_persist/tpms/ble-fw.bts"
ck "nothing extra was put in /jci/bds" "[ ! -f /jci/bds/TI128x-INIT-BLE.bts ]"

/jci/bds/bds
ck "on-hci starts bds with NO preload" "grep -q 'pre=none' $D/starts.txt"
ck "on-hci tells the library nothing, because it does not run" "grep -q 'stop=none' $D/starts.txt"
ck "the probe ran" "[ -f /data_persist/tpms/hci.log ]"
ck "the probe says what it was asked to do" "grep -q 'tpms-hci-probe' /data_persist/tpms/hci.log"
ck "the probe gave the radio back rather than improvising" "grep -q 'leaving the radio to bds' /data_persist/tpms/hci.log"
ck "bds still started after the probe gave up" "[ \$(grep -c 'pre=none' $D/starts.txt) = 1 ]"

# A retry means the start before it went wrong. The radio must then simply be
# bds's, so the probe runs on the first start and never again.
rm -f /data_persist/tpms/hci.log
/jci/bds/bds
ck "the probe does not run again on a retry" "[ ! -f /data_persist/tpms/hci.log ]"
ck "a retry still starts bds clean" "[ \$(grep -c 'pre=none' $D/starts.txt) = 2 ]"

$SH $D/stick/tpms-v3.sh off > $D/hcioff.txt 2>&1
ck "off removes the staged probe" "[ ! -f /data_persist/tpms/hci-probe.sh ]"
ck "off removes the spliced pack" "[ ! -f /data_persist/tpms/ble-fw.bts ]"
ck "off restores bds byte for byte" "cmp -s /jci/bds/bds $D/bds.orig"

rm -f $D/starts.txt
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
/jci/bds/bds
ck "the ordinary modes stage no probe" "[ ! -f /data_persist/tpms/hci-probe.sh ]"
ck "the ordinary modes stage no probe pack" "[ ! -f /data_persist/tpms/ble-fw.bts ]"
ck "the ordinary modes still preload" "grep -q 'pre=/jci/bds/libtpms-v3.so' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the report carries the chip's answer to the patch writes"
# The route's one open question splits in two, and this is the measurable
# half: a spliced boot that reports 185 accepted writes has proved the radio
# took the BLE block, whatever LE does next.
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > /dev/null 2>&1
printf 'comm bds.real
# bts swap: bds is reading /data_persist/tpms/ble.bts
# service pack writes the chip ACCEPTED: 185
# service pack writes refused: 0
# that is the spliced pack.s count - the BLE block was downloaded
' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "the accepted count reaches the report" "grep -q 'writes the chip ACCEPTED: 185' ${R}report.txt"
ck "the report says which pack that count belongs to" "grep -q 'spliced pack' ${R}report.txt"

rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > /dev/null 2>&1
printf 'comm bds.real
# service pack writes the chip ACCEPTED: 130
# service pack writes refused: 55
# first refusal was write number 131
#   with status 18
' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "a partial refusal is reported, not rounded off" "grep -q 'writes refused: 55' ${R}report.txt"
ck "the first refusal is named with its status" "grep -q 'with status 18' ${R}report.txt"

rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > /dev/null 2>&1
printf 'comm bds.real
# bts swap armed: /data_persist/tpms/ble.bts
' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "no count at all is said out loud rather than left blank" "grep -q 'no count - the library saw no patch writes' ${R}report.txt"

# the pulse carries the same counters, for a log that went mute first
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > /dev/null 2>&1
printf 'comm bds.real\n' > /data_persist/tpms/v3.log
printf 'ticks 9 ms 20000 state 0 step 3 active 0 armed 0 pack ok 188 bad 0\n' > /data_persist/tpms/v3.pulse
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "a count missing from the log is read off the pulse" "grep -q 'from the pulse file: pack ok 188 bad 0' ${R}report.txt"

echo "== on-btsone: the pack, then the one question, then nothing"
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-btsone > $D/btsout.txt 2>&1
ck "on-btsone arms" "grep -q 'armed for the next boot (mode: btsone)' $D/btsout.txt"
ck "on-btsone stages the pack" "cmp -s /data_persist/tpms/ble.bts $BTS"
ck "on-btsone says no phone calls" "grep -q 'NO phone calls' $D/btsout.txt"
rm -f $D/starts.txt
TPMS_NOW=100 TPMS_WD1=9999 /jci/bds/bds -interface dbus -wcp
ck "on-btsone hands bds the pack" "grep -q 'bts=/data_persist/tpms/ble.bts' $D/starts.txt"
ck "on-btsone asks only" "grep -q 'stop=query' $D/starts.txt"
ck "on-btsone asks the write first" "grep -q 'first=1' $D/starts.txt"
ck "on-btsone stops after one answer" "grep -q 'oneshot=1' $D/starts.txt"
mkdir -p /tmp/tpms
printf 'comm bds.real
1.000 # bts swap: bds is reading /data_persist/tpms/ble.bts
33.000 # init reply fd5b status 00 (LE Enable, inside the pack)
33.100 # init reply 0c03 status 00 (HCI_Reset)
88.300 # Write LE Host Support ACCEPTED with the spliced service pack - the BLE add-on took
88.300 # TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack (one exchange, stopped)
' > /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/st4.txt 2>&1
ck "the in-car check shows the LE answer" "grep -q 'LE    : Write LE Host Support ACCEPTED' $D/st4.txt"
ck "the in-car check shows the result" "grep -q 'result: # TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED' $D/st4.txt"
ck "the in-car check shows the pack's own LE Enable answer" "grep -q 'init  : init reply fd5b status 00' $D/st4.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "a yes with the pack is reported as the answer" "grep -q 'YES: with the BLE pack loaded, the chip ACCEPTS' ${R}report.txt"
ck "the report lists the init script's vendor replies" "grep -q 'init reply 0c03 status 00 (HCI_Reset)' ${R}report.txt"
ck "a log silent after the result is called out (trip 13)" "grep -q 'NONE after the run: bds stopped reading the radio' ${R}report.txt"
ck "on-btsone off restores bds" "cmp -s /jci/bds/bds $D/bds.orig"
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-btsone > /dev/null 2>&1
mkdir -p /tmp/tpms
printf 'comm bds.real
1.000 # bts swap: bds is reading /data_persist/tpms/ble.bts
88.300 # 0x11 on Write LE Host Support: this chip will not be talked into LE - see the command bits logged above
88.300 # ...and it was refused WITH the spliced service pack loaded: the BLE add-on did not take
88.300 # ABORT the chip refused our command
' > /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "a no with the pack is the new answer, not trips 8 and 11" "grep -q 'STILL refuses LE' ${R}report.txt"
ck "a missing LE Enable reply is said out loud" "grep -q 'no reply to the pack.s LE Enable' ${R}report.txt"

echo "== 0x11 after the BLE pack is a new answer, not trips 8 and 11 again"
REFUSE='12.000 # 0x11 on Write LE Host Support: this chip will not be talked into LE - see the command bits logged above'
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > /dev/null 2>&1
mkdir -p /tmp/tpms
printf 'comm bds.real\n1.000 # bts swap: bds is reading /data_persist/tpms/ble.bts\n%s\n' "$REFUSE" > /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "swap used + 0x11: says the chip still refuses with the pack loaded" "grep -q 'STILL refuses LE' ${R}report.txt"
ck "swap used + 0x11: does not repeat the old verdict" "! grep -q 'Settled on trips 8 and 11' ${R}report.txt"
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > /dev/null 2>&1
mkdir -p /tmp/tpms
printf 'comm bds.real\n1.000 # bts swap armed: /data_persist/tpms/ble.bts\n%s\n' "$REFUSE" > /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "bts mode, swap unused + 0x11: says the pack was not read" "grep -q 'did NOT read the BLE pack' ${R}report.txt"
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
mkdir -p /tmp/tpms
printf 'comm bds.real\n%s\n' "$REFUSE" > /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "a non-bts 0x11 keeps the old verdict" "grep -q 'Settled on trips 8 and 11' ${R}report.txt"

echo "== the in-car check catches a missed power-down on the spot"
# 9 Oct 2026: armed, never powered down, and nobody knew until home.
printf '#!/bin/sh\ncat /tmp/v3dry/ps.txt 2>/dev/null\n' > $D/bin/ps
chmod 755 $D/bin/ps
TPMS_PS=$D/bin/ps; export TPMS_PS
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-bts > $D/btsout.txt 2>&1
ck "on-bts tells the owner to run the check" "grep -q 'running as bds.real' $D/btsout.txt"
ck "on-bts no longer asks for a phone call" "! grep -q 'A phone call' $D/btsout.txt"
ck "on-bts says no phone calls in the drive step" "grep -q 'NO phone calls' $D/btsout.txt"
echo ' 1885 cmu        0:02 {BdsMainThread} /jci/bds/bds -interface dbus -wcp' > $D/ps.txt
$SH $D/stick/tpms-v3.sh > $D/st2.txt 2>&1
ck "plain bds after arming: NOT RESTARTED" "grep -q 'NOT RESTARTED' $D/st2.txt"
echo ' 1858 cmu        0:05 {BdsMainThread} /jci/bds/bds.real -interface dbus -wcp' > $D/ps.txt
mkdir -p /tmp/tpms
printf 'comm bds.real\n1.000 # bts swap: bds is reading /data_persist/tpms/ble.bts\n3.000 # service pack writes the chip ACCEPTED: 188\n3.000 # service pack writes refused: 0\n' > /tmp/tpms/v3.log
printf 'ticks 9 ms 20000 state 0 step 3 active 1 armed 0 pack ok 188 bad 0\n' > /tmp/tpms/v3.pulse
$SH $D/stick/tpms-v3.sh > $D/st3.txt 2>&1
ck "bds.real after arming: says the wrapper ran" "grep -q 'running as bds.real - the wrapper ran' $D/st3.txt"
ck "bds.real after arming: no false alarm" "! grep -q 'NOT RESTARTED' $D/st3.txt"
ck "the check shows the pack count live" "grep -q 'pack  : service pack writes the chip ACCEPTED: 188' $D/st3.txt"
ck "the check shows the swap" "grep -q 'pack  : bts swap: bds is reading' $D/st3.txt"
ck "the check shows the pulse" "grep -q 'pulse : ticks 9' $D/st3.txt"
ck "no after-run line before there is a result" "! grep -q 'after :' $D/st3.txt"
ck "the check counts error-log lines since arming" "grep -q 'errors: 0 bds lines' $D/st3.txt"
# trip 14b: sm's start timeout was in the error log and only seen at home
mkdir -p /data_persist/log/error_logs
echo '00:01:06.989 SM[265] Error (sm.cpp:490 sm_HandleSvcStartedTimeout) Service bds [pid:1491][idx:62] was not started during timeout (45000 ms)!' > /data_persist/log/error_logs/dry-sm.log
$SH $D/stick/tpms-v3.sh > $D/st3b.txt 2>&1
ck "the check shows a bds start timeout on the spot" "grep -q 'errors: 1 bds lines .* 1 start timeouts' $D/st3b.txt"
rm -f /data_persist/log/error_logs/dry-sm.log
# the values themselves, decoded, so the owner needs no second command
cp /tmp/tpms/v3.log $D/keep.log
printf '5.0 N 55 aa 00 00 ff ff ff ff 15\n5.1 N 55 aa 77 88 00 00 00 00 00\n' >> /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/st3c.txt 2>&1
ck "the check says when the box has heard no sensor" "grep -q 'tyres : FL -- FR -- RL -- RR -- bar, -- -- -- -- C' $D/st3c.txt"
printf '6.0 N 55 aa 00 11 17 18 ff 19 a0\n6.1 N 55 aa 77 88 1e 1f 00 21 86\n' >> /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/st3c.txt 2>&1
ck "the check shows the tyres decoded" "grep -q 'tyres : FL 2.3 FR 2.4 RL -- RR 2.5 bar, 30 31 -- 33 C' $D/st3c.txt"
ck "a run that ends counts its frames plainly" "grep -q 'frames: [0-9]* from the box' $D/st3c.txt"
# a run that stays: frames are changes, and the link's state is said
printf '7.0 # stay connected for good (frames logged on change): 1\n7.1 # connected, handle 1025\n7.2 # the link to the box is down\n7.3 # looking for the box again, time 1\n7.4 # connected, handle 1025\n' >> /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/st3c.txt 2>&1
ck "a run that stays counts changes of value" "grep -q 'frames: [0-9]* changes of value' $D/st3c.txt"
ck "a run that stays shows the link and how often it was looked for" "grep -q 'link  : connected, handle 1025 (looked again 1 times)' $D/st3c.txt"
cp $D/keep.log /tmp/tpms/v3.log
# trip 13: the answer came and bds stopped reading the radio at that moment
printf '88.367 # TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack (one exchange, stopped)\n98.4 # alive, state 6\n108.4 # alive, state 6\n118.4 # alive, state 6\n' >> /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/st4.txt 2>&1
ck "the check counts the alive lines since the result" "grep -q 'after : 3 alive lines since the run ended' $D/st4.txt"
ck "the check shows the last alive line against the uptime" "grep -q 'alive : 3 lines, the last at 118.4 s, now [0-9.]* s' $D/st4.txt"
# trip 14: the check's lines scrolled off under the mode list, and an ABORT
# (no RESULT line) left nothing on screen to say why
ck "the check does not print the mode list" "! grep -q 'on-scan    =' $D/st4.txt"
ck "the check points at log and help" "grep -q 'more: sh .* log' $D/st4.txt"
$SH $D/stick/tpms-v3.sh help > $D/st5.txt 2>&1
ck "help prints the mode list" "grep -q 'on-scan    =' $D/st5.txt"
ck "help lists the log command" "grep -q 'log        =' $D/st5.txt"
printf '89.775 # reply status not zero: 12
89.776 # ABORT the chip refused our command
99.8 # alive, state 7
' >> /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/st6.txt 2>&1
ck "the check shows the refused status" "grep -q 'status: reply status not zero: 12' $D/st6.txt"
ck "the check shows the abort" "grep -q 'abort : ABORT the chip refused our command' $D/st6.txt"
$SH $D/stick/tpms-v3.sh log > $D/st7.txt 2>&1
ck "log prints the log's last lines" "grep -q '99.8 # alive, state 7' $D/st7.txt"
ck "log prints 12 lines by default" "[ \$(wc -l < $D/st7.txt) -le 12 ]"
$SH $D/stick/tpms-v3.sh log 2 > $D/st8.txt 2>&1
ck "log takes a line count" "[ \$(wc -l < $D/st8.txt) -eq 2 ]"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
unset TPMS_PS
rm -f $D/bin/ps $D/ps.txt
rm -f "$BTS"

echo "== the probe cannot outlast the service manager's patience"
# Trip 5 measured sm waiting about 45 s for /tmp/bds_ready_flag before it
# kills and restarts, and bds has reset_board="yes" retry_count="30". A probe
# that overran that could leave hciattach on the port while thirty bds starts
# failed at it, which is the bootloop the first rule forbids.
P=$REPO/tpms/tools/tpms-hci-probe.sh
ck "the whole probe is capped well under sm's 45 s" "[ \$(sed -n 's/^CAP=\${TPMS_HCI_CAP:-\([0-9]*\)}.*/\1/p' $P) -le 35 ]"
ck "each attach try is short enough for two of them" "[ \$(sed -n 's/^AWAIT=\${TPMS_HCI_AWAIT:-\([0-9]*\)}.*/\1/p' $P) -le 10 ]"
ck "the scan fits in the budget too" "[ \$(sed -n 's/^SCAN=\${TPMS_HCI_SCAN:-\([0-9]*\)}.*/\1/p' $P) -le 12 ]"
ck "a signal hands the radio back instead of dropping it" "grep -q \"trap 'log .*finish; exit 0' TERM INT HUP\" $P"
ck "the killer notices a wrapper that was killed" "grep -q 'kill -0 \$ME' $P"
ck "the killer stops as soon as the probe is done" "[ \$(grep -c 'hci.done\" ] && exit 0' $P) -ge 2 ]"
ck "the probe says how much of its budget it used" "grep -q 'of its .*budget' $P"

echo "== one boot asks the question AND runs its own control"
# Three cycles was my bad organising: the car's own pack is only a control,
# and a control is only wanted when the real test failed. So the probe falls
# back to it inside the same boot, which costs nothing in the branch where
# TI's pack answered.
ck "the staged pack is bound before any attach" "grep -q 'bind_fw && HAVE_FW=1' $P"
ck "an attempt counts only when hci0 comes UP" "grep -q 'bringup && return 0' $P"
ck "the UP wait is bounded" "[ \$(sed -n 's/^UPWAIT=\${TPMS_HCI_UPWAIT:-\([0-9]*\)}.*/\1/p' $P) -le 10 ]"
ck "a node that never comes up is NOT reported as an LE answer" "grep -q 'HCI0 WILL NOT INIT' $P"
ck "and it says so in as many words" "grep -q 'NOTHING HERE SAYS ANYTHING ABOUT LE' $P"
ck "the control runs in the same boot when TI's pack fails" "grep -q \"the control, in this same boot\" $P"
ck "the control unbinds TI's pack first" "grep -q 'unbind_fw' $P"
ck "an attempt checks the budget before it starts" "grep -q 'TRY_COST' $P"
ck "the budget is consulted in more than one place" "[ \$(grep -c 'left\`' $P) -ge 3 ]"
ck "the scan is trimmed to what is left, not fixed" "grep -q 'S=\`expr .*left.* - 4\`' $P"
ck "the report says which pack hci0 came up on" "grep -q 'the pack behind hci0' $P"
ck "a control-only success is called out, not reported as the real test" "grep -q \"CAR.S OWN pack after TI\" $P"
ck "no-hci0-at-all says it proves nothing about the BLE block" "grep -q 'says anything about the BLE block' $P"

echo "== on-hcibase is the same run with the car's own pack"
# Without this baseline a failed attach with TI's pack loaded would be two
# answers at once: "the pack is rejected" and "hciattach never works here".
rm -f "$FW" $D/starts.txt
rm -rf $D/stick/tpms-v3-*
$SH $D/stick/tpms-v3.sh on-hcibase > $D/hciout.txt 2>&1
ck "on-hcibase arms with no TI pack on the stick" "grep -q 'armed for the next boot' $D/hciout.txt"
ck "on-hcibase stages the probe" "[ -f /data_persist/tpms/hci-probe.sh ]"
ck "on-hcibase stages no firmware at all" "[ ! -f /data_persist/tpms/ble-fw.bts ]"
/jci/bds/bds
ck "on-hcibase runs the probe" "[ -f /data_persist/tpms/hci.log ]"
ck "on-hcibase preloads nothing either" "grep -q 'pre=none' $D/starts.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== the off report carries the probe's own log"
rm -rf $D/stick/tpms-v3-*
{ printf 'BTSB'; dd if=/dev/zero bs=1024 count=53 2>/dev/null; } > "$FW"
$SH $D/stick/tpms-v3.sh on-hci > /dev/null 2>&1
printf '=== tpms-hci-probe ===
hci0 appeared after 3s
LE states readable: yes
RESULT: LE WORKS. The scan saw the THACO box at 48:A3:BD:11:22:33.
' > /data_persist/tpms/hci.log
echo 48:A3:BD:11:22:33 > /data_persist/tpms/hci.box
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
R=`ls -d $D/stick/tpms-v3-*/ 2>/dev/null | tail -1`
ck "the probe log is kept" "[ -f \"${R}hci.log\" ]"
ck "the verdict reaches the report" "grep -q 'RESULT: LE WORKS' ${R}report.txt"
ck "the report says where the box was seen" "grep -q 'box seen at: 48:A3:BD:11:22:33' ${R}report.txt"
rm -f "$FW"

echo "== the pulse file and the mute marker are collected and explained"
rm -rf $D/stick/tpms-v3-* /tmp/tpms /data_persist/tpms/v3.log
mkdir -p /tmp/tpms /data_persist/tpms
printf 'comm bds.real\n3.0 # it went quiet here\n' > /data_persist/tpms/v3.log
printf 'ticks 97 ms 184000 state 0 step 3 active 1 armed 0\n' \
  > /data_persist/tpms/v3.pulse
printf 'the log stopped taking writes\n' > /data_persist/tpms/v3.mute
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "the pulse is quoted in the report" \
   "grep -q 'ticks 97' $D/stick/tpms-v3-*/report.txt"
ck "the pulse file is kept" "ls $D/stick/tpms-v3-*/v3.pulse > /dev/null 2>&1"
ck "a mute log is called out as mute, not stopped" \
   "grep -q 'went mute, it did not stop' $D/stick/tpms-v3-*/report.txt"
ck "the pulse and marker are cleaned off the car" \
   "[ ! -e /data_persist/tpms/v3.pulse ] && [ ! -e /data_persist/tpms/v3.mute ]"
printf x > /data_persist/tpms/v3.pulse
$SH $D/stick/tpms-v3.sh on > /dev/null 2>&1
ck "arming clears a stale pulse" "[ ! -e /data_persist/tpms/v3.pulse ]"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1

echo "== a log in two halves is collected whole"
# Trip 9: the library moved to a second file when the first stopped taking
# writes, and only the dead half was collected, so the evidence was lost.
rm -rf $D/stick/tpms-v3-* /tmp/tpms /data_persist/tpms/v3.log
mkdir -p /tmp/tpms /data_persist/tpms
printf 'comm bds.real
3.0 # the first half
'   > /tmp/tpms/v3.log
printf '# log moved here: the first log stopped taking writes
3.9 # TPMS V3 RESULT: LE REACHABLE (stopped after the queries)
'   > /tmp/tpms/v3b.log
printf 'comm bds.real\n2.0 # a stale copy on flash\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "the first half is in the report"    "grep -q 'the first half' $D/stick/tpms-v3-*/v3.log"
ck "the second half is too"    "grep -q 'log moved here' $D/stick/tpms-v3-*/v3.log"
ck "the live log wins over the copy on flash"    "! grep -q 'stale copy' $D/stick/tpms-v3-*/v3.log"
ck "the report says the log moved"    "grep -q 'two halves' $D/stick/tpms-v3-*/report.txt"
ck "the verdict comes from the half that has it"    "grep -q 'answered every LE question' $D/stick/tpms-v3-*/report.txt"
ck "both car-side logs are removed"    "[ ! -e /data_persist/tpms/v3.log ] && [ ! -e /tmp/tpms/v3.log ] && [ ! -e /tmp/tpms/v3b.log ]"
ck "the collected copy survives" "[ -s \"\$(echo $D/stick/tpms-v3-*/v3.log)\" ]"
ck "the report says how much room is left"    "grep -q 'space left where the log goes' $D/stick/tpms-v3-*/report.txt"

echo "== after a power cycle the copy on flash is read"
rm -rf $D/stick/tpms-v3-* /tmp/tpms /data_persist/tpms/v3.log
mkdir -p /tmp/tpms /data_persist/tpms
printf 'comm bds.real\n3.1 # TPMS V3 RESULT: TYRE DATA READ FROM THE BOX\n' > /data_persist/tpms/v3.log
echo "ticks 5 ms 9000 state 6 step 14 active 1 armed 0 pack ok 188 bad 0" > /data_persist/tpms/v3.pulse
$SH $D/stick/tpms-v3.sh > $D/pc.txt 2>&1
ck "the check reads the saved copy" "grep -q 'saved before a power cycle' $D/pc.txt"
ck "the check shows the saved pulse" "grep -q 'pulse : ticks 5' $D/pc.txt"
$SH $D/stick/tpms-v3.sh off > /dev/null 2>&1
ck "a log saved before a power cycle is still found" \
   "grep -q 'IT WORKS' $D/stick/tpms-v3-*/report.txt"
ck "the report says it came from the saved copy" \
   "grep -q 'saved before a power cycle' $D/stick/tpms-v3-*/report.txt"
ck "the saved pulse is collected" "[ -f \"\$(echo $D/stick/tpms-v3-*/v3.pulse)\" ]"
ck "the saved copies are removed" "[ ! -e /data_persist/tpms/v3.log ] && [ ! -e /data_persist/tpms/v3.pulse ]"

echo "== the add-on installed for good: the check reads it, on/off refuse"
cp /jci/bds/bds $D/stock.bds
printf '#!/bin/sh\n# TPMS bds wrapper, production. test\nexec /jci/bds/bds.real "$@"\n' > /jci/bds/bds
cp $D/stock.bds /jci/bds/bds.real
echo 0 > /data_persist/tpms/bds-fails
mkdir -p /tmp/tpms
printf '9.0 # stay connected for good (frames logged on change): 1\n9.1 # connected, handle 1025\n' > /tmp/tpms/v3.log
$SH $D/stick/tpms-v3.sh > $D/prod.txt 2>&1
ck "the check says it is installed for good" "grep -q 'INSTALLED for good' $D/prod.txt"
ck "...and does not call its bds.real a leftover" "! grep -q 'leftover' $D/prod.txt"
ck "...and still reads the library's log" "grep -q 'link  : connected' $D/prod.txt"
$SH $D/stick/tpms-v3.sh off > $D/prod.txt 2>&1
ck "off refuses on an install and names the rollback" "grep -q 'tpms-rollback.sh --off' $D/prod.txt"
ck "...and leaves its bds.real alone" "cmp -s $D/stock.bds /jci/bds/bds.real && grep -q 'production' /jci/bds/bds"
$SH $D/stick/tpms-v3.sh on-bts > $D/prod.txt 2>&1
ck "on-bts refuses on an install" "grep -q 'installed for good' $D/prod.txt && [ ! -d $D/stick/tpms-v3-backup ]"
cp $D/stock.bds /jci/bds/bds
rm -f /jci/bds/bds.real /data_persist/tpms/bds-fails

echo "== live"
rm -rf /tmp/tpms; mkdir -p /tmp/tpms /data_persist/tpms
printf '3.0 N 55 aa 00 11 17 17 16 17\n3.1 D MATCH h=1 name=CX5-1\n' > /data_persist/tpms/v3.log
$SH $D/stick/tpms-v3.sh live > $D/live.txt 2>&1
ck "live shows the frames" "grep -q 'N 55 aa' $D/live.txt"
ck "live shows the box" "grep -q 'CX5-1' $D/live.txt"

# the keepers the wrapper starts sleep through the run; wake them so they see
# no counter and leave
pkill -f "sleep 100000" 2>/dev/null

rm -rf $D/stick/tpms-v3-*
echo
if [ "$fails" = 0 ]; then echo "DRY RUN: PASS"; else echo "DRY RUN: $fails FAILURE(S)"; fi
exit "$fails"
