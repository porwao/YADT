#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests what yadt.py does with dumps on the PC."""
import hashlib
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).parent.parent))
import yadt  # noqa: E402


class Dumps(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)

    def tearDown(self):
        self.folder.cleanup()

    def test_join_leaves_foreign_pieces_alone(self):
        # Not split by YADT: the game has files with such names of its own.
        (self.root / "voice.00").write_bytes(b"a")
        (self.root / "voice.01").write_bytes(b"b")
        yadt.join(self.root)
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), ["voice.00", "voice.01"])

    def test_join(self):
        with open(self.root / "big.bin.00", "wb") as file:
            file.truncate(0xFFFF0000)  # Takes no space on the disk.
        (self.root / "big.bin.01").write_bytes(b"end")
        yadt.join(self.root)
        self.assertEqual([p.name for p in self.root.iterdir()], ["big.bin"])
        self.assertEqual((self.root / "big.bin").stat().st_size, 0xFFFF0003)

    def test_names(self):
        (self.root / "a%E3%81%82").mkdir()
        (self.root / "a%E3%81%82" / "100%25%3F.txt").write_text("x")
        (self.root / "a%E3%81%82" / "%2E%2E").write_text("x")
        (self.root / "a%E3%81%82" / "..%2Fescape").write_text("x")
        (self.root / "RENAMED.txt").write_text("")
        yadt.names(self.root)
        self.assertEqual(sorted(p.name for p in (self.root / "a\u3042").iterdir()), ["%2E%2E", "..%2Fescape", "100%?.txt"])

    def test_check(self):
        (self.root / "a").write_bytes(b"right")
        (self.root / "b.00").write_bytes(b"in ")
        (self.root / "b.01").write_bytes(b"pieces")
        sums = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in (("a", b"right"), ("b", b"in pieces")))
        (self.root / "SHA256SUMS").write_text(sums)
        yadt.check(self.root)
        (self.root / "a").write_bytes(b"wrong")
        with self.assertRaises(yadt.Problem):
            yadt.check(self.root)

    def test_names_on_the_pc(self):
        for name in ("../x", "a:b", "nul.txt", "end. ", ".."):
            here = yadt.local_name(name)
            self.assertNotRegex(here, r"[/\\:]|[ .]$|^(?i:nul)")


if __name__ == "__main__":
    unittest.main()
