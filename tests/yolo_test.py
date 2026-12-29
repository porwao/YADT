#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fetches a made-up YOLO dump with yadt.py, from the code that serves it on the console."""
import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from collections import namedtuple
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).parent.parent))
import yadt  # noqa: E402

Usage = namedtuple("Usage", "total used free")


class Yolo(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.target = Path(self.folder.name) / "new"
        self.console = subprocess.Popen([Path(__file__).parent / "build/yolo_test", "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.link = yadt.Console("127.0.0.1", "123456", int(self.console.stdout.readline()))

    def tearDown(self):
        self.link.close()
        self.console.kill()
        self.console.communicate()
        self.folder.cleanup()

    def fetch(self, free):
        output = io.StringIO()
        with mock.patch.object(yadt.shutil, "disk_usage", lambda _: Usage(free, 0, free)), mock.patch.object(yadt.time, "sleep", lambda _: None), \
                contextlib.redirect_stdout(output), contextlib.redirect_stderr(output), self.assertRaises(yadt.Problem) as problem:
            yadt.yolo(self.link, self.target)
        return output.getvalue(), str(problem.exception)

    def test_everything_that_fits(self):
        output, problem = self.fetch(100_000_000)
        self.assertIn("WARNING", output)
        dump = self.target / "YOLO Dump"
        self.assertEqual((dump / "Games/Big/sub/b.bin").stat().st_size, 1_000_000)
        self.assertEqual((dump / "Games/Small/c.bin").stat().st_size, 5000)
        self.assertEqual((dump / "Extras/Report/Report.txt").read_text(), "report")
        self.assertFalse((dump / "NAND/User/User.bin").exists())
        self.assertFalse((dump / "NAND/User/User.bin.part").exists())
        self.assertIn("6 of 8 parts", problem)  # Small has one file that cannot be read.
        report = (dump / "YOLO report.txt").read_text()
        self.assertIn("DONE\tYOLO Dump/Games/Big\n", report)
        self.assertIn("no space for its 858.3 MB", report)
        self.assertEqual(self.console.stdout.readline(), "done\n")

    def test_the_console_is_gone(self):
        self.console.kill()
        self.console.wait()
        _, problem = self.fetch(1 << 40)
        self.assertIn("does not answer", problem)


if __name__ == "__main__":
    unittest.main()
