"""The boot script puts the screen loader block back after a factory reset, in WSL.

    python3 tpms/install/test_loader_repair.py

A factory reset of the screen deletes /data/* at the next boot ([fw] /sbin/init_cmu),
developer_mode_GuiConfig.js with it; /data_persist/tpms and the boot hook stay.
Runs the shipped repair section of tpms-boot.sh under busybox sh, nothing else.
"""
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
from pathlib import Path
import subprocess
import tempfile
import unittest


HERE = Path(__file__).parent
BOOT = HERE / "tpms-boot.sh"
LOADER = (HERE / "tpms-loader.js").read_bytes()
STORE = b"/* mzd-store-loader begin */\nstore();\n/* mzd-store-loader end */\n"
TA = b"/* traffic-alert-loader begin: x */\nta();\n/* traffic-alert-loader end */"   # no last newline


class LoaderRepair(unittest.TestCase):
    def boot(self, devjs=None, kit=True, dir_exists=True):
        """devjs: bytes of the file before (None: absent). Returns (bytes after or None, log)."""
        with tempfile.TemporaryDirectory(prefix="tpms-loader-") as folder:
            root = Path(folder)
            cfg, run, data = root / "persist", root / "run", root / "data"
            cfg.mkdir(); run.mkdir()
            if kit:
                (cfg / "tpms-loader.js").write_bytes(LOADER)
            target = data / "integration" / "developer_mode_GuiConfig.js"
            if dir_exists:
                target.parent.mkdir(parents=True)
            if devjs is not None:
                target.write_bytes(devjs)
            source = BOOT.read_text()
            self.assertIn("# --- screen loader repair", source, "tpms-boot.sh has no loader repair")
            body = source.split("# --- screen loader repair", 1)[1].split("# --- end of screen loader repair", 1)[0]
            script = root / "repair.sh"
            script.write_text('DIR="%s"\nRUN="%s"\nTPMS_DEVJS="%s"\nlog() { echo "$*" >> "$RUN/boot.log"; }\n'
                              % (cfg, run, target) + body)
            result = subprocess.run(["busybox", "sh", str(script)], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse(Path(str(target) + ".tpms-new").exists())
            log = (run / "boot.log").read_text() if (run / "boot.log").exists() else ""
            return (target.read_bytes() if target.exists() else None), log

    def test_factory_reset_deleted_the_folder(self):
        after, log = self.boot(devjs=None, dir_exists=False)
        self.assertEqual(after, LOADER)
        self.assertIn("put back", log)

    def test_other_blocks_kept_byte_for_byte(self):
        before = STORE + TA
        after, _ = self.boot(devjs=before)
        self.assertEqual(after, before + b"\n" + LOADER)
        self.assertEqual(after.count(b"tpms-loader begin"), 1)

    def test_present_block_left_alone(self):
        before = STORE + LOADER + TA + b"\n"
        after, log = self.boot(devjs=before)
        self.assertEqual(after, before)
        self.assertEqual(log, "")

    def test_old_unmarked_loader_left_alone(self):
        before = b'/* tpms-loader: old kit */\nvar TPMS_BASE = "x";\ndocument.write(TPMS_BASE + "tpms.js");\n'
        after, _ = self.boot(devjs=before)
        self.assertEqual(after, before)

    def test_half_block_never_doubled(self):
        before = STORE + b"/* tpms-loader begin: half\n"
        after, _ = self.boot(devjs=before)
        self.assertEqual(after, before)

    def test_removed_kit_adds_nothing(self):
        after, _ = self.boot(devjs=STORE, kit=False)
        self.assertEqual(after, STORE)

    def test_empty_file(self):
        after, _ = self.boot(devjs=b"")
        self.assertEqual(after, LOADER)

    def test_repair_runs_before_the_delay(self):
        source = BOOT.read_text()
        self.assertLess(source.index("# --- screen loader repair"), source.index('sleep "$DELAY"'))
        self.assertLess(source.index('echo $$ > "$RUN/boot.pid"'), source.index("# --- screen loader repair"))


if __name__ == "__main__":
    unittest.main()
