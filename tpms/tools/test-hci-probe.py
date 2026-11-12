#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
"""Run tpms-hci-probe.sh against a fake radio and check what it CONCLUDES.

Why this exists. The first real run of the probe (9 Oct 2026) printed

    RESULT: NO LE. hci0 came up but the controller reports no LE states.

and that was false. What actually happened was: hciattach loaded the pack and
registered the hci0 node, `hciconfig hci0 up` timed out, hciattach exited, the
node vanished, and every command after it answered "No such device" - which
the probe read as "no LE states". The chip was never asked about LE. A wrong
verdict is worse than no verdict here, because it ends the investigation and
costs a car trip to undo.

So these tests do not check that the probe runs. They check that each shape of
radio failure produces the RIGHT SENTENCE, including the one that fooled it.

    python tpms/tools/test-hci-probe.py

Runs under any POSIX sh (BusyBox ash on the car, bash here). Touches nothing
outside its own temp directory: every path the probe uses - hciattach,
hciconfig, hcitool, gatttool, /sys/class/bluetooth, /lib/firmware, the module
tree and /data_persist - is pointed at a stub through the TPMS_HCI_* knobs
that exist for exactly this.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE = os.path.join(HERE, "tpms-hci-probe.sh")

checks = []


def check(name, ok, detail=""):
    checks.append((name, bool(ok)))
    print("  %-46s %s%s" % (name, "ok" if ok else "FAIL",
                            "" if ok else "   <- " + str(detail)))


# --------------------------------------------------------------- the stubs
# hciattach: creates the node after NODE_AFTER seconds, then behaves per MODE.
HCIATTACH = r"""#!/bin/sh
echo "Found a Texas Instruments' chip!"
echo "Firmware file : $FWDST"
# which attempt is this? the harness numbers them so one run can make the
# first variant fail and a later one succeed, which is the whole point of
# trying more than one thing in a single boot.
N=0
[ -f "$ST/attempts" ] && N=`cat "$ST/attempts"`
N=`expr $N + 1`
echo "$N" > "$ST/attempts"
echo "$* " >> "$ST/argv"
MODE=`sed -n "${N}p" "$ST/plan" 2>/dev/null`
[ -z "$MODE" ] && MODE=nonode
echo "attempt $N mode $MODE" >> "$ST/trace"
case "$MODE" in
    nonode)  sleep 30 ;;                      # never registers anything
    node)    sleep 1; mkdir -p "$SYSBT/hci0"  # registers, chip is mute
             sleep 3; rm -rf "$SYSBT/hci0"    # ... then gives up and exits
             exit 1 ;;
    up)      sleep 1; mkdir -p "$SYSBT/hci0"; echo up > "$ST/state"; sleep 30 ;;
esac
"""

# hciconfig: "hci0" alone reports state; "up" flips it only if the stub radio
# is willing; lestates answers from the plan.
HCICONFIG = r"""#!/bin/sh
[ -d "$SYSBT/hci0" ] || { echo "Can't get device info: No such device"; exit 1; }
case "$2" in
  up)   if [ "`cat "$ST/state" 2>/dev/null`" = up ]; then
            echo running > "$ST/state"; exit 0
        fi
        sleep 20; echo "Can't init device hci0: Connection timed out (110)"; exit 1 ;;
  down) echo down > "$ST/state"; exit 0 ;;
  lestates)
        if [ "$LESTATES" = yes ]; then echo "Supported link layer states:"; echo "    0x0000000000"; fi
        exit 0 ;;
  features) echo "Features: 0xff 0xff"; exit 0 ;;
esac
S=`cat "$ST/state" 2>/dev/null`
echo "hci0:	Type: BR/EDR  Bus: UART"
[ "$S" = running ] && echo "	UP RUNNING" || echo "	DOWN"
exit 0
"""

HCITOOL = r"""#!/bin/sh
[ -n "$SEEBOX" ] && echo "48:A3:BD:11:22:33 CX5-2S180855"
sleep 30
"""
GATTTOOL = r"""#!/bin/sh
echo "attr handle: 0x0001, end grp handle: 0x000b uuid: 0000ffe0-0000-1000-8000-00805f9b34fb"
"""
TRUE = "#!/bin/sh\nexit 0\n"


def run_probe(plan, lestates="no", seebox="", cap="32", extra=None):
    """plan: what hciattach does on attempt 1, 2, ... Returns (log, env dir)."""
    t = tempfile.mkdtemp(prefix="hciprobe-")
    bins, sysbt, data = [os.path.join(t, n) for n in ("bin", "sys", "data")]
    fwdir, mods = os.path.join(t, "fw"), os.path.join(t, "mods")
    for d in (bins, sysbt, data, fwdir, mods):
        os.makedirs(d, exist_ok=True)
    for name, body in (("hciattach", HCIATTACH), ("hciconfig", HCICONFIG),
                       ("hcitool", HCITOOL), ("gatttool", GATTTOOL),
                       ("insmod", TRUE), ("mount", TRUE), ("umount", TRUE),
                       ("fuser", TRUE)):
        p = os.path.join(bins, name)
        with open(p, "w", newline="\n") as fh:
            fh.write(body)
        os.chmod(p, 0o755)
    with open(os.path.join(t, "plan"), "w", newline="\n") as fh:
        fh.write("\n".join(plan) + "\n")
    fwdst = os.path.join(fwdir, "TIInit_10.6.15.bts")
    with open(fwdst, "wb") as fh:
        fh.write(b"BTSB" + b"\0" * 100)
    # the staged BLE pack the probe binds over it
    with open(os.path.join(data, "ble-fw.bts"), "wb") as fh:
        fh.write(b"BTSB" + b"\0" * 53484)

    # The probe is POSIX sh. Under Git Bash on Windows that means every path
    # in its environment has to be POSIX too, or `[ -d ... ]` quietly says no.
    def px(q):
        q = os.path.abspath(q)
        if len(q) > 1 and q[1] == ":":
            q = "/" + q[0].lower() + q[2:]
        return q.replace("\\", "/")

    env = dict(os.environ)
    env.update({
        "PATH": px(bins) + ":" + env.get("PATH", ""),
        "ST": px(t), "SYSBT": px(sysbt), "FWDST": px(fwdst),
        "LESTATES": lestates, "SEEBOX": seebox,
        "TPMS_HCI_ATTACH": px(os.path.join(bins, "hciattach")),
        "TPMS_HCI_CONFIG": px(os.path.join(bins, "hciconfig")),
        "TPMS_HCI_TOOL": px(os.path.join(bins, "hcitool")),
        "TPMS_HCI_GATT": px(os.path.join(bins, "gatttool")),
        "TPMS_HCI_SYS": px(sysbt),
        "TPMS_HCI_FWDST": px(fwdst),
        "TPMS_HCI_MODS": px(mods),
        # the probe requires a character device, so borrow a real one
        "TPMS_HCI_TTY": "/dev/null",
        "TPMS_HCI_CAP": cap,
        "TPMS_HCI_AWAIT": "4",
        "TPMS_HCI_UPWAIT": "3",
        "TPMS_HCI_TRYCOST": "8",
        "TPMS_HCI_SCAN": "4",
        "TPMS_DATA": px(data),
    })
    if extra:
        env.update(extra)
    subprocess.run(["sh", PROBE], env=env, cwd=t, timeout=180,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    log = ""
    for cand in (os.path.join(data, "hci.log"), "/tmp/tpms-hci.log"):
        if os.path.exists(cand):
            log = open(cand, encoding="utf-8", errors="replace").read()
            break
    return log, t


def result_of(log):
    m = re.search(r"^RESULT: (.+)$", log, re.M)
    return m.group(1) if m else "(no RESULT line)"


def main():
    if not os.path.exists(PROBE):
        print("missing %s" % PROBE)
        return 2
    # The probe writes to $D, which is /data_persist/tpms unless we redirect
    # it. It reads that from a plain assignment, so make sure it is overridable
    # before anything else - otherwise this suite would write to the real path.
    src = open(PROBE, encoding="utf-8").read()
    if "D=${TPMS_DATA:-/data_persist/tpms}" not in src:
        print("  tpms-hci-probe.sh must take D from $TPMS_DATA for this suite")
        print("  (expected: D=${TPMS_DATA:-/data_persist/tpms})")
        return 2

    print("\n1. the node appears but the chip never answers  (the 9 Oct failure)")
    log, t = run_probe(["node", "node", "node", "node"])
    r = result_of(log)
    check("says HCI0 WILL NOT INIT", r.startswith("HCI0 WILL NOT INIT"), r)
    check("does NOT claim anything about LE", "NO LE" not in log, r)
    check("says so in as many words",
          "NOTHING HERE SAYS ANYTHING ABOUT LE" in log)
    check("notices hciattach exited", "hciattach has exited" in log, log[-300:])
    check("hands the radio back", "radio returned to bds" in log or
          "firmware bind undone" in log)
    shutil.rmtree(t, ignore_errors=True)

    print("\n2. nothing registers at all")
    log, t = run_probe(["nonode", "nonode", "nonode", "nonode"])
    r = result_of(log)
    check("says NO HCI0", r.startswith("NO HCI0"), r)
    check("does NOT claim anything about LE", "NO LE" not in log, r)
    shutil.rmtree(t, ignore_errors=True)

    print("\n3. first attempt mute, second one comes up  (one boot, two tries)")
    log, t = run_probe(["node", "up", "up", "up"], lestates="yes", seebox="1", cap="60")
    check("got past the first attempt", log.count("hciattach -s 115200") >= 2,
          log.count("hciattach -s 115200"))
    check("reports hci0 UP", "hci0 is UP" in log)
    check("reaches a real LE verdict",
          result_of(log).startswith("LE WORKS") or result_of(log).startswith("LE IS UP"),
          result_of(log))
    shutil.rmtree(t, ignore_errors=True)

    print("\n4. up, and the controller really has no LE")
    log, t = run_probe(["up", "up", "up", "up"], lestates="no", cap="60")
    r = result_of(log)
    check("says NO LE", r.startswith("NO LE"), r)
    check("and only after hci0 came UP", "hci0 is UP" in log)
    check("the sentence claims the chip answered",
          "the controller answered" in log, r)
    shutil.rmtree(t, ignore_errors=True)

    print("\n5. up, LE present, the box on the air")
    log, t = run_probe(["up", "up", "up", "up"], lestates="yes", seebox="1", cap="60")
    r = result_of(log)
    check("says LE WORKS", r.startswith("LE WORKS"), r)
    check("names the box", "48:A3:BD" in r, r)
    shutil.rmtree(t, ignore_errors=True)

    print("\n6. the budget is a wall, not a suggestion")
    log, t = run_probe(["node", "node", "node", "node"], cap="20")
    over = re.search(r"probe took (\d+)s of its (\d+)s budget", log)
    if over:
        took, budget = int(over.group(1)), int(over.group(2))
        check("finished inside its budget", took <= budget + 2,
              "took %ds of %ds" % (took, budget))
    else:
        check("finished inside its budget", False, "no timing line in the log")
    shutil.rmtree(t, ignore_errors=True)

    bad = [n for n, ok in checks if not ok]
    print("\n%d checks, %d failed" % (len(checks), len(bad)))
    for n in bad:
        print("  FAILED: %s" % n)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
