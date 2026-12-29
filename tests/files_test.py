#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks what core_test wrote with other programs: tar, sha256sum and, if NUP_TOOLS is set to the
folder tools/nup of https://github.com/a55uka/nup, the reference reader of the NUP format."""
import filecmp
import os
import shutil
import subprocess
import sys
import tarfile

folder = os.path.abspath(sys.argv[1])
failures = 0


def check(condition, text):
    global failures
    if not condition:
        failures += 1
        print("FAILED:", text)


def names(top):
    return sorted(os.path.relpath(os.path.join(at, n), top) for at, d, f in os.walk(top) for n in d + f)


def equal(a, b):
    if names(a) != names(b):
        return False
    return all(os.path.isdir(os.path.join(a, n)) or filecmp.cmp(os.path.join(a, n), os.path.join(b, n), False) for n in names(a))


subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=folder + "/plain", check=True)
for name in sorted(os.listdir(folder)):
    if name.endswith(".sha256"):
        subprocess.run(["sha256sum", "--quiet", "-c", name], cwd=folder, check=True)

# The same game as folders and as TAR, once the names that the SD card cannot have are back.
plain = folder + "/plain"
for name in ("SHA256SUMS", "RENAMED.txt"):
    os.remove(os.path.join(plain, name))
for at, _, files in os.walk(plain):
    for name in files:
        if "%" in name:
            os.rename(os.path.join(at, name), os.path.join(at, os.fsdecode(bytes.fromhex(name[:-4].replace("%", "")) + b".txt")))
for program in ("tar", "bsdtar", "python"):
    if program != "python" and not shutil.which(program):
        print("skipped:", program)
        continue
    to = f"{folder}/from-{program}"
    os.makedirs(to)
    if program == "python":
        with tarfile.open(folder + "/game.tar") as tar:
            tar.extractall(to, filter="data")
    else:
        subprocess.run([program, "-xf", folder + "/game.tar", "-C", to], check=True)
    (inside,) = os.listdir(to)
    check(inside == "Cafe Racers Deluxe [0400123412340000][v65536]" or inside.endswith("[0400123412340000][v65536]"), inside)
    check(equal(os.path.join(to, inside), plain), "TAR read by " + program)

tools = os.environ.get("NUP_TOOLS")
if tools:
    sys.path.insert(0, tools)
    from nup.read import NupReader
    from nup.verify import verify
    for name in ("raw0", "raw1", "packed0", "packed1"):
        ok, problems = verify(f"{folder}/{name}.nup", deep=True)
        check(ok, f"{name}.nup: {problems[:5]}")
    size = {n: os.path.getsize(f"{folder}/{n}.nup") for n in ("raw0", "packed0")}
    check(size["packed0"] < size["raw0"], size)
else:
    print("skipped: NUP files (NUP_TOOLS is not set)")
print("files: %s" % ("%d FAILED" % failures if failures else "ok"))
sys.exit(failures != 0)
