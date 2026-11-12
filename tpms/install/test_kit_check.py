#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
"""USB integrity regressions; BUSYBOX=none or BUSYBOX=$HOME/carbb in WSL.

Synthetic external assets only. Build the actual kit first, then relocate
scripts into a fake CMU and re-seal that fixture BEFORE simulating corruption.
No customer's modified package is used or stored here.
"""
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import unittest

from test_install import (FAKE_BTS, HERE, STOCK_BDS,
                          TRIAL_STUB, VERSION, guard_standalone_shell,
                          rewrite, touch_car)

spec = importlib.util.spec_from_file_location("kit_builder", Path(HERE) / "build-kit.py")
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)


class Integrity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.inputs = tempfile.TemporaryDirectory(prefix="tpms-inputs-")
        cls.source = Path(cls.inputs.name)
        for name in builder.TOUCHTUNE_FILES:
            (cls.source / name).write_bytes(b"#!/bin/sh\n" if name.endswith(".sh") else b"fixture\n")
        for name in builder.TOUCHTUNE_DIRS:
            (cls.source / name).mkdir()
            (cls.source / name / "fixture.bin").write_bytes(b"external fixture\r\n")
        # This command-like filename must never be run, nor enter the manifest.
        cls.up = "$(touch SHOULD-NOT-EXIST);${HOME};{fixture}.up"
        (cls.source / cls.up).write_bytes(b"")
        (cls.source / "TI128x-INIT-BLE.bts").write_bytes(FAKE_BTS)
        cls.env = dict(os.environ, TPMS_TOUCHTUNE=str(cls.source),
                       TPMS_BLE_BTS=str(cls.source / "TI128x-INIT-BLE.bts"))

    @classmethod
    def tearDownClass(cls):
        cls.inputs.cleanup()

    def setUp(self):
        self.c = touch_car([0])
        self.addCleanup(shutil.rmtree, self.c.t, True)
        self.usb = Path(self.c.t) / "usb"
        guard_standalone_shell(self.c.t + "/bin")
        result = subprocess.run(["python3", str(Path(HERE) / "build-kit.py"), str(self.usb)],
                                env=self.env, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        # Verify the untouched builder output, using the car SHA applet too.
        rc, out = self.c.run("usb/tpms-kit-check.sh")
        self.assertEqual(rc, 0, out)
        for p in self.usb.rglob("*.sh"):
            p.write_text(rewrite(p.read_text(), self.c.t))
        (self.usb / "tpms-v3.sh").write_text(TRIAL_STUB.replace("@T@", self.c.t))
        self.c.write("sys/class/gpio/Watchdog Disable/value", b"0\n")
        p = self.usb / "tpms-touch.sh"
        p.write_text(p.read_text().replace("/sys/class/gpio/Watchdog Disable/value",
                                         self.c.t + "/sys/class/gpio/Watchdog Disable/value"))
        self.shipped = [line[66:] for line in (self.usb / "TPMS-SHA256SUMS.txt").read_text().splitlines()]
        # All post-build differences above are solely test isolation.
        self.seal()

    def seal(self):
        builder.manifest(self.usb, self.shipped)

    def checkkit(self):
        return self.c.run("usb/tpms-kit-check.sh")

    def mutate_wrapper(self):
        p = self.usb / "tpms-kit/tpms-bds-wrapper.sh"
        p.write_bytes(b"".join(line for line in p.read_bytes().splitlines(True)
                              if b"Copyright" not in line))

    def touch(self, answer=0):
        self.c.write("dialog.seq", (str(answer) + "\n").encode())
        rc, out = self.c.run("usb/tpms-touch.sh")
        time.sleep(.15)  # the info popup is deliberately asynchronous
        return rc, out

    def blocked(self, expected):
        before = self.c.tree()
        rc, out = self.touch()
        log = self.c.read("usb/tpms-touch.log").decode()
        self.assertEqual(rc, 12, out + log)
        self.assertEqual(self.c.tree(), before, "CMU changed on a rejected kit")
        self.assertIn(expected, log)
        self.assertNotIn("running tpms-install.sh", log)
        self.assertNotIn("running tpms-precheck.sh", log)
        self.assertNotIn("v3 off", self.c.stublog())
        self.assertNotIn("SafeReboot", self.c.stublog())
        self.assertIn("Nothing on the car was changed", self.c.stublog())
        self.assertIn(expected.split()[1], self.c.stublog())
        self.assertIn("BO CAI BI SUA / kit modified", self.c.stublog())

    def test_clean_builder_install(self):
        names = (self.usb / "TPMS-SHA256SUMS.txt").read_text().splitlines()
        paths = [line[66:] for line in names]
        self.assertEqual(paths, sorted(paths))
        self.assertNotIn(self.up, paths)
        self.assertNotIn("TPMS-SHA256SUMS.txt", paths)
        self.assertTrue((self.usb / self.up).exists())
        self.assertFalse((Path(self.c.t) / "SHOULD-NOT-EXIST").exists())
        for name in ("TPMS-BUILD-INFO.txt", "TI128x-INIT-BLE.bts", "libtpms-v3.so",
                     "tpms-kit-check.sh", "tpms-touch.sh", "TPMS-INSTALL-STEPS.txt"):
            self.assertIn(name, paths)
        # another kit's on a shared stick, or a common name: shipped, not listed
        for name in ("install-patches.sh", "cmu-logs.sh", "LOG-STEPS.txt", "VERSION", "CREDITS.txt",
                     "SOURCE.txt", "go.sh", "dev.html", "mp3title.txt", "LICENSE", "NOTICE",
                     "js/fixture.bin", "css/fixture.bin", "mp3/fixture.bin", "SHA256SUMS.txt", "BUILD-INFO.txt"):
            self.assertNotIn(name, paths)
        for name in ("install-patches.sh", "cmu-logs.sh", "VERSION", "CREDITS.txt", "js/fixture.bin"):
            self.assertTrue((self.usb / name).exists(), name)
        info = (self.usb / "TPMS-BUILD-INFO.txt").read_text()
        self.assertIn("version: " + VERSION, info)
        self.assertRegex(info, r"commit: [0-9a-f]{40}")
        rc, out = self.touch()
        self.assertEqual(rc, 75, out + self.c.read("usb/tpms-touch.log").decode())
        self.assertIn(info, self.c.read("usb/tpms-touch.log").decode())
        self.assertIn("kit: ", self.c.read("usb/tpms-touch.log").decode())
        self.assertIn(b"TPMS bds wrapper", self.c.read("jci/bds/bds"))

    def test_wrapper_comment_removed_even_when_trial_armed(self):
        self.mutate_wrapper()
        self.c.write("jci/bds/bds", b"# tpms-v3 trial wrapper\n")
        self.blocked("CHANGED tpms-kit/tpms-bds-wrapper.sh")

    def test_november_02_reproduction(self):
        changed = []
        for p in self.usb.rglob("*.sh"):
            old = p.read_bytes()
            new = b"".join(line for line in old.splitlines(True) if b"Copyright" not in line)
            new = new.replace(b"- by dangkhoa116 -", b"- by someone else -")
            if old != new:
                p.write_bytes(new)
                changed.append(p.relative_to(self.usb).as_posix())
        p = self.usb / "CREDITS.txt"
        p.write_bytes(p.read_bytes().split(b"## Author")[0])
        self.assertIn("tpms-v3.sh", changed)
        # TPMS's own scripts all name the change; the shared launcher, Log
        # collector and CREDITS.txt are not TPMS's to list (shared stick).
        # The popup names the first one in the list's order.
        own = [n for n in self.shipped if n in changed]
        self.assertIn("tpms-touch.sh", own)
        self.assertIn("tpms-kit/tpms-bds-wrapper.sh", own)
        self.blocked("CHANGED " + own[0])
        log = self.c.read("usb/tpms-touch.log").decode()
        for name in own:
            self.assertIn("CHANGED " + name + "\n", log)

    def test_shared_stick_other_kits_files(self):
        # Another kit unpacked over this one (Replace All): its own checksum
        # list, build record, a newer launcher, TouchTune's assets, the shared
        # Log collector and common names. TPMS's kit is whole: it installs.
        (self.usb / "SHA256SUMS.txt").write_text("0" * 64 + "  carplay-touch.sh\n")
        (self.usb / "BUILD-INFO.txt").write_text("version: 9.9.9\nbranch: carplay\n")
        for name in ("install-patches.sh", "cmu-logs.sh"):
            p = self.usb / name
            p.write_bytes(p.read_bytes() + b"# another kit's copy\n")
        for name in ("VERSION", "CREDITS.txt", "LICENSE", "js/fixture.bin", "LOG-STEPS.txt"):
            (self.usb / name).write_bytes(b"another kit\n")
        rc, out = self.checkkit()
        self.assertEqual(rc, 0, out)
        rc, out = self.touch()
        self.assertEqual(rc, 75, out + self.c.read("usb/tpms-touch.log").decode())
        self.assertIn(b"TPMS bds wrapper", self.c.read("jci/bds/bds"))

    def test_missing_payload(self):
        (self.usb / "tpms-kit/tpmsd.lua").unlink()
        self.blocked("MISSING tpms-kit/tpmsd.lua")

    def test_unlisted_required_payload(self):
        p = self.usb / "TPMS-SHA256SUMS.txt"
        p.write_text("".join(line for line in p.read_text().splitlines(True)
                             if not line.endswith("  tpms-kit/tpms-loader.js\n")))
        self.blocked("UNLISTED tpms-kit/tpms-loader.js")

    def test_missing_manifest(self):
        (self.usb / "TPMS-SHA256SUMS.txt").unlink()
        self.blocked("MISSING TPMS-SHA256SUMS.txt")
        self.assertIn("kit has no checksum list", self.c.read("usb/tpms-touch.log").decode())

    def test_missing_checker(self):
        (self.usb / "tpms-kit-check.sh").unlink()
        self.blocked("MISSING tpms-kit-check.sh")

    def test_crlf(self):
        p = self.usb / "tpms-kit/tpmsd.lua"
        p.write_bytes(p.read_bytes().replace(b"\n", b"\r\n"))
        self.blocked("CHANGED tpms-kit/tpmsd.lua")

    def test_remove_despite_missing_install_file(self):
        rc, out = self.c.run("usb/tpms-install.sh", "--sw", "--yes")
        self.assertEqual(rc, 0, out)
        (self.usb / "tpms-install.sh").unlink()
        rc, out = self.touch(1)
        self.assertEqual(rc, 75, out + self.c.read("usb/tpms-touch.log").decode())
        self.assertEqual(self.c.read("jci/bds/bds"), STOCK_BDS)

    def test_remove_refuses_changed_missing_or_unlisted_rollback(self):
        for mode in ("changed", "missing", "unlisted", "no-manifest", "no-checker"):
            with self.subTest(mode=mode):
                rollback = self.usb / "tpms-rollback.sh"
                original = rollback.read_bytes()
                if mode == "changed":
                    rollback.write_bytes(original + b"# changed\n")
                elif mode == "missing":
                    rollback.unlink()
                elif mode == "unlisted":
                    p = self.usb / "TPMS-SHA256SUMS.txt"
                    p.write_text("".join(line for line in p.read_text().splitlines(True)
                                         if not line.endswith("  tpms-rollback.sh\n")))
                elif mode == "no-manifest":
                    (self.usb / "TPMS-SHA256SUMS.txt").unlink()
                else:
                    (self.usb / "tpms-kit-check.sh").rename(self.usb / "checker-saved")
                before = self.c.tree()
                rc, out = self.touch(1)
                self.assertEqual(rc, 12, out)
                self.assertEqual(before, self.c.tree())
                rollback.write_bytes(original)
                if mode == "no-checker":
                    (self.usb / "checker-saved").rename(self.usb / "tpms-kit-check.sh")
                self.seal()

    def test_crashed_checker_cannot_authorize_removal(self):
        (self.usb / "tpms-kit-check.sh").write_text("#!/bin/sh\nexit 2\n")
        before = self.c.tree()
        rc, out = self.touch(1)
        self.assertEqual(rc, 12, out)
        self.assertEqual(self.c.tree(), before)

    def test_truncated_checker_zero_exit_still_blocks(self):
        # A syntactically valid truncation may exit 0 with a partial report.
        (self.usb / "tpms-kit-check.sh").write_text(
            "#!/bin/sh\necho 'CHANGED tpms-kit/tpms-bds-wrapper.sh'\nexit 0\n")
        self.blocked("CHANGED tpms-kit/tpms-bds-wrapper.sh")
        before = self.c.tree()
        rc, out = self.c.run("usb/tpms-install.sh", "--sw", "--yes")
        self.assertNotEqual(rc, 0, out)
        self.assertEqual(self.c.tree(), before)
        rc, out = self.c.run("usb/tpms-precheck.sh")
        self.assertNotRegex(out, r"RESULT: .*([Cc]lear to install)")

    def test_missing_external_build_input_writes_nothing(self):
        before = {p.relative_to(self.usb).as_posix(): p.read_bytes()
                  for p in self.usb.rglob("*") if p.is_file()}
        env = dict(self.env, TPMS_BLE_BTS=str(self.source / "absent.bts"))
        result = subprocess.run(["python3", str(Path(HERE) / "build-kit.py"), str(self.usb)],
                                env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("nothing written", result.stderr)
        self.assertEqual(before, {p.relative_to(self.usb).as_posix(): p.read_bytes()
                                  for p in self.usb.rglob("*") if p.is_file()})

    def test_terminal_failure_and_dev_bypass(self):
        p = self.usb / "tpms-kit/hmi/tpms.css"
        p.write_bytes(p.read_bytes() + b"\n/* edited */\n")
        before = self.c.tree()
        rc, out = self.c.run("usb/tpms-install.sh", "--sw", "--yes")
        self.assertNotEqual(rc, 0, out)
        self.assertIn("modified or is incomplete", out)
        self.assertIn("CHANGED tpms-kit/hmi/tpms.css", out)
        self.assertEqual(self.c.tree(), before)
        self.assertIn(b"CHANGED tpms-kit/hmi/tpms.css", self.c.read("usb/tpms-install.log"))
        rc, out = self.c.run("usb/tpms-install.sh", "--sw", "--yes", "--no-kit-check")
        self.assertEqual(rc, 0, out)

    def test_precheck_must_not_clear_bad_kit(self):
        self.mutate_wrapper()
        rc, out = self.c.run("usb/tpms-precheck.sh")
        self.assertIn("CHANGED tpms-kit/tpms-bds-wrapper.sh", out)
        self.assertIn("  !!", out)
        self.assertNotRegex(out, r"RESULT: .*([Cc]lear to install)")

    def test_rehashed_changes_pass_documented_limitation(self):
        self.mutate_wrapper()
        self.seal()
        rc, out = self.checkkit()
        self.assertEqual(rc, 0, out)
        # Original signature defense remains even after dev bypass/re-sealing.
        rc, out = self.c.run("usb/tpms-install.sh", "--sw", "--yes")
        self.assertNotEqual(rc, 0)
        self.assertIn("its signature line is missing - the kit was modified?", out)

    def test_space_and_shell_punctuation_are_data(self):
        name = "folder with spaces/a $x;{b} file.txt"
        p = self.usb / name
        p.parent.mkdir()
        p.write_bytes(b"space filename\n")
        self.shipped.append(name)
        self.seal()
        rc, out = self.checkkit()
        self.assertEqual(rc, 0, out)
        p.write_bytes(b"truncated")
        rc, out = self.checkkit()
        self.assertNotEqual(rc, 0)
        self.assertIn("CHANGED " + name, out)

    def test_invalid_manifest_fails_closed(self):
        p = self.usb / "TPMS-SHA256SUMS.txt"
        p.write_text(p.read_text() + "0" * 64 + "  ../outside\n")
        self.blocked("INVALID TPMS-SHA256SUMS.txt")

    def test_required_list_tracks_installer(self):
        install = (Path(HERE) / "tpms-install.sh").read_text()
        checker = (Path(HERE) / "tpms-kit-check.sh").read_text()
        required = re.search(r'REQUIRED="([^"]+)"', checker).group(1).split()
        for key in ("FILES", "SWFILES"):
            for name in re.search(r'^' + key + r'="([^"]+)"', install, re.M).group(1).split():
                self.assertIn("tpms-kit/" + name, required)


if __name__ == "__main__":
    unittest.main(verbosity=2)
