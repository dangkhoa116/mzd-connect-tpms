"""Run the boot script's memory sampler against a fake /proc, in WSL.

    python3 tpms/install/test_memory.py

No services, mounts or radio commands are run.
"""
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
from pathlib import Path
import subprocess
import tempfile
import unittest


BOOT = Path(__file__).with_name("tpms-boot.sh")


class MemoryLog(unittest.TestCase):
    def sample(self, processes, meminfo="MemFree:\t22344 kB\nCached: 44432 kB\n",
               logs=None, kept=None, files=None):
        """One pass of the sampler. logs: /tmp/tpms files, kept: what is
        already in /data_persist/tpms/log. files: filled with the log folder."""
        with tempfile.TemporaryDirectory(prefix="tpms-memory-") as folder:
            root = Path(folder)
            proc, run, cfg = (root / name for name in ("proc", "run", "cfg"))
            for directory in (proc, run, cfg, cfg / "log"):
                directory.mkdir()
            (proc / "uptime").write_text("121.72 97.33\n")
            (proc / "meminfo").write_text(meminfo)
            for pid, name, status in processes:
                directory = proc / str(pid)
                directory.mkdir()
                (directory / "comm").write_text(name + "\n")
                if status is not None:
                    (directory / "status").write_text(status)
            for name, text in (logs or {}).items():
                (run / name).write_text(text)
            for name, text in (kept or {}).items():
                (cfg / "log" / name).write_text(text)
            # Exercise the shipped sampler itself, with only /proc redirected.
            source = BOOT.read_text()
            body = source.split("# Memory, every 10 s,", 1)[1]
            body = body.split("(\n", 1)[1].split("\n) > /dev/null 2>&1 &", 1)[0]
            body = body.replace("/proc/", str(proc) + "/")
            script = root / "sample.sh"
            script.write_text('DIR="%s"\nRUN="%s"\n'
                              'sleep() { touch "$DIR/disabled"; }\n' % (cfg, run) + body)
            result = subprocess.run(["busybox", "sh", str(script)],
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            if files is not None:
                files.update({p.name: p.read_text() for p in (cfg / "log").iterdir()})
            return (run / "mem.log").read_text().strip()

    def test_car_process_names_and_tabs(self):
        line = self.sample([(835, "opera", "VmSize:\t506880 kB\nVmRSS:\t81148 kB\n"),
                            (1489, "BdsMainThread", "VmRSS:\t9200 kB\n"),
                            (1692, "bds", "VmRSS:\t900 kB\n")])
        self.assertEqual(line, "121.72 free 22344 cached 44432 opera 81148 vsz 506880 bds 9200")

    def test_unrenamed_bds_and_spaces(self):
        line = self.sample([(10, "opera", "VmSize:   99000 kB\nVmRSS:    1234 kB\n"),
                            (20, "bds.real", "VmRSS: 5678 kB\n")])
        self.assertEqual(line, "121.72 free 22344 cached 44432 opera 1234 vsz 99000 bds 5678")

    def test_missing_processes(self):
        self.assertEqual(self.sample([]),
                         "121.72 free 22344 cached 44432 opera - vsz - bds -")

    def test_process_exits_before_status_is_read(self):
        line = self.sample([(10, "opera", None)])
        self.assertEqual(line, "121.72 free 22344 cached 44432 opera - vsz - bds -")

    def test_screen_log_kept_on_flash(self):
        files = {}
        self.sample([], logs={"hmi.log": "1.0 rot pick fl\n", "hmi.log.1": "0.5 old\n"},
                    kept={"hmi.log": "9.0 last start\n", "hmi.log.prev": "older\n",
                          "hmi.log.1.prev": "much older\n"}, files=files)
        self.assertEqual(files.get("hmi.log"), "1.0 rot pick fl\n")
        self.assertEqual(files.get("hmi.log.1"), "0.5 old\n")
        self.assertEqual(files.get("hmi.log.prev"), "9.0 last start\n")
        self.assertNotIn("hmi.log.1.prev", files)     # the start before had no .1

    def test_no_screen_log_yet(self):
        files = {}
        self.sample([], files=files)
        self.assertEqual(files, {})


if __name__ == "__main__":
    unittest.main()
