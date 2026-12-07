"""Runs tpms-install.sh, tpms-rollback.sh and tpms-boot.sh against a fake CMU.

    python tpms/install/test_install.py

Every absolute car path in the scripts is rewritten into a temp folder, and
mount/insmod/lua/tcpsvd are stubs that log their arguments. The scripts run
under BusyBox ash (set BUSYBOX=path\\to\\busybox.exe on Windows; on Linux any
busybox or sh in PATH works).
"""
import atexit
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TPMS = os.path.dirname(HERE)
with open(os.path.join(TPMS, "VERSION")) as _f:
    VERSION = _f.read().strip()
KIT = {
    "tpms-boot.sh": os.path.join(HERE, "tpms-boot.sh"),
    "tpms-loader.js": os.path.join(HERE, "tpms-loader.js"),
    "tpmsd.lua": os.path.join(TPMS, "daemon", "tpmsd.lua"),
    "tpms-cmd.lua": os.path.join(TPMS, "daemon", "tpms-cmd.lua"),
    "hmi/tpms.js": os.path.join(TPMS, "hmi", "tpms.js"),
    "hmi/tpms.css": os.path.join(TPMS, "hmi", "tpms.css"),
}
# The button bar's own icons (make-icons.py), each with its _Ds twin.
for _png in ("car", "stage", "glow", "glow-bad", "scan", "gear",
             "carx_top", "carx_front",
             "IcnTpmsLang_En", "IcnTpmsLang_Ds", "IcnTpmsSwap_En", "IcnTpmsSwap_Ds"):
    KIT["hmi/%s.png" % _png] = os.path.join(TPMS, "hmi", "%s.png" % _png)
# The software route. The wrapper is a real script and has to be the real one:
# its paths get rewritten like every other text file here. The library and the
# spliced service pack are stood in for - the library needs an ARM build that
# is not always to hand, and the pack must never be in this repo because it
# carries Mazda's own init script verbatim. Nothing in the installer looks
# inside either beyond ble.bts's magic and size, which the stand-in has.
KIT["tpms-bds-wrapper.sh"] = os.path.join(HERE, "tpms-bds-wrapper.sh")
FAKE_SO = b"\x7fELF" + b"\0" * 4000
FAKE_BTS = b"BTSB" + b"\0" * 50000
STOCK_STAGE = b"#!/bin/sh\n\n"          # /jci/scripts/stage_wifi.sh on 74.00.331
STOCK_BDS = b"#!/bin/sh\necho stock bds\n"   # stands in for the real /jci/bds/bds
BUSYBOX = os.environ.get("BUSYBOX")
if BUSYBOX in ("none", "sh"):
    BUSYBOX = None                      # BUSYBOX=none forces plain /bin/sh
elif not BUSYBOX:
    BUSYBOX = shutil.which("busybox")
SH = [BUSYBOX, "sh"] if BUSYBOX else ["sh"]
_RUNTIME_PATH = None


def runtime_path():
    """CAR_OPENSSL selects the actual CMU OpenSSL via qemu, hiding PC SHA.

    The extracted car BusyBox has no sha256sum applet. Keep host utilities
    for fixture plumbing, but do not accidentally verify with the PC hasher.
    """
    global _RUNTIME_PATH
    target = os.environ.get("CAR_OPENSSL")
    if not target:
        return os.environ.get("PATH", "")
    if _RUNTIME_PATH is None:
        folder = Path(tempfile.mkdtemp(prefix="tpms-car-tools-"))
        atexit.register(shutil.rmtree, folder, True)
        for directory in ("/usr/local/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin"):
            if not Path(directory).is_dir():
                continue
            for path in Path(directory).iterdir():
                if path.is_file() and path.name not in ("sha256sum", "openssl"):
                    dst = folder / path.name
                    if not dst.exists():
                        dst.symlink_to(path.resolve())
        (folder / "openssl").symlink_to(Path(target).resolve())
        _RUNTIME_PATH = str(folder)
    return _RUNTIME_PATH


def guard_standalone_shell(stub_dir):
    """Refuse to run under a shell that ignores PATH for `mount`.

    A full Linux BusyBox built with the standalone shell runs its OWN mount
    applet and never looks at PATH, so the stub in stub_dir is bypassed and
    `mount -o remount,ro /` hits the real root filesystem. That is not
    hypothetical: it remounted this machine's root read-only twice before the
    cause was found. busybox-w32, which this suite was written against, has no
    mount applet and so was never affected.

    Run with BUSYBOX=none to use /bin/sh, or install busybox-w32.
    """
    try:
        env = dict(os.environ, PATH=stub_dir + os.pathsep + os.environ.get("PATH", ""))
        out = subprocess.run(SH + ["-c", "command -v mount"], env=env,
                             capture_output=True, text=True, timeout=20).stdout.strip()
    except Exception:
        return                          # cannot tell; the stub probably works
    if out and not out.startswith(stub_dir):
        sys.exit(
            "refusing to run: this shell resolves `mount` to %r, not the stub in\n"
            "  %s\n"
            "so the scripts under test would remount YOUR root filesystem.\n"
            "Re-run with BUSYBOX=none (plain /bin/sh), or use busybox-w32 on Windows."
            % (out, stub_dir))


def rewrite(text, t):
    t = t.replace("\\", "/")
    for a in ("/data_persist", "/data/integration", "/jci/", "/lib/modules", "/sys/module",
              "/tmp/tpms", "/usr/bin/lua", "/usr/bin/dbus-send", "/proc/uptime"):
        text = text.replace(a, "@T@" + a)
    text = re.sub(r"\[ -d /data \]", "[ -d @T@/data ]", text)
    return text.replace("@T@", t)


STUB = '#!/bin/sh\necho "%s $*" >> "@T@/stub.log"\n%s\n'


class Car:
    def __init__(self):
        self.t = tempfile.mkdtemp(prefix="tpms-car-").replace("\\", "/")
        t = self.t
        for d in ("jci/scripts", "jci/bds", "data_persist", "data", "lib/modules/3.0.35/kernel/drivers/usb/class",
                  "sys/module", "tmp", "usr/bin", "proc", "usb/tpms-kit/hmi", "bin"):
            os.makedirs(os.path.join(t, d), exist_ok=True)
        self.write("jci/scripts/stage_wifi.sh", STOCK_STAGE)
        os.chmod(os.path.join(t, "jci/scripts/stage_wifi.sh"), 0o755)   # as the firmware ships it
        self.write("jci/bds/bds", STOCK_BDS)
        os.chmod(os.path.join(t, "jci/bds/bds"), 0o755)
        self.write("usb/tpms-kit/libtpms-v3.so", FAKE_SO)
        self.write("usb/tpms-kit/ble.bts", FAKE_BTS)
        self.write("lib/modules/3.0.35/kernel/drivers/usb/class/cdc-acm.ko", b"ko")
        self.write("proc/uptime", b"123.45 100.00\n")
        self.stub("usr/bin/lua", "lua", 'touch "@T@/data_persist/tpms/disabled"; exit 3')
        self.stub("bin/mount", "mount", '[ -f "@T@/mount-fails" ] && exit 1; exit 0')
        self.stub("bin/insmod", "insmod", 'mkdir -p "@T@/sys/module/cdc_acm"')
        self.stub("bin/tcpsvd", "tcpsvd", "exit 0")
        # never the real thing, whatever runs here
        self.stub("bin/reboot", "reboot", "exit 0")
        self.stub("usr/bin/dbus-send", "dbus-send", '[ -f "@T@/dbus-fails" ] && exit 1; exit 0')
        for name, src in KIT.items():
            # the pictures are bytes; only the text files get the path rewrite
            if name.endswith((".png", ".jpg", ".gif", ".so", ".bts")):
                with open(src, "rb") as f:
                    self.write("usb/tpms-kit/" + name, f.read())
                continue
            with open(src, encoding="utf-8") as f:
                text = f.read()
            self.write("usb/tpms-kit/" + name, rewrite(text, t).encode("utf-8"))
        for name in ("tpms-install.sh", "tpms-rollback.sh", "tpms-touch.sh",
                     "tpms-precheck.sh", "tpms-kit-check.sh", "install-patches.sh"):
            with open(os.path.join(HERE, name), encoding="utf-8") as f:
                self.write("usb/" + name, rewrite(f.read(), t).encode("utf-8"))

        self.write("usb/tpms-v3.sh", b"#!/bin/sh\nexit 0\n")
        self.write("usb/TPMS-BUILD-INFO.txt", ("version: %s\nbranch: fixture\ncommit: fixture\n" % VERSION).encode())
        if BUSYBOX:
            # Use the real car ash + SHA applet in nested checker calls too.
            for applet in ("sh",):
                self.stub("bin/" + applet, applet,
                          'exec "%s" %s "$@"' % (BUSYBOX, applet))
        self.seal()

    def seal(self):
        """Seal a fixture only after path rewrites/stubs, before corrupting it."""
        usb = Path(self.t) / "usb"
        lines = []
        for p in sorted(usb.rglob("*")):
            name = p.relative_to(usb).as_posix()
            if p.is_file() and name != "TPMS-SHA256SUMS.txt" and not name.endswith(".up"):
                lines.append("%s  %s\n" % (hashlib.sha256(p.read_bytes()).hexdigest(), name))
        self.write("usb/TPMS-SHA256SUMS.txt", "".join(lines).encode())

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

    def stub(self, rel, name, body):
        self.write(rel, (STUB % (name, body)).replace("@T@", self.t).encode())
        os.chmod(os.path.join(self.t, rel), 0o755)

    def run(self, script, *args, env=None):
        e = dict(os.environ)
        e["PATH"] = self.t + "/bin" + os.pathsep + runtime_path()
        e.update(env or {})
        p = subprocess.run(SH + [self.t + "/" + script] + list(args), capture_output=True,
                           text=True, env=e, timeout=120)
        return p.returncode, p.stdout + p.stderr

    def stublog(self):
        return (self.read("stub.log") or b"").decode()

    def tree(self):
        out = {}
        for root, _, files in os.walk(self.t):
            for f in files:
                p = os.path.join(root, f)
                rel = os.path.relpath(p, self.t).replace("\\", "/")
                if not rel.startswith("usb/") and rel not in ("stub.log", "dialog.seq"):
                    out[rel] = self.read(rel)
        return out


FAILED = []


def check(name, ok, info=""):
    print("%-40s %s" % (name, "ok" if ok else "FAIL"))
    if not ok:
        FAILED.append(name)
        if info:
            print("    " + str(info).replace("\n", "\n    ")[:1500])


# The screen loader file is shared with the speed widget, which keeps one
# marked block in it. These are the bytes the car actually holds (17 Oct
# 2026): the old, unmarked TPMS loader, then speedmap's block.
DEVJS = "data/integration/developer_mode_GuiConfig.js"
DEVBAK = "data_persist/tpms-backup/developer_mode_GuiConfig.js"
LEGACY_LOADER = (
    b"/* tpms-loader: TPMS add-on for Mazda Connect (dangkhoa116, MIT License).\n"
    b" * Installed as /data/integration/developer_mode_GuiConfig.js by tpms-install.sh.\n"
    b" * /jci/gui/index.html loads that file if it exists, so the add-on needs no\n"
    b" * change to any HMI file. Delete this file (or run tpms-rollback.sh) and\n"
    b" * reboot to take the add-on off the screen.\n"
    b" */\n"
    b'var TPMS_BASE = "../../data_persist/tpms/hmi/";\n'
    b'var TPMS_DATA = "../../tmp/tpms/data.json";\n'
    b"document.write('<script src=\"' + TPMS_BASE + 'tpms.js\" type=\"text/javascript\"><\\/script>');\n")
SPEEDMAP_BLOCK = (
    b"/* speedmap-loader begin: speed widget for Mazda Connect (dangkhoa116, MIT License).\n"
    b" * speedmap-install.sh adds this block to /data/integration/developer_mode_GuiConfig.js,\n"
    b" * which /jci/gui/index.html loads when it exists, so no HMI file is changed. Other\n"
    b" * add-ons' lines in that file (the TPMS loader) are left alone. speedmap-rollback.sh\n"
    b" * takes out this block only; reboot afterwards to take the widget off the screen.\n"
    b" * Paths are relative to /jci/gui/index.html. */\n"
    b"(function () {\n"
    b'    var base = "../../data_persist/speedmap/hmi/";\n'
    b"    document.write('<link rel=\"stylesheet\" type=\"text/css\" href=\"' + base + 'speedmap.css\">');\n"
    b"    document.write('<script src=\"' + base + 'speedmap.js\" type=\"text/javascript\"><\\/script>');\n"
    b"})();\n"
    b"/* speedmap-loader end */\n")
with open(os.path.join(HERE, "tpms-loader.js"), "rb") as _f:
    LOADER = _f.read()


def shared_loader_tests():
    check("kit loader is one marked block",
          LOADER.startswith(b"/* tpms-loader begin") and LOADER.endswith(b"/* tpms-loader end */\n")
          and LOADER.count(b"tpms-loader begin") == 1 and b"\r" not in LOADER)

    def cycle(name, start, installed, after):
        """install, install again, rollback; the file must be exactly as given."""
        c = Car()
        c.write(DEVJS, start)
        # the kit's copy has its paths moved into the fake CMU, comment too
        installed = installed.replace(LOADER, c.read("usb/tpms-kit/tpms-loader.js"))
        rc, out = c.run("usb/tpms-install.sh", "--yes")
        js = c.read(DEVJS) or b""
        check(name + ": install", rc == 0 and js == installed, out + "\n" + repr(js))
        check(name + ": one block of ours", js.count(b"tpms-loader begin") == 1
              and b"/* tpms-loader:" not in js)
        if b"speedmap-loader begin" in start:
            check(name + ": speedmap block kept", SPEEDMAP_BLOCK in js)
        rc, out = c.run("usb/tpms-install.sh", "--yes")
        check(name + ": second install, same file", rc == 0 and c.read(DEVJS) == installed,
              out + "\n" + repr(c.read(DEVJS)))
        rc, out = c.run("usb/tpms-rollback.sh")
        check(name + ": rollback", rc == 0 and c.read(DEVJS) == after, out + "\n" + repr(c.read(DEVJS)))
        check(name + ": no temp files left", not any(c.read(DEVJS + x) for x in (".new", ".keep", ".chk")))
        return c

    # The car today: the old loader, then the speed widget's block.
    cycle("legacy + speedmap", LEGACY_LOADER + SPEEDMAP_BLOCK,
          SPEEDMAP_BLOCK + LOADER, SPEEDMAP_BLOCK)
    # Speed widget installed first, TPMS never.
    c = cycle("speedmap only", SPEEDMAP_BLOCK, SPEEDMAP_BLOCK + LOADER, SPEEDMAP_BLOCK)
    check("speedmap only: backed up, never put back",
          c.read(DEVBAK) == SPEEDMAP_BLOCK)
    # speedmap-boot.sh puts its block back after ours when it was dropped.
    cycle("block + speedmap after it", LOADER + SPEEDMAP_BLOCK,
          SPEEDMAP_BLOCK + LOADER, SPEEDMAP_BLOCK)
    # A last line with no newline: ours still starts on a line of its own,
    # and every byte of speedmap's block stays.
    cycle("speedmap, no final newline", SPEEDMAP_BLOCK[:-1],
          SPEEDMAP_BLOCK + LOADER, SPEEDMAP_BLOCK)
    # Speedmap's block in the middle, with JCI's developer line around it.
    dev = b"guiConfig._setDeveloperMode(true);\n"
    cycle("dev + legacy + speedmap + dev", dev + LEGACY_LOADER + SPEEDMAP_BLOCK + dev,
          dev + SPEEDMAP_BLOCK + dev + LOADER, dev + SPEEDMAP_BLOCK + dev)

    # A file with only TPMS in it goes, or JCI's own file comes back.
    c = Car()
    c.write(DEVJS, LEGACY_LOADER)
    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback of a legacy-only file deletes it", rc == 0 and c.read(DEVJS) is None, out)
    c = Car()
    c.write(DEVJS, LOADER + b"\n  \n")
    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback: blank lines left count as empty", rc == 0 and c.read(DEVJS) is None, out)
    c = Car()
    c.write(DEVJS, LEGACY_LOADER)
    c.write(DEVBAK, dev)
    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback of a TPMS-only file restores JCI's", rc == 0 and c.read(DEVJS) == dev, out)
    for bad in (LEGACY_LOADER, SPEEDMAP_BLOCK):
        c = Car()
        c.write(DEVJS, LOADER)
        c.write(DEVBAK, bad)
        rc, out = c.run("usb/tpms-rollback.sh")
        check("rollback never restores a backup holding a loader", rc == 0 and c.read(DEVJS) is None, out)

    # One of ours that is not closed: nothing is touched, by either script.
    for name, start in (("block without end", LOADER.replace(b"/* tpms-loader end */\n", b"") + SPEEDMAP_BLOCK),
                        ("legacy without tpms.js", LEGACY_LOADER[:LEGACY_LOADER.index(b"document.write")] + SPEEDMAP_BLOCK)):
        c = Car()
        c.write(DEVJS, start)
        before = c.tree()
        rc, out = c.run("usb/tpms-install.sh", "--yes")
        check(name + ": install refuses, nothing changed", rc != 0 and c.tree() == before, out)
        rc, out = c.run("usb/tpms-rollback.sh")
        check(name + ": rollback leaves the file", rc != 0 and c.read(DEVJS) == start, out)


def main():
    print("shell:", " ".join(SH))

    c = Car()
    guard_standalone_shell(c.t + "/bin")
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh")
    check("dry run changes nothing", rc == 0 and c.tree() == before and "DRY RUN" in out, out)

    rc, out = c.run("usb/tpms-install.sh", "--yes")
    stage = c.read("jci/scripts/stage_wifi.sh").decode()
    check("install succeeds", rc == 0 and "DONE" in out, out)
    hooks = [l for l in stage.splitlines() if "tpms-boot" in l]
    check("hook added once", len(hooks) == 1 and stage.startswith(STOCK_STAGE.decode()), stage)
    check("hook is backgrounded", hooks and hooks[0].split("   #")[0].rstrip().endswith("&"), stage)
    check("stage_wifi.sh backed up (original)", c.read("data_persist/tpms-backup/stage_wifi.sh") == STOCK_STAGE)
    check("backup also on the stick", c.read("usb/tpms-backup/stage_wifi.sh") == STOCK_STAGE)
    check("loader installed", b"tpms-loader" in (c.read("data/integration/developer_mode_GuiConfig.js") or b""))
    # Without --sw the wrapper never leaves the stick: a board install must
    # not put anything near bds.
    BOARD_KIT = [n for n in KIT if n != "tpms-bds-wrapper.sh"]
    check("kit copied", all(c.read("usb/tpms-kit/" + n) == c.read("data_persist/tpms/" + n) for n in BOARD_KIT))
    check("a board install leaves bds alone", c.read("jci/bds/bds") == STOCK_BDS
          and c.read("jci/bds/bds.real") is None and c.read("jci/bds/libtpms-v3.so") is None)
    check("a board install says so in the route file",
          (c.read("data_persist/tpms/route") or b"").strip() == b"board")
    log = c.stublog()
    check("root fs remounted rw then ro", "mount -o remount,rw /" in log and log.rstrip().endswith("mount -o remount,ro /"), log)
    rc, out = c.run("jci/scripts/stage_wifi.sh", env={"TPMS_BOOT_DELAY": "0"})
    check("stage_wifi.sh still valid sh", subprocess.run(SH + ["-n", c.t + "/jci/scripts/stage_wifi.sh"]).returncode == 0)
    STAGE_P = os.path.join(c.t, "jci/scripts/stage_wifi.sh")
    check("stage_wifi.sh stays executable", os.stat(STAGE_P).st_mode & 0o777 == 0o755, oct(os.stat(STAGE_P).st_mode))

    # 25 Oct 2026: another kit cp'd its copy over stage_wifi.sh with the car's
    # BusyBox, which gives the SOURCE's mode: 644, and the service manager
    # could no longer run it - no hook ran. A reinstall puts 755 back.
    cx = Car()
    cx.run("usb/tpms-install.sh", "--yes")
    SX = os.path.join(cx.t, "jci/scripts/stage_wifi.sh")
    os.chmod(SX, 0o644)
    rc, out = cx.run("usb/tpms-install.sh")
    check("dry run names a stage_wifi.sh that lost its execute bit",
          rc == 0 and "NOT executable" in out and os.stat(SX).st_mode & 0o777 == 0o644, out)
    rc, out = cx.run("usb/tpms-install.sh", "--yes")
    check("reinstall makes stage_wifi.sh executable again",
          rc == 0 and os.stat(SX).st_mode & 0o777 == 0o755 and "execute bit" in out, out)
    check("...with the hook still there once",
          len([l for l in cx.read("jci/scripts/stage_wifi.sh").splitlines() if b"tpms-boot" in l]) == 1,
          cx.read("jci/scripts/stage_wifi.sh"))
    os.chmod(SX, 0o644)
    rc, out = cx.run("usb/tpms-rollback.sh")
    check("rollback leaves stage_wifi.sh stock and executable",
          rc == 0 and cx.read("jci/scripts/stage_wifi.sh") == STOCK_STAGE and os.stat(SX).st_mode & 0o777 == 0o755, out)

    c2 = Car()
    c2.run("usb/tpms-install.sh", "--yes")
    t0 = time.time()
    # tpms-boot.sh sleeps 20 s in the background. Output to a file, not a pipe:
    # on Windows a background child keeps an inherited pipe open.
    with open(c2.t + "/stage.out", "w") as o:
        e = dict(os.environ, PATH=c2.t + "/bin" + os.pathsep + os.environ.get("PATH", ""))
        rc = subprocess.call(SH + [c2.t + "/jci/scripts/stage_wifi.sh"], stdout=o, stderr=o, env=e)
    check("stage_wifi.sh returns at once", rc == 0 and time.time() - t0 < 5, "%.1f s" % (time.time() - t0))
    c2.write("data_persist/tpms/disabled", b"")

    rc, out = c.run("usb/tpms-install.sh", "--yes")
    stage = c.read("jci/scripts/stage_wifi.sh").decode()
    check("second install: still one hook", rc == 0 and len([l for l in stage.splitlines() if "tpms-boot" in l]) == 1, out)
    check("second install: backup still original", c.read("data_persist/tpms-backup/stage_wifi.sh") == STOCK_STAGE)

    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback succeeds", rc == 0, out)
    check("rollback: stage_wifi.sh is stock again", c.read("jci/scripts/stage_wifi.sh") == STOCK_STAGE)
    check("rollback: loader removed", c.read("data/integration/developer_mode_GuiConfig.js") is None)
    check("rollback: disabled flag set", c.read("data_persist/tpms/disabled") is not None)
    check("rollback: files kept without --purge", c.read("data_persist/tpms/tpmsd.lua") is not None)
    rc, out = c.run("usb/tpms-rollback.sh", "--purge")
    check("purge deletes the folder, keeps backups", c.read("data_persist/tpms/tpmsd.lua") is None
          and c.read("data_persist/tpms-backup/stage_wifi.sh") == STOCK_STAGE, out)

    # stage_wifi.sh changed after the install (firmware update): rollback
    # must only drop our line, not put the old backup back.
    c = Car()
    c.run("usb/tpms-install.sh", "--yes")
    newer = b"#!/bin/sh\necho newer firmware\n"
    hook = [l for l in c.read("jci/scripts/stage_wifi.sh").splitlines(True) if b"tpms-boot" in l]
    c.write("jci/scripts/stage_wifi.sh", newer + b"".join(hook))
    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback keeps a newer stage_wifi.sh", rc == 0 and c.read("jci/scripts/stage_wifi.sh") == newer, out)

    c = Car()
    dev = b"guiConfig._setDeveloperMode(true);\n"
    c.write("data/integration/developer_mode_GuiConfig.js", dev)
    rc, out = c.run("usb/tpms-install.sh", "--yes")
    js = c.read("data/integration/developer_mode_GuiConfig.js") or b""
    check("developer file kept + loader added", rc == 0 and js.startswith(dev) and b"tpms-loader" in js, out)
    check("developer file backed up", c.read("data_persist/tpms-backup/developer_mode_GuiConfig.js") == dev)
    c.run("usb/tpms-rollback.sh")
    check("rollback puts developer file back", c.read("data/integration/developer_mode_GuiConfig.js") == dev)

    shared_loader_tests()

    if os.name == "nt":
        # busybox-w32's grep reads files in text mode and never sees \r. The
        # check works on the car's Linux BusyBox (same one as the WCP kit).
        print("%-40s %s" % ("CRLF kit file refused", "skipped on Windows"))
    else:
        c = Car()
        c.write("usb/tpms-kit/tpmsd.lua", c.read("usb/tpms-kit/tpmsd.lua").replace(b"\n", b"\r\n"))
        before = c.tree()
        rc, out = c.run("usb/tpms-install.sh", "--yes")
        check("CRLF kit file refused, nothing changed", rc != 0 and c.tree() == before and "CHANGED tpms-kit/tpmsd.lua" in out, out)
        rc, out = c.run("usb/tpms-install.sh", "--yes", "--no-kit-check")
        check("dev bypass still refuses CRLF", rc != 0 and "line endings" in out, out)

    c = Car()
    os.remove(os.path.join(c.t, "jci/scripts/stage_wifi.sh"))
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--yes")
    check("missing stage_wifi.sh refused", rc != 0 and c.tree() == before, out)

    c = Car()
    c.write("mount-fails", b"")
    rc, out = c.run("usb/tpms-install.sh", "--yes")
    check("remount failure: stage_wifi.sh untouched", rc != 0 and c.read("jci/scripts/stage_wifi.sh") == STOCK_STAGE, out)
    os.remove(os.path.join(c.t, "mount-fails"))
    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback after failed install", rc == 0 and c.read("data/integration/developer_mode_GuiConfig.js") is None, out)

    c = Car()
    c.run("usb/tpms-install.sh", "--yes")
    c.write("stub.log", b"")
    t0 = time.time()
    rc, out = c.run("data_persist/tpms/tpms-boot.sh", env={"TPMS_BOOT_DELAY": "0"})
    log = c.stublog()
    d = c.t + "/data_persist/tpms"
    check("boot: loads cdc-acm", "insmod " + c.t + "/lib/modules/3.0.35/kernel/drivers/usb/class/cdc-acm.ko" in log, log)
    check("boot: rotation service on loopback", "tcpsvd -E 127.0.0.1 8766 " in log and d + "/tpms-cmd.lua --map " + d + "/map" in log, log)
    check("boot: daemon with the right args", "lua " + d + "/tpmsd.lua --dev /dev/ttyACM0 --out " + c.t + "/tmp/tpms/data.json --map " + d + "/map" in log, log)
    check("boot: stops once disabled", rc == 0 and b"disabled, stopping" in (c.read("tmp/tpms/boot.log") or b""),
          (c.read("tmp/tpms/boot.log") or b"").decode())
    c.write("stub.log", b"")
    rc, out = c.run("data_persist/tpms/tpms-boot.sh", env={"TPMS_BOOT_DELAY": "0"})
    check("boot: does nothing when disabled", rc == 0 and c.stublog() == "", c.stublog())

    c = Car()
    c.run("usb/tpms-install.sh", "--yes")
    stage = c.read("jci/scripts/stage_wifi.sh")
    rc, out = c.run("usb/tpms-rollback.sh", "--off")
    check("--off: disabled, nothing else changed", rc == 0 and c.read("data_persist/tpms/disabled") is not None
          and c.read("jci/scripts/stage_wifi.sh") == stage
          and c.read("data/integration/developer_mode_GuiConfig.js") is not None, out)
    rc, out = c.run("usb/tpms-install.sh", "--yes")
    check("install again switches back on", rc == 0 and c.read("data_persist/tpms/disabled") is None, out)


    c = Car()
    c.stub("bin/mount", "mount", 'case "$*" in *remount,ro*) exit 1 ;; esac; exit 0')
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("busy root remount is reported honestly", rc == 0 and "remains writable until restart" in out
          and "root fs back to read-only" not in out, out)

    # ---------------------------------------------------------- software route
    # The route that reads the tyres through the car's own Bluetooth chip. It
    # is the only part of this installer that touches bds, so every check here
    # is really the same question: can the car always get its real bds back?
    c = Car()
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--sw")
    check("--sw dry run changes nothing", rc == 0 and c.tree() == before and "DRY RUN" in out, out)

    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("--sw installs", rc == 0 and "DONE" in out, out)
    check("the wrapper is now bds", b"TPMS bds wrapper, production" in (c.read("jci/bds/bds") or b""))
    check("the real bds is kept beside it, byte for byte", c.read("jci/bds/bds.real") == STOCK_BDS)
    check("the backup is the real bds, byte for byte", c.read("data_persist/tpms-backup/bds") == STOCK_BDS)
    check("the backup is on the stick too", c.read("usb/tpms-backup/bds") == STOCK_BDS)
    check("the library sits next to bds", c.read("jci/bds/libtpms-v3.so") == FAKE_SO)
    check("the spliced pack is on data_persist, not the rootfs",
          c.read("data_persist/tpms/ble.bts") == FAKE_BTS and c.read("jci/bds/ble.bts") is None)
    check("the route file says sw", (c.read("data_persist/tpms/route") or b"").strip() == b"sw")
    check("the first 10 starts will keep their logs",
          (c.read("data_persist/tpms/keep-logs") or b"").strip() == b"10", c.read("data_persist/tpms/keep-logs"))
    check("a fresh install clears any old self-disable",
          c.read("data_persist/tpms/bds-off") is None and c.read("data_persist/tpms/bds-fails") is None)
    check("the rootfs went rw and came back ro",
          c.stublog().rstrip().endswith("mount -o remount,ro /"), c.stublog())

    # The boot script has to read the FIFO, not the board's tty, and must not
    # go looking for cdc-acm: on this route there is no USB device at all.
    c.write("stub.log", b"")
    c.run("jci/scripts/stage_wifi.sh", env={"TPMS_BOOT_DELAY": "0"})
    time.sleep(1)
    log = c.stublog()
    check("sw boot: the daemon reads the fifo", "tpms.fifo" in log and "ttyACM0" not in log, log)
    check("sw boot: no cdc-acm is loaded", "insmod" not in log, log)

    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback puts the real bds back, byte for byte", c.read("jci/bds/bds") == STOCK_BDS, out)
    check("rollback takes the wrapper's leftovers with it",
          c.read("jci/bds/bds.real") is None and c.read("jci/bds/libtpms-v3.so") is None, out)
    check("rollback clears the wrapper's own switch", c.read("data_persist/tpms/bds-off") is None, out)

    # A rollback that cannot reach the rootfs must still leave the car able to
    # boot a stock bds, and must say so rather than claiming success.
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    c.write("mount-fails", b"")
    rc, out = c.run("usb/tpms-rollback.sh")
    check("a rollback that cannot remount still switches the wrapper off",
          (c.read("data_persist/tpms/bds-off") or b"") != b"", out)
    check("and says the wrapper is still there", "remount,rw failed" in out or "still in" in out, out)
    os.remove(os.path.join(c.t, "mount-fails"))
    rc, out = c.run("usb/tpms-rollback.sh")
    check("running it again finishes the job", c.read("jci/bds/bds") == STOCK_BDS, out)

    # Never wrap a wrapper. If bds.real is there but bds is not ours, we no
    # longer know what the real bds is, so the only safe move is to refuse.
    c = Car()
    c.write("jci/bds/bds.real", b"something else")
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("refuses when bds.real exists but bds is not our wrapper",
          rc != 0 and c.tree() == before, out)

    c = Car()
    c.write("usb/tpms-kit/ble.bts", b"NOTBTSB" + b"\0" * 50000)
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("refuses a pack that is not a BTS script", rc != 0 and c.tree() == before, out)

    c = Car()
    c.write("usb/tpms-kit/ble.bts", b"BTSB" + b"\0" * 100)
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("refuses a pack too small to hold the BLE block", rc != 0 and c.tree() == before, out)

    c = Car()
    os.remove(os.path.join(c.t, "usb/tpms-kit/libtpms-v3.so"))
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("refuses with no library to preload", rc != 0 and c.tree() == before, out)


    # ------------------------------------- the invariant, under failure injection
    # One property matters more than every other check in this file: whatever
    # goes wrong, the car must end up able to run a real bds. So break each
    # step of the --sw install in turn and assert it every time.
    #
    #   /jci/bds/bds is EITHER the stock bds,
    #   OR our wrapper with a real, executable bds.real beside it.
    #
    # Anything else is a car that does not come back.
    def bds_ok(car):
        bds = car.read("jci/bds/bds")
        if bds == STOCK_BDS:
            return True, "stock"
        if bds and b"TPMS bds wrapper, production" in bds:
            real = car.read("jci/bds/bds.real")
            if real == STOCK_BDS:
                return True, "wrapper + good bds.real"
            return False, "wrapper but bds.real is %r" % (real and real[:40])
        return False, "bds is neither stock nor our wrapper: %r" % (bds and bds[:40])

    def injected(name, prepare):
        c = Car()
        prepare(c)
        rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
        ok, why = bds_ok(c)
        check("broken %s: the car can still run bds (%s)" % (name, why), ok, out)
        # and it must not pretend it worked
        if rc == 0:
            check("broken %s: the installer reported failure" % name, False, out)
        return c

    injected("remount", lambda c: c.write("mount-fails", b""))
    injected("bds.real (a directory in the way)",
             lambda c: os.makedirs(os.path.join(c.t, "jci/bds/bds.real"), exist_ok=True))
    injected("library copy (a directory in the way)",
             lambda c: os.makedirs(os.path.join(c.t, "jci/bds/libtpms-v3.so"), exist_ok=True))
    injected("wrapper copy (a directory in the way)",
             lambda c: os.makedirs(os.path.join(c.t, "jci/bds/bds.new"), exist_ok=True))
    injected("missing wrapper in the kit",
             lambda c: os.remove(os.path.join(c.t, "usb/tpms-kit/tpms-bds-wrapper.sh")))
    injected("a wrapper that is not ours",
             lambda c: c.write("usb/tpms-kit/tpms-bds-wrapper.sh", b"#!/bin/sh exit 0"))

    # Rollback has the same property, from the other end.
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    os.remove(os.path.join(c.t, "data_persist/tpms-backup/bds"))
    rc, out = c.run("usb/tpms-rollback.sh")
    ok, why = bds_ok(c)
    check("rollback with no backup falls back to bds.real (%s)" % why,
          ok and c.read("jci/bds/bds") == STOCK_BDS, out)

    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    os.remove(os.path.join(c.t, "data_persist/tpms-backup/bds"))
    os.remove(os.path.join(c.t, "jci/bds/bds.real"))
    rc, out = c.run("usb/tpms-rollback.sh")
    check("rollback with nothing to restore refuses and says so",
          rc != 0 and "NO real bds" in out, out)
    check("...and leaves the wrapper switched off, so bds still starts stock",
          (c.read("data_persist/tpms/bds-off") or b"") != b"", out)

    # Install, rollback, install again - the cycle an owner actually does.
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    c.run("usb/tpms-rollback.sh")
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    ok, why = bds_ok(c)
    check("install -> rollback -> install again works (%s)" % why, ok and rc == 0, out)
    check("and the second install did not back up the wrapper as if it were bds",
          c.read("data_persist/tpms-backup/bds") == STOCK_BDS)

    # A board install on top of a software one must REFUSE. Flipping the route
    # while leaving the wrapper live would give half of each: the library
    # still preloading and reaching for the radio, writing to a FIFO the
    # daemon is no longer reading. Found by this suite, not on the car.
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    rc, out = c.run("usb/tpms-install.sh", "--yes")
    check("a board install on top of a software one is refused", rc != 0, out)
    check("...and names the command that gets you out", "tpms-rollback.sh" in out, out)
    check("...and changes nothing: the route is still sw",
          (c.read("data_persist/tpms/route") or b"").strip() == b"sw", out)
    ok, why = bds_ok(c)
    check("...and bds is untouched (%s)" % why, ok, out)

    # The documented way round works.
    c.run("usb/tpms-rollback.sh")
    rc, out = c.run("usb/tpms-install.sh", "--yes")
    check("rollback then board install works", rc == 0, out)
    check("and bds is stock again", c.read("jci/bds/bds") == STOCK_BDS, out)

    # --keep-route (1.0.12): MZD Store updates TPMS with one fixed command, so
    # the installer keeps whichever route the car already has. The Store's
    # 1.0.11 update ran "--yes" on a car with the software route and was
    # refused with the board message above (reported, 7 Dec 2026, 20261207-01).
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    rc, out = c.run("usb/tpms-install.sh", "--yes", "--keep-route")
    check("--keep-route on a software install: updates, no refusal", rc == 0 and "DONE" in out, out)
    check("...the route is still sw", (c.read("data_persist/tpms/route") or b"").strip() == b"sw", out)
    ok, why = bds_ok(c)
    check("...and the wrapper still wraps a good bds (%s)" % why, ok and why.startswith("wrapper"), out)
    check("...and the backup is still the stock bds, not the wrapper",
          c.read("data_persist/tpms-backup/bds") == STOCK_BDS, out)
    c = Car()
    c.run("usb/tpms-install.sh", "--yes")
    rc, out = c.run("usb/tpms-install.sh", "--yes", "--keep-route")
    check("--keep-route on a board install: stays board, bds stock",
          rc == 0 and c.read("jci/bds/bds") == STOCK_BDS
          and (c.read("data_persist/tpms/route") or b"board").strip() != b"sw", out)
    c = Car()
    rc, out = c.run("usb/tpms-install.sh", "--yes", "--keep-route")
    check("--keep-route on a car without TPMS: the board route, bds stock",
          rc == 0 and c.read("jci/bds/bds") == STOCK_BDS, out)
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--keep-route")
    check("--keep-route dry run changes nothing", rc == 0 and c.tree() == before and "DRY RUN" in out, out)

    # 1.0.13 (review, 8 Dec 2026): the software route with bds stock again.
    # The Store's Remove runs tpms-rollback.sh (stock bds, route file kept);
    # its next Install ran the board route, "DONE", and no tyres.
    c = Car()
    c.run("usb/tpms-install.sh", "--sw", "--yes")
    c.run("usb/tpms-rollback.sh")
    rc, out = c.run("usb/tpms-install.sh", "--yes", "--keep-route")
    ok, why = bds_ok(c)
    check("--keep-route after the Store's remove: the software route again (%s)" % why,
          rc == 0 and why.startswith("wrapper")
          and (c.read("data_persist/tpms/route") or b"").strip() == b"sw", out)
    check("...said once", out.count("keeping it (--keep-route)") == 1, out)

    # A reflash: stock bds of the NEW firmware, /data_persist kept with the
    # old firmware's bds as the backup. Nothing may ever put that one back.
    NEW_BDS = STOCK_BDS + b"# firmware 74.00.999\n"
    def reflashed():
        c = Car()
        c.run("usb/tpms-install.sh", "--sw", "--yes")
        for f in ("jci/bds/bds.real", "jci/bds/libtpms-v3.so"):
            os.remove(os.path.join(c.t, f))
        c.write("jci/bds/bds", NEW_BDS)
        return c
    c = reflashed()
    rc, out = c.run("usb/tpms-install.sh", "--yes", "--keep-route")
    check("--keep-route after a reflash: the software route over the NEW bds",
          rc == 0 and b"TPMS bds wrapper, production" in (c.read("jci/bds/bds") or b"")
          and c.read("jci/bds/bds.real") == NEW_BDS, out)
    check("...the backup is now the new bds, the old one kept as bds.old",
          c.read("data_persist/tpms-backup/bds") == NEW_BDS
          and c.read("data_persist/tpms-backup/bds.old") == STOCK_BDS, out)
    rc, out = c.run("usb/tpms-rollback.sh")
    check("...and its rollback gives back the NEW bds", c.read("jci/bds/bds") == NEW_BDS, out)

    c = reflashed()
    os.makedirs(os.path.join(c.t, "jci/bds/libtpms-v3.so"), exist_ok=True)   # the install fails
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("a failed --sw install after a reflash leaves the NEW bds, not the old one",
          rc != 0 and c.read("jci/bds/bds") == NEW_BDS, out)

    # The trial wrapper still armed: --keep-route refuses, never a board install over it.
    c = Car()
    c.write("jci/bds/bds", b"#!/bin/sh\n# tpms-v3 trial wrapper\nexec /jci/bds/bds.orig\n")
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--yes", "--keep-route")
    check("--keep-route with the trial armed refuses and changes nothing",
          rc != 0 and "trial is still armed" in out and c.tree() == before, out)

    # The other direction needs no ceremony: --sw on top of a board install.
    c = Car()
    c.run("usb/tpms-install.sh", "--yes")
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    ok, why = bds_ok(c)
    check("a software install on top of a board one just works (%s)" % why, ok and rc == 0, out)
    check("and the route follows", (c.read("data_persist/tpms/route") or b"").strip() == b"sw", out)

    # The trip tool's wrapper still armed: refuse before touching anything,
    # and say which command restores the stock bds.
    c = Car()
    c.write("jci/bds/bds", b"#!/bin/sh\n# tpms-v3 trial wrapper. Self-disables\nexec /jci/bds/bds.real \"$@\"\n")
    c.write("jci/bds/bds.real", STOCK_BDS)
    before = c.tree()
    rc, out = c.run("usb/tpms-install.sh", "--sw", "--yes")
    check("an armed trial is refused", rc != 0 and "trial is still armed" in out, out)
    check("...and names its own off command", "tpms-v3.sh off" in out, out)
    check("...and changes nothing", c.tree() == before, out)

    touch_tests(bds_ok)

    print("FAILED %d: %s" % (len(FAILED), ", ".join(FAILED)) if FAILED else "all tests passed")
    return 1 if FAILED else 0


# The touch kit: Mazda's update dialog runs install-patches.sh, which hands
# over to tpms-touch.sh. jci-dialog is a stub that answers from a queue of
# button codes (0 = first button, 1 = second, 2 = third) and logs its text.
DIALOG_STUB = '''#!/bin/sh
echo "jci-dialog $*" >> "@T@/stub.log"
case "$*" in *--info*) exit 0 ;; esac
N=`head -n 1 "@T@/dialog.seq" 2>/dev/null`
tail -n +2 "@T@/dialog.seq" > "@T@/dialog.seq.new" 2>/dev/null
mv "@T@/dialog.seq.new" "@T@/dialog.seq"
exit ${N:-2}
'''
TRIAL_STUB = '''#!/bin/sh
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
case "$1" in
    off) echo "v3 off" >> "@T@/stub.log"
         cp "@T@/stock.bds" "@T@/jci/bds/bds"; rm -f "@T@/jci/bds/bds.real" ;;
    *)   echo "  tyres : FL 2.5 FR 2.5 RL 2.4 RR 2.4 bar, 30 30 29 29 C" ;;
esac
'''
TRIAL_BDS = b"#!/bin/sh\n# tpms-v3 trial wrapper. Self-disables\nexec /jci/bds/bds.real \"$@\"\n"


def touch_car(seq):
    c = Car()
    t = c.t
    for name in ("tpms-touch.sh", "install-patches.sh", "tpms-precheck.sh"):
        with open(os.path.join(HERE, name), encoding="utf-8") as f:
            c.write("usb/" + name, rewrite(f.read(), t).encode("utf-8"))
    c.write("usb/tpms-v3.sh", TRIAL_STUB.replace("@T@", t).encode())
    c.write("stock.bds", STOCK_BDS)
    c.write("jci/tools/jci-dialog", DIALOG_STUB.replace("@T@", t).encode())
    os.chmod(os.path.join(t, "jci/tools/jci-dialog"), 0o755)
    c.stub("bin/killall", "killall", "exit 0")
    c.stub("bin/lua", "lua", "exit 0")             # precheck asks `which lua`
    c.write("dialog.seq", ("\n".join(str(s) for s in seq) + "\n").encode())
    c.seal()
    return c


def touch_tests(bds_ok):
    def tlog(c):
        return (c.read("usb/tpms-touch.log") or b"").decode()

    def trun(c):
        # Enter the dedicated install route before existing kit choices.
        c.write("dialog.seq", b"0\n" + (c.read("dialog.seq") or b""))
        r = c.run("usb/install-patches.sh")
        time.sleep(1)            # the last popup is started in the background
        return r

    # Fired early in boot, before the car is up: no dialog, no change.
    c = touch_car([0])
    os.remove(os.path.join(c.t, "jci/tools/jci-dialog"))
    before = c.tree()
    rc, out = trun(c)
    check("touch: car not up yet - nothing done", rc == 0 and c.tree() == before, out + tlog(c))
    check("touch: ...and no payload is entered", not tlog(c), tlog(c))

    c = touch_car([2])
    before = c.tree()
    rc, out = trun(c)
    check("touch: HUY changes nothing", rc == 0 and c.tree() == before, out + tlog(c))
    check("touch: ...and restarts nothing", "SafeReboot" not in c.stublog() and "reboot" not in c.stublog(),
          c.stublog())
    check("touch: the first screen shows the status",
          "CHUA CAI / not installed" in c.stublog(), c.stublog())
    check("touch: ...under the stick's kit version",
          "--title=TPMS %s " % VERSION in c.stublog(), c.stublog())

    # CAI DAT on a stock car: the same install as the terminal's.
    c = touch_car([0])
    rc, out = trun(c)
    ok, why = bds_ok(c)
    check("touch: CAI DAT installs (%s)" % why,
          rc == 75 and ok and why.startswith("wrapper"), out + tlog(c))
    check("touch: ...the software route", (c.read("data_persist/tpms/route") or b"").strip() == b"sw")
    check("touch: ...after the car check passed", "running tpms-precheck.sh" in tlog(c), tlog(c))
    check("touch: ...says so, then restarts with Mazda's SafeReboot",
          "TPMS installed" in c.stublog() and "Restarting" in c.stublog()
          and "SafeReboot" in c.stublog() and "reboot " not in c.stublog().replace("SafeReboot", ""),
          c.stublog())
    check("touch: ...after the install was written down",
          c.stublog().find("SafeReboot") > c.stublog().find("TPMS installed") >= 0
          and "restarting" in tlog(c), tlog(c))

    # Again on the installed car: the status says so, with the tyres; GO BO.
    c.write("dialog.seq", b"1\n")
    rc, out = trun(c)
    check("touch: an installed car shows INSTALLED and its tyres",
          "DA CAI / INSTALLED " + VERSION in c.stublog() and "FL 2.5" in c.stublog(), c.stublog())
    check("touch: GO BO puts the stock bds back",
          rc == 75 and c.read("jci/bds/bds") == STOCK_BDS, out + tlog(c))
    check("touch: ...and restarts too", c.stublog().count("SafeReboot") == 2, c.stublog())

    # Cancel no longer collects diagnostic files; collection has its own entry.
    c.write("tmp/tpms/v3.log", b"# alive, state 5\n")
    c.write("data_persist/tpms/log/v3.log.prev", b"# the boot before\n")
    c.write("dialog.seq", b"2\n")
    trun(c)
    saved = [d for d in os.listdir(os.path.join(c.t, "usb"))
             if d.startswith(("tpms-logs-", "cmu-logs-"))]
    check("touch: HUY does not collect diagnostics", not saved, repr(saved))
    check("touch: every way out syncs the stick", "trap 'sync' EXIT" in
          open(os.path.join(HERE, "tpms-touch.sh")).read(), "")

    # A trial still armed: switched off first, then installed.
    c = touch_car([0])
    c.write("jci/bds/bds", TRIAL_BDS)
    c.write("jci/bds/bds.real", STOCK_BDS)
    rc, out = trun(c)
    ok, why = bds_ok(c)
    check("touch: an armed trial is switched off first", "v3 off" in c.stublog(), c.stublog())
    check("touch: ...then installed (%s)" % why,
          rc == 75 and ok and why.startswith("wrapper"), out + tlog(c))

    # The car check refuses (a stray bds.real): nothing is installed.
    c = touch_car([0])
    c.write("jci/bds/bds.real", STOCK_BDS)
    rc, out = trun(c)
    check("touch: a failed car check installs nothing",
          rc != 0 and c.read("jci/bds/bds") == STOCK_BDS, out + tlog(c))
    check("touch: ...and says so on screen", "car check did not pass" in c.stublog(), c.stublog())
    check("touch: ...and restarts nothing", "SafeReboot" not in c.stublog(), c.stublog())

    # SafeReboot refused: plain reboot, as the CarPlay kit
    c = touch_car([0])
    c.write("dbus-fails", b"")
    rc, out = trun(c)
    check("touch: SafeReboot refused -> plain reboot", rc == 75 and "SafeReboot" in c.stublog()
          and "\nreboot" in "\n" + c.stublog(), c.stublog())

    # A kit file missing from the stick: say so, change nothing.
    c = touch_car([0])
    os.remove(os.path.join(c.t, "usb/tpms-kit/ble.bts"))
    before = c.tree()
    rc, out = trun(c)
    check("touch: a missing kit file changes nothing", rc != 0 and c.tree() == before, out + tlog(c))
    check("touch: ...and names it", "ble.bts" in c.stublog(), c.stublog())

    # One stick, two touch kits: the launcher asks which (and confirms
    # before the CarPlay kit, which restarts the unit itself).
    c = touch_car([1, 0])
    c.write("usb/wcp-touch.sh", ('#!/bin/sh\necho "wcp payload" >> "%s/stub.log"\n' % c.t).encode())
    before = c.tree()
    rc, out = trun(c)
    check("touch: CARPLAY runs the CarPlay payload, untouched",
          "wcp payload" in c.stublog() and c.tree() == before, c.stublog())
    c.write("dialog.seq", b"0\n2\n")
    rc, out = trun(c)
    check("touch: TPMS then HUY changes nothing", c.tree() == before and "tpms-touch" in tlog(c),
          c.stublog() + tlog(c))
    # TPMS installs and restarts the unit: the launcher offers nothing more.
    c.write("stub.log", b"")
    c.write("dialog.seq", b"0\n0\n0\n")
    rc, out = trun(c)
    ok, why = bds_ok(c)
    check("touch: TPMS + CarPlay stick: install, restart, no other kit after it",
          rc == 0 and ok and "SafeReboot" in c.stublog() and "LAM TIEP" not in c.stublog()
          and "wcp payload" not in c.stublog(), c.stublog())


if __name__ == "__main__":
    sys.exit(main())
