"""Runtime tests for tpms-bds-wrapper.sh - the file that stands in front of bds.

tpms-install.sh is covered by test_install.py, but that only checks that the
wrapper is PUT somewhere. Nothing ever ran it. This does, against a fake bds
in a temp directory, because the wrapper is the one file in this project that
can cost the car its Bluetooth, its hands-free and wireless CarPlay, and its
whole job is to decide when NOT to do that.

The invariant every test here is really checking:

    bds always starts.

Whatever the wrapper decides, whatever is missing, whatever fails, the real
bds must end up running. The only variable is whether our library rides along.

    python tpms/install/test_wrapper.py            (plain /bin/sh)
    BUSYBOX=path/to/busybox.exe python ...         (busybox-w32 on Windows)

Do NOT point BUSYBOX at a full Linux BusyBox; see test_install.py for why.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
WRAPPER = os.path.join(HERE, "tpms-bds-wrapper.sh")

BUSYBOX = os.environ.get("BUSYBOX")
if BUSYBOX in ("none", "sh"):
    BUSYBOX = None
elif not BUSYBOX:
    BUSYBOX = shutil.which("busybox")
SH = [BUSYBOX, "sh"] if BUSYBOX else ["sh"]

FAILED = []


def check(name, ok, detail=""):
    print("%-58s %s" % (name, "ok" if ok else "FAIL"))
    if not ok:
        FAILED.append(name)
        if detail:
            print("    " + str(detail).replace("\n", "\n    ")[:1500])


def rewrite(text, t):
    """Point every absolute path the wrapper uses at the temp car."""
    t = t.replace("\\", "/")
    for a in ("/data_persist", "/jci/bds", "/tmp/tpms", "/proc/uptime", "/bin/true"):
        text = text.replace(a, "@T@" + a)
    return text.replace("@T@", t)


class Car:
    """A temp directory shaped enough like the CMU for the wrapper to run."""

    def __init__(self, uptime=1000):
        self.t = tempfile.mkdtemp(prefix="tpms-wrap-").replace("\\", "/")
        t = self.t
        for d in ("jci/bds", "data_persist/tpms", "data_persist/tpms-backup",
                  "tmp/tpms", "proc", "bin"):
            os.makedirs(os.path.join(t, d), exist_ok=True)
        self.write("proc/uptime", ("%d.00 900.00\n" % uptime).encode())
        self.write("data_persist/tpms/libtpms-v3.so", b"\x7fELF-not-really")
        self.write("jci/bds/libtpms-v3.so", b"\x7fELF-not-really")
        self.write("data_persist/tpms/ble.bts", b"BTSB" + b"\0" * 100)
        # bds.real records the environment it was handed, then leaves. Tests
        # that need it to live for a while pass seconds= to bds_real().
        self.bds_real()
        self.write("bin/true", b"#!/bin/sh\nexit 0\n")
        os.chmod(os.path.join(t, "bin/true"), 0o755)
        with open(WRAPPER, encoding="utf-8") as f:
            self.write("jci/bds/bds", rewrite(f.read(), t).encode())
        os.chmod(os.path.join(t, "jci/bds/bds"), 0o755)

    def bds_real(self, seconds=0, pulse=False):
        body = ('#!/bin/sh\n'
                'echo "pre=${LD_PRELOAD:-none} stop=${TPMS_V3_STOP:-none} '
                'bts=${TPMS_V3_BTS:-none} runms=${TPMS_V3_RUNMS:-none} '
                'rounds=${TPMS_V3_ROUNDS:-none} args=$*" >> "@T@/started.txt"\n')
        if pulse:
            # a healthy bds with the library inside: the pulse keeps changing
            body += ('i=0; while [ $i -lt %d ]; do i=`expr $i + 1`; '
                     'echo "ticks $i" > "@T@/tmp/tpms/v3.pulse"; '
                     'echo "# alive, state 5" >> "@T@/tmp/tpms/v3.log"; sleep 1; done\n' % seconds)
        elif seconds:
            body += "sleep %d\n" % seconds
        self.write("jci/bds/bds.real", body.replace("@T@", self.t).encode())
        os.chmod(os.path.join(self.t, "jci/bds/bds.real"), 0o755)

    def write(self, rel, data):
        p = os.path.join(self.t, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def read(self, rel):
        p = os.path.join(self.t, rel)
        if not os.path.exists(p):
            return None
        with open(p, "rb") as f:
            return f.read()

    def rm(self, rel):
        p = os.path.join(self.t, rel)
        if os.path.exists(p):
            os.remove(p)

    def uptime(self, secs):
        self.write("proc/uptime", ("%d.00 900.00\n" % secs).encode())

    def reboot(self):
        """A power-up: /tmp is empty again, /data_persist keeps everything."""
        shutil.rmtree(os.path.join(self.t, "tmp"), ignore_errors=True)
        os.makedirs(os.path.join(self.t, "tmp"), exist_ok=True)

    def started(self):
        return (self.read("started.txt") or b"").decode()

    def log(self):
        return (self.read("data_persist/tpms/wrapper.log") or b"").decode()

    def run(self, *args, env=None, timeout=60):
        e = dict(os.environ)
        e["PATH"] = self.t + "/bin" + os.pathsep + e.get("PATH", "")
        e.setdefault("TPMS_GOOD_AFTER", "600")   # far away unless a test wants it
        e.setdefault("TPMS_WD1", "600")
        e.setdefault("TPMS_WD2", "600")
        e.update(env or {})
        p = subprocess.run(SH + [self.t + "/jci/bds/bds"] + list(args),
                           capture_output=True, text=True, env=e, timeout=timeout)
        return p.returncode, p.stdout + p.stderr


def main():
    print("shell:", " ".join(SH))

    # ---------------------------------------------------------- the happy path
    c = Car()
    rc, out = c.run("-interface", "dbus")
    s = c.started()
    check("bds is started", rc == 0 and s.count("args=") == 1, out + s)
    check("with our library preloaded", "libtpms-v3.so" in s, s)
    check("the library is the one beside bds, not the one on data_persist",
          "/jci/bds/libtpms-v3.so" in s and "data_persist/tpms/libtpms-v3.so" not in s, s)
    check("told to run the whole chain", "stop=all" in s, s)
    check("and to stay on it with no scan limit", "runms=0 rounds=0" in s, s)
    check("the wrapper's notes go to its own file, not the library's",
          "start 1 of" in c.log() and c.read("data_persist/tpms/v3.log") is None, c.log())
    check("told where the spliced pack is", "ble.bts" in s, s)
    check("bds's own arguments are passed through", "args=-interface dbus" in s, s)
    check("the fifo exists before bds starts",
          os.path.exists(os.path.join(c.t, "tmp/tpms/tpms.fifo")), "")
    check("the first start is counted", (c.read("data_persist/tpms/bds-fails") or b"").strip() == b"1")

    # ------------------------------------------------- every refusal still starts bds
    # This block is the whole point of the file. In each case the add-on must
    # stand down AND bds must still run.
    c = Car()
    c.write("data_persist/tpms/bds-off", b"owner")
    rc, out = c.run()
    check("switched off: bds still starts", "args=" in c.started(), out)
    check("switched off: without the preload", "pre=none" in c.started(), c.started())

    # The add-on's own documented switch - "touch .../disabled" - must stop
    # this half too, not just the daemon. An owner who switched TPMS off and
    # still had our library inside bds would be right to call that a bug.
    c = Car()
    c.write("data_persist/tpms/disabled", b"")
    rc, out = c.run()
    check("the add-on's own disabled flag also stops the preload",
          "pre=none" in c.started(), c.started() + out)
    check("...and bds still starts", "args=" in c.started(), c.started())

    c = Car()
    c.rm("jci/bds/libtpms-v3.so")
    rc, out = c.run()
    check("no library: bds still starts, unpreloaded", "pre=none" in c.started(), c.started())

    c = Car()
    c.rm("data_persist/tpms/ble.bts")
    rc, out = c.run()
    check("no spliced pack: bds still starts WITH the library",
          "libtpms-v3.so" in c.started() and "bts=none" in c.started(), c.started())
    check("and the log says the radio gets the car's own pack",
          "car's own service pack" in c.log(), c.log())

    # A counter it cannot write means we cannot tell a good start from a bad
    # one, so there is no safe way to be here at all. Made unwritable as a
    # DIRECTORY rather than by permissions: these tests often run as root,
    # and root ignores the mode bits, so a chmod would quietly test nothing.
    c = Car()
    c.rm("data_persist/tpms/bds-fails")
    os.makedirs(os.path.join(c.t, "data_persist/tpms/bds-fails"), exist_ok=True)
    rc, out = c.run()
    check("unwritable counter: bds still starts, unpreloaded",
          "pre=none" in c.started(), c.started() + out)
    check("and says why", "cannot write" in c.log(), c.log())

    # ------------------------------------------------- junk in the state files
    # These live on /data_persist across power cuts. Anything could be in them.
    for junk, name in ((b"abc", "garbage"), (b"", "empty"), (b"-5", "negative"),
                       (b"99999999999999999999", "absurd")):
        c = Car()
        c.write("data_persist/tpms/bds-fails", junk)
        rc, out = c.run()
        check("a %s start counter is treated as zero, not trusted" % name,
              "libtpms-v3.so" in c.started() and rc == 0, c.started() + out)

    for junk, name in ((b"abc", "garbage"), (b"", "empty")):
        c = Car()
        c.write("tmp/tpms/bds-when", junk)
        rc, out = c.run()
        check("a %s restart clock does not stop bds starting" % name,
              "args=" in c.started() and rc == 0, c.started() + out)

    c = Car()
    c.write("proc/uptime", b"not a number")
    rc, out = c.run()
    check("an unreadable uptime does not stop bds starting",
          "args=" in c.started() and rc == 0, c.started() + out)

    # The car's clock restarts at boot, so "now" can be BEFORE the last start.
    # That must not read as a fast restart and switch everything off.
    c = Car()
    c.uptime(5000); c.run()
    c.uptime(30)                      # a reboot: uptime went backwards
    c.run()
    check("a clock that went backwards is not read as a fast restart",
          c.started().count("libtpms-v3.so") == 2, c.started())

    c = Car()
    os.chmod(os.path.join(c.t, "jci/bds/bds.real"), 0o644)
    rc, out = c.run(timeout=30)
    check("a bds.real that is not executable: exit, do not loop",
          rc == 0 and c.read("started.txt") is None, out)

    # ------------------------------------------------------- the self-disable
    c = Car()
    for i in range(3):
        c.uptime(1000 + i * 1000)          # slow restarts, so the fast rule is quiet
        c.run()
    check("three starts in a row all preload",
          c.started().count("libtpms-v3.so") == 3, c.started())
    c.uptime(5000)
    c.run()
    check("the fourth gives up and runs stock", c.started().splitlines()[-1].startswith("pre=none"),
          c.started())
    check("and says why in the switch file",
          b"bad starts" in (c.read("data_persist/tpms/bds-off") or b""), c.read("data_persist/tpms/bds-off"))
    c.uptime(6000)
    c.run()
    check("once off it stays off", c.started().splitlines()[-1].startswith("pre=none"), c.started())

    # ...and that is the difference from the trial wrapper: a good start wipes
    # the slate, so an ordinary drive never walks towards the limit.
    c = Car()
    c.uptime(1000); c.run()
    c.uptime(2000); c.run()
    check("two bad starts counted", (c.read("data_persist/tpms/bds-fails") or b"").strip() == b"2")
    c.bds_real(seconds=3)
    c.uptime(3000)
    c.run(env={"TPMS_GOOD_AFTER": "1"}, timeout=60)
    time.sleep(4)
    check("a start that survives clears the count",
          (c.read("data_persist/tpms/bds-fails") or b"").strip() == b"0",
          c.read("data_persist/tpms/bds-fails"))
    check("and says so in the log", "counter cleared" in c.log(), c.log())
    c.bds_real()
    c.uptime(4000)
    c.run()
    check("so the next start preloads again, not disabled",
          c.started().splitlines()[-1].startswith("pre=" + c.t + "/jci/bds/libtpms-v3.so"),
          c.started())

    # A start that does NOT survive must not clear anything.
    c = Car()
    c.uptime(1000)
    c.run(env={"TPMS_GOOD_AFTER": "1"})
    time.sleep(3)
    check("a start that exited at once does NOT clear the count",
          (c.read("data_persist/tpms/bds-fails") or b"").strip() == b"1",
          c.read("data_persist/tpms/bds-fails"))

    # ------------------------------------------------------- the fast-restart rule
    c = Car()
    c.uptime(1000); c.run()
    c.uptime(1020); rc, out = c.run()      # 20 s later: bds is not working
    check("a restart inside 90 s switches the preload off at once",
          c.started().splitlines()[-1].startswith("pre=none"), c.started())
    check("the switch file says it was the fast restart",
          b"fast restart" in (c.read("data_persist/tpms/bds-off") or b""),
          c.read("data_persist/tpms/bds-off"))

    c = Car()
    c.uptime(1000); c.run()
    c.uptime(1200); c.run()                # 200 s later: a normal restart
    check("a restart after 90 s is left alone",
          c.started().count("libtpms-v3.so") == 2, c.started())

    # The car starts bds ~24 s after every power-up, so the next drive starts
    # it at the SAME uptime as the last. That is a new boot, not a restart:
    # the rule must not fire (17 Oct 2026, on the car: every second drive after
    # an install switched the add-on off for good).
    c = Car()
    c.uptime(24); c.run()
    for drive in range(3):
        c.write("data_persist/tpms/bds-fails", b"0\n")   # a good drive: the helper cleared it at 120 s
        c.reboot()
        c.uptime(24 + drive % 2); c.run()
    check("a new boot at the same uptime is not a fast restart",
          c.started().count("libtpms-v3.so") == 4 and c.read("data_persist/tpms/bds-off") is None,
          c.started() + (c.log() or ""))
    c.uptime(40); c.run()                  # and in the same boot it still bites
    check("a fast restart inside one boot still switches it off",
          c.started().splitlines()[-1].startswith("pre=none"), c.started())

    # ----------------------------------------------------------- the watchdog
    # A bds that hangs never increments anything, so the counter cannot save
    # us. The library's log going quiet with no verdict is the only signal.
    c = Car()
    c.write("tmp/tpms/v3.log", b"# some lines\n")
    c.bds_real(seconds=8)
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1"}, timeout=60)
    time.sleep(6)
    check("the watchdog fires on a log that stopped growing",
          b"watchdog" in (c.read("data_persist/tpms/bds-off") or b""),
          c.read("data_persist/tpms/bds-off"))

    c = Car()
    c.write("tmp/tpms/v3.log", b"# TPMS V3 RESULT: TYRE DATA READ FROM THE BOX\n")
    c.bds_real(seconds=6)
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1"}, timeout=60)
    time.sleep(5)
    check("a finished run stands the watchdog down",
          c.read("data_persist/tpms/bds-off") is None, c.read("data_persist/tpms/bds-off"))

    # The watchdog wakes up well over two minutes after its own start. By
    # then the service manager may have given up and started a NEW bds, and
    # killing that one would be us causing the outage we exist to prevent.
    c = Car()
    c.write("tmp/tpms/v3.log", b"# some lines\n")
    c.bds_real()                      # exits at once: this start is over
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1"}, timeout=60)
    time.sleep(5)
    check("a watchdog whose own start has ended does nothing",
          c.read("data_persist/tpms/bds-off") is None,
          c.read("data_persist/tpms/bds-off"))

    c = Car()
    c.write("tmp/tpms/v3.log", b"# ABORT: stood down\n")
    c.bds_real(seconds=6)
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1"}, timeout=60)
    time.sleep(5)
    check("our own abort stands it down too",
          c.read("data_persist/tpms/bds-off") is None, c.read("data_persist/tpms/bds-off"))

    # Phase 2: the add-on stays connected for the whole drive, so a bds that
    # hangs at minute 40 must be caught as surely as one that hangs at boot.
    # (trip 13's shape: the run's own verdict stands phase 1 aside, and bds
    # stops reading the radio after it)
    c = Car()
    c.write("tmp/tpms/v3.log", b"# alive, state 5\n# TPMS V3 RESULT: TYRE DATA READ FROM THE BOX\n")
    c.write("tmp/tpms/v3.pulse", b"ticks 1")
    c.bds_real(seconds=8)                 # alive, but the pulse never moves
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1", "TPMS_WD3": "2"}, timeout=60)
    time.sleep(7)
    check("phase 2: a pulse that stopped changing fires the watchdog",
          b"pulse still" in (c.read("data_persist/tpms/bds-off") or b""),
          c.read("data_persist/tpms/bds-off"))
    check("...and the evidence is kept on flash",
          b"alive, state 5" in (c.read("data_persist/tpms/v3-watchdog.log") or b""),
          c.read("data_persist/tpms/v3-watchdog.log"))
    check("...and the log says so", "watchdog: bds stopped calling in" in c.log(), c.log())

    c = Car()
    c.write("tmp/tpms/v3.log", b"# alive, state 5\n")
    c.write("tmp/tpms/v3.pulse", b"ticks 0")
    c.bds_real(seconds=8, pulse=True)     # healthy: the pulse keeps changing
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1", "TPMS_WD3": "2"}, timeout=60)
    time.sleep(7)
    check("phase 2: a pulse that keeps changing is left alone",
          c.read("data_persist/tpms/bds-off") is None, c.read("data_persist/tpms/bds-off"))

    c = Car()
    c.write("tmp/tpms/v3.log", b"# TPMS V3 RESULT: TYRE DATA READ FROM THE BOX\n# uart close\n")
    c.write("tmp/tpms/v3.pulse", b"ticks 1")
    c.bds_real(seconds=8)
    c.run(env={"TPMS_WD1": "1", "TPMS_WD2": "1", "TPMS_WD3": "2"}, timeout=60)
    time.sleep(7)
    check("phase 2: bds closing the uart itself stands it down",
          c.read("data_persist/tpms/bds-off") is None, c.read("data_persist/tpms/bds-off"))

    # The keeper: the library's /tmp files reach flash, a power-down later -
    # in the first starts after an install, or after a bad start, and
    # otherwise not at all.
    c = Car()
    c.write("data_persist/tpms/keep-logs", b"2\n")
    c.write("data_persist/tpms/log/v3.log", b"# the start before\n")
    c.write("tmp/tpms/v3.log", b"# alive, state 5\n")
    c.write("tmp/tpms/boot.log", b"tpms-boot start\n")
    # bds lives 4 s, then writes one last line and exits
    c.write("jci/bds/bds.real", ('#!/bin/sh\nsleep 4\necho "# the last line" >> "%s/tmp/tpms/v3.log"\n'
                                 % c.t).encode())
    os.chmod(os.path.join(c.t, "jci/bds/bds.real"), 0o755)
    import threading
    th = threading.Thread(target=lambda: c.run(env={"TPMS_KEEP": "1"}, timeout=60))
    th.start()
    time.sleep(3)                         # bds is still running here
    check("the keeper copies the library's log to flash",
          c.read("data_persist/tpms/log/v3.log") == b"# alive, state 5\n",
          c.read("data_persist/tpms/log/v3.log"))
    check("...and the boot log", c.read("data_persist/tpms/log/boot.log") == b"tpms-boot start\n",
          c.read("data_persist/tpms/log/boot.log"))
    check("...keeping the start before as .prev",
          c.read("data_persist/tpms/log/v3.log.prev") == b"# the start before\n",
          c.read("data_persist/tpms/log/v3.log.prev"))
    th.join()
    time.sleep(3)                         # bds has exited by now: one last copy
    check("...and copies once more when its bds is gone",
          b"the last line" in (c.read("data_persist/tpms/log/v3.log") or b""),
          c.read("data_persist/tpms/log/v3.log"))
    check("...and counts the start off", (c.read("data_persist/tpms/keep-logs") or b"").strip() == b"1",
          c.read("data_persist/tpms/keep-logs"))
    c.bds_real()
    c.uptime(5000)
    c.run(env={"TPMS_KEEP": "1"})
    check("the last kept start removes the count", c.read("data_persist/tpms/keep-logs") is None,
          c.read("data_persist/tpms/keep-logs"))

    # a settled install: nothing is written to flash at all
    c = Car()
    c.write("tmp/tpms/v3.log", b"# alive, state 5\n")
    c.bds_real(seconds=3)
    c.run(env={"TPMS_KEEP": "1"}, timeout=60)
    time.sleep(2)
    check("a settled install keeps no logs on flash",
          c.read("data_persist/tpms/log/v3.log") is None, c.read("data_persist/tpms/log/v3.log"))

    # ...unless the start before went wrong
    c = Car()
    c.write("data_persist/tpms/bds-fails", b"1\n")
    c.write("tmp/tpms/v3.log", b"# alive, state 5\n")
    c.bds_real(seconds=3)
    c.run(env={"TPMS_KEEP": "1"}, timeout=60)
    time.sleep(2)
    check("a start after a bad one keeps its logs",
          c.read("data_persist/tpms/log/v3.log") == b"# alive, state 5\n",
          c.read("data_persist/tpms/log/v3.log"))
    check("...and says why", "the start before did not last" in c.log(), c.log())

    # the wrapper's own notes stay bounded for years of starts
    c = Car()
    c.write("data_persist/tpms/wrapper.log", b"x" * 70000)
    c.run()
    check("a full wrapper.log is rotated, not grown",
          len(c.read("data_persist/tpms/wrapper.log") or b"") < 1000 and
          c.read("data_persist/tpms/wrapper.log.old") is not None, "")

    # ------------------------------------------------------------ last resorts
    c = Car()
    c.rm("jci/bds/bds.real")
    rc, out = c.run(timeout=30)
    check("no bds.real and no backup: exit cleanly, do not hang",
          rc == 0 and c.read("started.txt") is None, out)

    # bds.real gone is the one state with no good answer, and the expensive
    # wrong move is to exit: the service manager tries thirty times and then
    # resets the board, which is the loop the owner's first rule forbids. The
    # backup on /data_persist is a byte-exact copy of the same binary and
    # /data_persist is rw and not noexec, so start that rather than leave the
    # car with nothing to run.
    c = Car()
    c.rm("jci/bds/bds.real")
    c.write("data_persist/tpms-backup/bds",
            ('#!/bin/sh\necho "FROM-BACKUP args=$*" >> "%s/started.txt"\n' % c.t).encode())
    os.chmod(os.path.join(c.t, "data_persist/tpms-backup/bds"), 0o755)
    rc, out = c.run(timeout=30)
    check("no bds.real: the backup copy is started instead of nothing",
          "FROM-BACKUP" in c.started(), c.started() + out)
    check("...and the log says why", "starting the backup copy" in c.log(), c.log())

    # ------------------------------------------------- the invariant, mechanically
    src = open(WRAPPER, encoding="utf-8").read()
    body = [l for l in src.splitlines() if not l.lstrip().startswith("#")]
    execs = [l for l in body if "exec " in l]
    check("every exec in the file runs a real bds, or /bin/true as a last resort",
          all(("bds.real" in l or "$REAL" in l or "$BACKUP" in l or "/bin/true" in l)
              for l in execs) and len(execs) >= 5,
          "\n".join(execs))
    check("the file ends at an exec", body[-1].strip().startswith("exec /jci/bds/bds.real"),
          body[-1])
    check("no path can fall off the end without starting bds",
          not re.search(r"^\s*exit\s+[1-9]", src, re.M), src[:200])
    check("the watchdog is started before the preload is exported",
          src.index("LD_PRELOAD=$SO") > src.index("watchdog"), "")
    check("nothing in the wrapper reads or writes the library's log on flash",
          "$D/v3.log" not in src and "/data_persist/tpms/v3.log" not in src, "")
    check("all three background helpers check the pid they were forked beside",
          src.count("kill -0 $ME") == 3, src.count("kill -0 $ME"))
    check("and the two that act on bds guard against that pid being reused",
          src.count("/proc/$ME/cmdline") == 2, src.count("/proc/$ME/cmdline"))
    check("the keeper is started before the preload is exported",
          src.index("LD_PRELOAD=$SO") > src.index("the keeper"), "")

    print("FAILED %d: %s" % (len(FAILED), ", ".join(FAILED)) if FAILED else "all wrapper tests passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
