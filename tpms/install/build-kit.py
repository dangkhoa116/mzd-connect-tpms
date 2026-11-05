"""Builds the TPMS kit for the car's USB stick.

    python tpms/install/build-kit.py            -> tpms/dist/
    python tpms/install/build-kit.py E:\\        -> straight onto the stick

Stick root afterwards:
    install-patches.sh  tpms-touch.sh  + the TouchTune trigger        (touch install)
    tpms-precheck.sh  tpms-install.sh  tpms-rollback.sh  tpms-kit/    (terminal install)
    tpms-v3.sh                                                        (in-car check)
    TPMS-INSTALL-STEPS.txt  TPMS-UNINSTALL-STEPS.txt                  (step cards)

Files are copied byte for byte (LF endings) and checked for CR bytes, which
BusyBox sh would choke on.
"""
import hashlib
import os
from pathlib import Path
import subprocess
import re
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TPMS = os.path.dirname(HERE)

ROOT_FILES = {
    "tpms-precheck.sh": os.path.join(HERE, "tpms-precheck.sh"),
    "tpms-install.sh": os.path.join(HERE, "tpms-install.sh"),
    "tpms-rollback.sh": os.path.join(HERE, "tpms-rollback.sh"),
    "TPMS-INSTALL-STEPS.txt": os.path.join(HERE, "TPMS-INSTALL-STEPS.txt"),
    "TPMS-UNINSTALL-STEPS.txt": os.path.join(HERE, "TPMS-UNINSTALL-STEPS.txt"),
}
KIT_FILES = {
    "tpms-boot.sh": os.path.join(HERE, "tpms-boot.sh"),
    "tpms-loader.js": os.path.join(HERE, "tpms-loader.js"),
    "tpmsd.lua": os.path.join(TPMS, "daemon", "tpmsd.lua"),
    "tpms-cmd.lua": os.path.join(TPMS, "daemon", "tpms-cmd.lua"),
    # T611 USB receiver helper, built by ../usb/build.sh for the car's glibc
    "tpms-t611": os.path.join(TPMS, "usb", "tpms-t611"),
    "hmi/tpms.js": os.path.join(TPMS, "hmi", "tpms.js"),
    "hmi/tpms.css": os.path.join(TPMS, "hmi", "tpms.css"),
}
# The pictures. These are PNG for the same reason the stock HMI's 1,641 images
# are: Presto blits a PNG, but has to rasterise an SVG first, and the car is a
# 2012 Cortex-A9. The .svg files stay in the repo as the source; make-png.py
# renders them at the exact sizes tpms.css and tpms.js use.
# The button bar's own icons (make-icons.py), each with its _Ds twin.
for _png in ("car", "stage", "glow", "glow-bad", "scan", "gear",
             "carx_top", "carx_front",
             "IcnTpmsLang_En", "IcnTpmsLang_Ds", "IcnTpmsSwap_En", "IcnTpmsSwap_Ds"):
    KIT_FILES["hmi/%s.png" % _png] = os.path.join(TPMS, "hmi", "%s.png" % _png)

# The software route: the bds wrapper, the library that rides inside bds, and
# the spliced service pack (Mazda's own plus TI's BLE block). Only used when
# tpms-install.sh is given --sw, but always shipped, so the decision can be
# made at the car rather than at the PC.
KIT_FILES["tpms-bds-wrapper.sh"] = os.path.join(HERE, "tpms-bds-wrapper.sh")
KIT_FILES["libtpms-v3.so"] = os.path.join(TPMS, "v3", "libtpms-v3.so")

# The spliced service pack is NOT in this repo and must not be: it contains
# Mazda's own TI128x_INIT.bts verbatim, which is JCI code, the same reason
# sim/rootfs and the jci backup are kept out. Build it with
# tpms/tools/bts-splice.py and keep it outside the workspace; point
# TPMS_BLE_BTS at it, or leave it in the default spot below.
BLE_BTS = os.environ.get("TPMS_BLE_BTS") or os.path.join(
    os.path.expanduser("~"), "Downloads", "bts-keep", "TI128x-INIT-BLE.bts")
KIT_FILES["ble.bts"] = BLE_BTS
ROOT_FILES["TI128x-INIT-BLE.bts"] = BLE_BTS
ROOT_FILES["libtpms-v3.so"] = KIT_FILES["libtpms-v3.so"]
ROOT_FILES["VERSION"] = os.path.join(TPMS, "VERSION")
ROOT_FILES["CREDITS.txt"] = os.path.join(HERE, "CREDITS.txt")
ROOT_FILES["tpms-kit-check.sh"] = os.path.join(HERE, "tpms-kit-check.sh")

# The touch install: Mazda's update dialog, through TouchTune's trigger, runs
# install-patches.sh (our launcher) -> tpms-touch.sh, which drives the same
# tpms-install.sh / tpms-rollback.sh, and tpms-v3.sh to switch a trial off.
LAUNCHER = os.path.join(HERE, "install-patches.sh")   # the launcher shared by all touch kits
ROOT_FILES["tpms-touch.sh"] = os.path.join(HERE, "tpms-touch.sh")
ROOT_FILES["cmu-logs.sh"] = os.path.join(HERE, "cmu-logs.sh")
ROOT_FILES["LOG-STEPS.txt"] = os.path.join(HERE, "LOG-STEPS.txt")
ROOT_FILES["tpms-v3.sh"] = os.path.join(TPMS, "tools", "tpms-v3.sh")
ROOT_FILES["tpms-hci-probe.sh"] = os.path.join(TPMS, "tools", "tpms-hci-probe.sh")   # tpms-v3.sh on-hci
# TouchTune's own trigger files (GPL-3.0, Miatafy) are not in this repo; they
# come from the owner's wireless-CarPlay all-in-one folder, as they are.
TOUCHTUNE = os.environ.get("TPMS_TOUCHTUNE") or os.path.join(
    os.path.expanduser("~"), "Downloads", "mzd-wireless-carplay-v1.0.3-ALL-IN-ONE")
TOUCHTUNE_FILES = ("jci-autoupdate", "LAUNCHER.NAME", "TOUCHTUNE.ID", "LICENSE", "NOTICE",
                   "SOURCE.txt", "go.sh", "dev.html", "mp3title.txt")
TOUCHTUNE_DIRS = ("js", "css", "mp3")
# --- the shared touch launcher ----------------------------------------------
# install-patches.sh is the same file in every kit (TPMS, VIETNAV, ...): it
# only picks one of the *-touch.sh payloads on the stick. Keep this block in
# step with the VIETNAV kit's build-kit.py (mzd-vietnav-hud).
SHARED_MARK = re.compile(rb"^# mzd-touch-launcher: (\d+)$", re.M)
# The first launchers (TPMS, VIETNAV) said this and knew one other kit only.
OLD_MARK = b"the touch launcher for this stick"


def launcher_version(body):
    m = SHARED_MARK.search(body)
    return int(m.group(1)) if m else None


def place_launcher(dest, ours_path):
    """Puts the shared launcher at dest/install-patches.sh without losing any
    kit's payload. Returns None, or an error string (nothing written then)."""
    with open(ours_path, "rb") as f:
        ours = f.read()
    old = os.path.join(dest, "install-patches.sh")
    plan = []                                   # renames, done only if all is well
    # An older stick of ours kept the CarPlay payload as other-touch.sh.
    other = os.path.join(dest, "other-touch.sh")
    wcp = os.path.join(dest, "wcp-touch.sh")
    if os.path.isfile(other) and not os.path.exists(wcp):
        with open(other, "rb") as f:
            if b"wcp-enable.sh" in f.read():
                plan.append((other, wcp))
    if os.path.isfile(old):
        with open(old, "rb") as f:
            body = f.read()
        v = launcher_version(body)
        if v is not None:
            if v > launcher_version(ours):
                print("note: the stick has a newer shared launcher (v%d) - kept" % v)
                ours = None
        elif OLD_MARK not in body:
            # Another kit's own payload (the CarPlay kit's, typically): keep it.
            keep = wcp if b"wcp-enable.sh" in body else other
            leaving = [src for src, _ in plan]
            if (os.path.exists(keep) and keep not in leaving) or any(dst == keep for _, dst in plan):
                return ("%s is another kit's payload and %s already exists - sort "
                        "the stick out by hand" % (old, keep))
            plan.append((old, keep))
    for src, dst in plan:
        os.rename(src, dst)
        print("kept %s as %s" % (os.path.basename(src), os.path.basename(dst)))
    if ours is not None:
        with open(old, "wb") as f:
            f.write(ours)
    return None


# Anything that is really bytes, not text: the CR check below is about shell
# and JS line endings and would reject every PNG on sight.
BINARY_EXT = (".png", ".jpg", ".gif", ".bts", ".so")
# ...and the programs, which have no extension at all
BINARY_NAMES = ("tpms-t611",)


def check(src, dst):
    if not os.path.isfile(src):
        return "%s missing" % src
    if dst.endswith(BINARY_EXT) or os.path.basename(dst) in BINARY_NAMES:
        return None
    with open(src, "rb") as f:
        if b"\r" in f.read() and not dst.endswith(".txt"):
            return "%s has CR bytes - fix line endings first" % src
    return None


def copy(src, dst):
    # Kit names use "/" (hmi/tpms.js); a \\?\ path on Windows takes no "/"
    # at all (Errno 22 after the root files were already written).
    dst = dst.replace("/", os.sep)
    with open(src, "rb") as f:
        data = f.read()
    if dst.endswith(".txt"):
        data = data.replace(b"\r\n", b"\n")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(data)


def version():
    """tpms/VERSION, and the error if tpms.js does not carry the same one."""
    with open(os.path.join(TPMS, "VERSION")) as f:
        v = f.read().strip()
    with open(KIT_FILES["hmi/tpms.js"], encoding="utf-8") as f:
        m = re.search(r'var TPMS_VERSION = "([^"]*)";', f.read())
    if not re.match(r"^\d+\.\d+\.\d+$", v):
        return v, "tpms/VERSION is %r, not x.y.z" % v
    if not m or m.group(1) != v:
        return v, "tpms.js TPMS_VERSION is %s, tpms/VERSION is %s" % (m and m.group(1), v)
    return v, None


# TPMS's own checksum list and build record. Not SHA256SUMS.txt or
# BUILD-INFO.txt: another kit unpacked onto the same stick can bring files of
# those names and would make TPMS refuse a kit that is whole.
MANIFEST = "TPMS-SHA256SUMS.txt"
BUILD_INFO = "TPMS-BUILD-INFO.txt"
# On a stick shared with other kits these may be another kit's bytes (the
# launcher keeps the newest of its kind, TouchTune's trigger and assets, the
# shared Log collector) or carry a common name: not TPMS's to check. The
# author's line is in every TPMS script, which the list does cover.
SHARED = ("install-patches.sh", "cmu-logs.sh", "LOG-STEPS.txt", "VERSION", "CREDITS.txt")


def manifest(dest, names):
    """Only shipped files, never runtime logs/backups or other kits on a USB.

    Paths are data, not shell commands. The command-like TouchTune .up is
    excluded even when supplied by the caller. Standard sha256sum text, LF.
    """
    lines = []
    for name in sorted(set(names)):
        if name == MANIFEST or name.endswith(".up"):
            continue
        if any(c in name for c in "\\\r\n"):
            raise ValueError("unsupported manifest path: %r" % name)
        digest = hashlib.sha256((Path(dest) / name).read_bytes()).hexdigest()
        lines.append("%s  %s\n" % (digest, name))
    target = Path(dest) / MANIFEST
    target.with_suffix(".txt.new").write_bytes("".join(lines).encode("utf-8"))
    target.with_suffix(".txt.new").replace(target)


def git_info():
    def git(*args):
        return subprocess.check_output(["git", "-C", os.path.dirname(TPMS), *args],
                                       text=True).strip()
    return git("branch", "--show-current") or "detached", git("rev-parse", "HEAD")


def longp(path):
    path = os.path.abspath(path)
    return "\\\\?\\" + path if os.name == "nt" and not path.startswith("\\\\") else path


def main():
    dest = sys.argv[1] if len(sys.argv) > 1 else os.path.join(TPMS, "dist")
    dest = longp(dest)
    touch_root = Path(longp(TOUCHTUNE))
    # Validate ALL external inputs before touching an existing stick.
    external = {name: touch_root / name for name in TOUCHTUNE_FILES}
    input_errors = []
    for directory in TOUCHTUNE_DIRS:
        folder = touch_root / directory
        if not folder.is_dir() or not any(p.is_file() for p in folder.rglob("*")):
            input_errors.append("%s missing or empty" % folder)
        else:
            for src in folder.rglob("*"):
                if src.is_file():
                    external[src.relative_to(touch_root).as_posix()] = src
    up = list(touch_root.glob("*.up"))
    if len(up) != 1:
        input_errors.append("expected exactly one TouchTune .up at %s" % TOUCHTUNE)
    else:
        external[up[0].name] = up[0]
    for name, src in external.items():
        if not src.is_file():
            input_errors.append("%s missing" % src)
        elif name.endswith(".sh") and b"\r" in src.read_bytes():
            input_errors.append("%s has CR bytes" % src)
    # Check everything first, so a bad file never leaves a half-built stick.
    errors = [e for name, src in list(ROOT_FILES.items()) + list(KIT_FILES.items())
              + [("install-patches.sh", LAUNCHER)]
              for e in [check(src, name)] if e]
    errors.extend(input_errors)
    ver, err = version()
    if err:
        errors.append(err)
    if errors:
        sys.exit("!! " + "\n!! ".join(errors) + "\nnothing written")
    branch, commit = git_info()
    os.makedirs(dest, exist_ok=True)
    # The launcher shared by all touch kits goes in first: it is the only
    # file another kit might also own, and it fails before anything is written.
    err = place_launcher(dest, LAUNCHER)
    if err:
        sys.exit("!! " + err + "; nothing written")
    # Keep existing trigger/shared assets on a mixed-kit stick. Hash the
    # bytes actually shipped/kept; do not hash unrelated files or logs.
    for name, src in external.items():
        dst = Path(dest) / name
        if not dst.exists():
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dst)
    for name, src in ROOT_FILES.items():
        copy(src, os.path.join(dest, name))
    # The kit goes to tpms-kit.new first and replaces tpms-kit only when it is
    # whole: writing straight into a folder just deleted on a FAT stick can be
    # refused by Windows (13 Oct 2026: "Permission denied" left the stick with
    # no kit at all).
    kit = os.path.join(dest, "tpms-kit")
    new = kit + ".new"
    if os.path.isdir(new):
        shutil.rmtree(new)
    for name, src in KIT_FILES.items():
        copy(src, os.path.join(new, name))
    for attempt in range(10):
        try:
            if os.path.isdir(kit):
                shutil.rmtree(kit)
            os.rename(new, kit)
            break
        except OSError:
            if attempt == 9:
                raise
            time.sleep(0.5)
    info = "version: %s\nbranch: %s\ncommit: %s\n" % (ver, branch, commit)
    (Path(dest) / BUILD_INFO).write_bytes(info.encode("utf-8"))
    shipped = [n for n in ROOT_FILES if n not in SHARED] + ["tpms-kit/" + n for n in KIT_FILES] + [BUILD_INFO]
    manifest(dest, shipped)                 # always the LAST build step
    n = len(ROOT_FILES) + len(KIT_FILES) + len(external) + 3
    print("kit %s written to %s (%d files)" % (ver, dest, n))


if __name__ == "__main__":
    main()
