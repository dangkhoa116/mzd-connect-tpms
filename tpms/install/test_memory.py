"""Run the boot script's memory sampler against a fake /proc, in WSL.

    python3 tpms/install/test_memory.py

No services, mounts or radio commands are run.
"""
# Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
from pathlib import Path
import subprocess
import tempfile
import unittest


BOOT = Path(__file__).with_name("tpms-boot.sh")


class MemoryLog(unittest.TestCase):
    def sample(self, processes, meminfo="MemFree:\t22344 kB\nCached: 44432 kB\n"):
        with tempfile.TemporaryDirectory(prefix="tpms-memory-") as folder:
            root = Path(folder)
            proc, run, cfg = (root / name for name in ("proc", "run", "cfg"))
            for directory in (proc, run, cfg):
                directory.mkdir()
            (proc / "uptime").write_text("121.72 97.33\n")
            (proc / "meminfo").write_text(meminfo)
            for pid, name, status in processes:
                directory = proc / str(pid)
                directory.mkdir()
                (directory / "comm").write_text(name + "\n")
                if status is not None:
                    (directory / "status").write_text(status)
            # Exercise the shipped sampler itself, with only /proc redirected.
            source = BOOT.read_text()
            body = source.split("# Memory, once a minute,", 1)[1]
            body = body.split("(\n", 1)[1].split("\n) > /dev/null 2>&1 &", 1)[0]
            body = body.replace("/proc/", str(proc) + "/")
            script = root / "sample.sh"
            script.write_text('DIR="%s"\nRUN="%s"\n'
                              'sleep() { touch "$DIR/disabled"; }\n' % (cfg, run) + body)
            result = subprocess.run(["busybox", "sh", str(script)],
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            return (run / "mem.log").read_text().strip()

    def test_car_process_names_and_tabs(self):
        line = self.sample([(835, "opera", "VmRSS:\t81148 kB\n"),
                            (1489, "BdsMainThread", "VmRSS:\t9200 kB\n"),
                            (1692, "bds", "VmRSS:\t900 kB\n")])
        self.assertEqual(line, "121.72 free 22344 cached 44432 opera 81148 bds 9200")

    def test_unrenamed_bds_and_spaces(self):
        line = self.sample([(10, "opera", "VmRSS:    1234 kB\n"),
                            (20, "bds.real", "VmRSS: 5678 kB\n")])
        self.assertEqual(line, "121.72 free 22344 cached 44432 opera 1234 bds 5678")

    def test_missing_processes(self):
        self.assertEqual(self.sample([]),
                         "121.72 free 22344 cached 44432 opera - bds -")

    def test_process_exits_before_status_is_read(self):
        line = self.sample([(10, "opera", None)])
        self.assertEqual(line, "121.72 free 22344 cached 44432 opera - bds -")


if __name__ == "__main__":
    unittest.main()
