#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Gets dumps from YADT on a Nintendo Switch 2 over WiFi or LAN, and works on dumps on the PC.

    python3 yadt.py 192.168.1.20 --code 123456 list Games
    python3 yadt.py 192.168.1.20 --code 123456 get "Games/My Game [0400...]" dumps
    python3 yadt.py 192.168.1.20 --code 123456 nand backup
    python3 yadt.py 192.168.1.20 --code 123456 yolo dumps   Everything, once "YOLO Dump" runs
    python3 yadt.py 192.168.1.20 --code 123456 update 0400123412340000 dumps
    python3 yadt.py 192.168.1.20 --code 123456 install "My Game [...][v65536].nsp"
    python3 yadt.py check dumps     Compare a dump with its SHA256SUMS
    python3 yadt.py join dumps      Put files together that were split for the SD card
    python3 yadt.py names dumps     Give files their real names back (RENAMED.txt)

Needs Python 3.8 and nothing else. Everything can be run again: finished files are skipped, half
ones go on where they stopped.
"""
import argparse
import hashlib
import http.client
import json
import os
import re
import shutil
import socket
import struct
import sys
import time
import urllib.parse
from pathlib import Path

CHUNK = 1 << 20
BLOCK = 256 << 20  # What the console hashes in one request.
NEEDS_CODE = "The console wants its code: --code and the number on its screen"


class Problem(Exception):
    pass


class NoAnswer(Problem):
    pass


def size_text(size):
    for unit in ("B", "KB", "MB", "GB"):
        if size < 1024 or unit == "GB":
            return f"{size:.0f} {unit}" if unit == "B" else f"{size:.1f} {unit}"
        size /= 1024


class Progress:
    """One line that says how far it is."""

    def __init__(self, total, name):
        self.total, self.name, self.done = total, name, 0
        self.start = self.shown = time.monotonic()
        self.fresh = 0

    def add(self, count, fresh=True):
        self.done += count
        self.fresh += count if fresh else 0
        now = time.monotonic()
        if now - self.shown > 0.5 and sys.stderr.isatty():
            self.shown = now
            speed = self.fresh / (now - self.start)
            left = f", {(self.total - self.done) / speed / 60:.0f} min left" if speed else ""
            print(f"\r\033[K{self.done * 100 // max(self.total, 1)} %  {size_text(speed)}/s{left}  {self.name[-60:]}", end="", file=sys.stderr)

    def end(self):
        if sys.stderr.isatty():
            print("\r\033[K", end="", file=sys.stderr)


def local_name(name):
    """A name that every PC can store, and that stays inside the target folder."""
    name = "".join("_" if c in '<>:"/\\|?*' or ord(c) < 32 else c for c in name).rstrip(" .") or "_"
    if re.fullmatch(r"(?i)(con|prn|aux|nul|com\d|lpt\d)(\..*)?", name):
        name = "_" + name
    return name


class Console:
    def __init__(self, address, code, port):
        self.address, self.port = address, port
        self.start = f"/{code}" if code else ""
        self.connection = None

    def request(self, method, path, query="", headers=None, body=None):
        """The answer; tries again on a connection that the console has closed."""
        url = self.start + urllib.parse.quote("/" + path.strip("/")) + (f"?{query}" if query else "")
        for attempt in range(4):
            try:
                if not self.connection:
                    self.connection = http.client.HTTPConnection(self.address, self.port, timeout=60)
                self.connection.request(method, url, body=body, headers=headers or {})
                answer = self.connection.getresponse()
                break
            except (OSError, http.client.HTTPException) as error:
                self.close()
                if attempt == 3 or body is not None:
                    raise NoAnswer(f"The console does not answer ({error}). Is YADT sharing over the network?")
                time.sleep(attempt)
        if answer.status >= 400:
            text = re.sub(r"<[^>]*>", "", answer.read().decode(errors="replace")).strip()
            self.close()
            if answer.status == 403:
                raise Problem(NEEDS_CODE)
            raise Problem(text or f"The console refused this ({answer.status})")
        return answer

    def close(self):
        if self.connection:
            self.connection.close()
        self.connection = None

    def json(self, path, query=""):
        try:
            return json.loads(self.request("GET", path, query).read())
        except ValueError:  # The page that asks for the code.
            raise Problem(NEEDS_CODE)

    def children(self, path):
        return self.json(path, "json")["children"]

    def entry(self, path):
        """What is at `path`: {"name", "folder", "size"}."""
        parent, _, name = path.strip("/").rpartition("/")
        if not name:
            return {"name": "YADT", "folder": True}
        for child in self.children(parent):
            if child["name"] == name:
                return child
        raise Problem(f"The console has no {path}")

    def walk(self, path, target):
        """All files below, as (path on the console, path here, size)."""
        entry = self.entry(path)
        if not entry["folder"]:
            yield path, target / local_name(entry["name"]), entry["size"]
            return
        waiting = [(path, target / local_name(entry["name"]))]
        while waiting:
            folder, here = waiting.pop()
            here.mkdir(parents=True, exist_ok=True)
            used = set()
            for child in self.children(folder):
                name = local_name(child["name"])
                while name.lower() in used:  # Names that differ only in upper and lower case.
                    name = "_" + name
                used.add(name.lower())
                below = f"{folder.strip('/')}/{child['name']}".strip("/")
                if child["folder"]:
                    waiting.append((below, here / name))
                else:
                    yield below, here / name, child["size"]

    def download(self, path, target, size, progress):
        part = target.with_name(target.name + ".part")
        done = min(part.stat().st_size, size) if part.exists() else 0
        progress.name = path
        progress.add(done, fresh=False)
        failures = 0
        with open(part, "ab") as out:
            out.truncate(done)
            while done < size:
                before = done
                try:
                    answer = self.request("GET", path, headers={"Range": f"bytes={done}-"})
                    if done and answer.status != 206:
                        raise Problem("The console cannot resume this file")
                    while done < size:
                        data = answer.read(min(CHUNK, size - done))
                        if not data:
                            raise OSError("the connection ended")
                        out.write(data)
                        done += len(data)
                        progress.add(len(data))
                    answer.read()
                except (OSError, http.client.HTTPException) as error:
                    self.close()
                    failures = 0 if done > before else failures + 1
                    if failures == 3:
                        raise Problem(f"{path}: {error}. Run this again to go on from here.")
                    time.sleep(1)
        os.replace(part, target)


def get(console, path, target):
    files, total = [], 0
    for entry in console.walk(path, target):
        files.append(entry)
        total += entry[2]
    print(f"{len(files)} files, {size_text(total)}")
    progress, problems = Progress(total, ""), []
    for path, here, size in files:
        if here.exists() and here.stat().st_size == size:
            progress.add(size, fresh=False)
            continue
        try:
            here.parent.mkdir(parents=True, exist_ok=True)
            part = here.with_name(here.name + ".part")
            missing = size - (part.stat().st_size if part.exists() else 0)
            if missing > shutil.disk_usage(here.parent).free:
                raise Problem(f"this PC has no space for its {size_text(size)}")
            console.download(path, here, size, progress)
        except NoAnswer:
            progress.end()
            raise
        except Problem as problem:  # The other files are worth having all the same.
            problems.append(f"{path}: {problem}")
            console.close()
    progress.end()
    if problems:
        raise Problem("Not everything arrived:\n" + "\n".join(problems))
    print(f"Done: {target}")
    return files


def yolo(console, target):
    """Everything, part by part, in the order that the console gives. A part that fails is left out."""
    info = console.json("api/yolo")
    target.mkdir(parents=True, exist_ok=True)
    here = sum(file.stat().st_size for file in (target / "YOLO Dump").rglob("*") if file.is_file())
    needed, free = max(info["size"] - here, 0), shutil.disk_usage(target).free
    print(f"YOLO Dump: {len(info['parts'])} parts, about {size_text(info['size'])}. {target} has {size_text(free)} free.")
    if needed > free:
        print(f"WARNING: That is probably not enough, about {size_text(needed)} are still to come. What does not fit is left out. Ctrl+C stops.")
    report = target / "YOLO Dump" / "YOLO report.txt"
    lines, failed = [], 0
    for number, part in enumerate(info["parts"], 1):
        path = part["path"]
        folder = target.joinpath(*map(local_name, path.split("/")[:-1]))
        print(f"\n[{number}/{len(info['parts'])}] {path}")
        try:
            get(console, path, folder)
            lines.append(f"DONE\t{path}")
        except NoAnswer:
            raise
        except (Problem, OSError) as problem:
            failed += 1
            print(problem)
            lines.append(f"FAILED\t{path}\n{problem}")
        report.parent.mkdir(parents=True, exist_ok=True)
        report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    console.json("api/yolo-done")  # The console can be used again.
    print(f"\nYOLO Dump finished, the console can be used again. {report} says what became of each part.")
    if failed:
        raise Problem(f"{failed} of {len(info['parts'])} parts are missing or not complete. Run this again to try only what is missing.")


def nand(console, target, only):
    images = [c for c in console.children("NAND") if not c["folder"]]
    images = [c for c in images if not only or Path(c["name"]).stem in only]
    if not images:
        raise Problem("There are no such partitions. The console has: " + ", ".join(Path(c["name"]).stem for c in console.children("NAND")))
    print("This has your console's own keys. Keep it for yourself.")
    target.mkdir(parents=True, exist_ok=True)
    for image in images:
        path, here = f"NAND/{image['name']}", target / local_name(image["name"])
        progress = Progress(image["size"], image["name"])
        if not here.exists() or here.stat().st_size != image["size"]:
            console.download(path, here, image["size"], progress)
        progress.end()
        # The console reads everything a second time. The user data changes while it runs, so a
        # difference there is no fault of the copy.
        progress, whole, different = Progress(image["size"], f"checking {image['name']}"), hashlib.sha256(), []
        with open(here, "rb") as file:
            for offset in range(0, image["size"], BLOCK):
                size, block = min(BLOCK, image["size"] - offset), hashlib.sha256()
                for _ in range(0, size, CHUNK):
                    data = file.read(min(CHUNK, size))
                    block.update(data)
                    whole.update(data)
                query = urllib.parse.urlencode({"path": path, "offset": offset, "size": size})
                if console.json("api/hash", query)["sha256"] != block.hexdigest():
                    different.append(offset)
                progress.add(size)
        progress.end()
        (target / (here.name + ".sha256")).write_text(f"{whole.hexdigest()}  {here.name}\n")
        if not different:
            print(f"{here}: the same as on the console")
        else:
            print(f"{here}: {len(different)} of {-(-image['size'] // BLOCK)} blocks have changed on the console since. "
                  + ("That is normal for user data, which the running console writes to." if "User" in image["name"] or "System" in image["name"]
                     else "Delete the file and get it again."))


# How the console's system hands an update to another console, known from ShareBridge.
END, META_INFO, CONTENT, TICKET, TOTAL = range(5)


class UpdateSession:
    def __init__(self, address, info):
        self.link = socket.create_connection((address, info["port"]), timeout=60)
        meta = info["contents"][-1]
        answer = self.ask(META_INFO, bytes.fromhex(info["key"]))
        if len(answer) < 53 or answer[32:48].hex() != meta["id"] or int.from_bytes(answer[48:53], "little") != meta["size"]:
            raise Problem("The console's system offers another update than the one that was chosen")
        self.meta = self.ask(CONTENT, bytes.fromhex(meta["id"]) + struct.pack("<Q", 1))
        if hashlib.sha256(self.meta).hexdigest()[:32] != meta["id"]:
            raise Problem("The update's list of files arrived damaged")
        self.ask(TOTAL, struct.pack("<Q", sum(c["size"] for c in info["contents"])))

    def head(self, command, payload=b""):
        self.link.sendall(b"LDRq" + struct.pack("<B3xQ", command, len(payload)) + payload)
        answer = self.receive(16)
        if answer[:4] != b"LDRs" or answer[4] != command:
            raise Problem("The console's system refused this")
        return int.from_bytes(answer[8:16], "little")

    def receive(self, size):
        data = bytearray()
        while len(data) < size:
            more = self.link.recv(min(CHUNK, size - len(data)))
            if not more:
                raise Problem("The console's system ended the connection")
            data += more
        return bytes(data)

    def ask(self, command, payload):
        size = self.head(command, payload)
        if size > 64 << 20:
            raise Problem("The console's system sent something unexpected")
        return self.receive(size)

    def close(self):
        try:
            self.link.sendall(b"LDRq" + struct.pack("<B3xQ", END, 0))
        except OSError:
            pass
        self.link.close()


TYPES = ("Meta", "Program", "Data", "Control", "HtmlDocument", "LegalInformation", "DeltaFragment")


def update_xml(info, hashes):
    lines = ['<?xml version="1.0" encoding="utf-8"?>', "<!-- YADT: from the console's list of contents -->", "<ContentMeta>", "  <Type>Patch</Type>",
             f"  <Id>0x{info['id'].lower()}</Id>", f"  <Version>{info['version']}</Version>"]
    if info["requiredSystem"]:
        lines.append(f"  <RequiredSystemVersion>{info['requiredSystem']}</RequiredSystemVersion>")
    for content in info["contents"]:
        lines += ["  <Content>", f"    <Type>{TYPES[content['type']]}</Type>", f"    <Id>{content['id']}</Id>", f"    <Size>{content['size']}</Size>",
                  f"    <Hash>{hashes[content['id']]}</Hash>", "  </Content>"]
    lines += [f"  <OriginalId>0x{info['application'].lower()}</OriginalId>", "</ContentMeta>", ""]
    return "\n".join(lines).encode()


def pfs0_head(files):
    names = b"".join(name.encode() + b"\0" for name, _ in files)
    names += b"\0" * (-(16 + 24 * len(files) + len(names)) % 32)
    head, at, name_at = b"PFS0" + struct.pack("<III", len(files), len(names), 0), 0, 0
    for name, size in files:
        head += struct.pack("<QQII", at, size, name_at, 0)
        at += size
        name_at += len(name.encode()) + 1
    return head + names


def fetch_update(address, info, target):
    """Gets an update straight from the console's system as an NSP."""
    # Deltas from older versions are never sent.
    info = dict(info, contents=[c for c in info["contents"] if TYPES[min(c["type"], 6)] != "DeltaFragment"])
    meta, contents = info["contents"][-1], info["contents"][:-1]
    target.mkdir(parents=True, exist_ok=True)
    here = target / local_name(info["file"])
    part = here.with_name(here.name + ".part")
    session, progress = UpdateSession(address, info), Progress(sum(c["size"] for c in contents), info["file"])
    try:
        tail = []
        for rights in info["rights"]:  # Like a console, before the files.
            try:
                answer = session.ask(TICKET, bytes.fromhex(rights))
            except (Problem, OSError):  # Tickets of one account stay on the console, and the system hangs up.
                session.close()
                session, answer = UpdateSession(address, info), b""
            if len(answer) < 8:
                print("The update is saved without its ticket " + rights)
                continue
            ticket, certificate = struct.unpack_from("<II", answer)
            if ticket and 8 + ticket + certificate <= len(answer):
                tail += [(f"{rights}.tik", answer[8:8 + ticket]), (f"{rights}.cert", answer[8 + ticket:8 + ticket + certificate])]
        hashes = {c["id"]: "0" * 64 for c in info["contents"]}
        hashes[meta["id"]] = hashlib.sha256(session.meta).hexdigest()
        files = [(c["id"] + ".nca", c["size"]) for c in contents] + [(meta["id"] + ".cnmt.nca", meta["size"]), (meta["id"] + ".cnmt.xml", len(update_xml(info, hashes)))]
        files += [(name, len(data)) for name, data in tail]
        with open(part, "wb") as out:
            out.write(pfs0_head(files))
            for content in contents:
                size = session.head(CONTENT, bytes.fromhex(content["id"]) + struct.pack("<Q", 0))
                if size != content["size"]:
                    raise Problem("A file of the update has an unexpected size")
                digest = hashlib.sha256()
                while size:
                    data = session.link.recv(min(CHUNK, size))
                    if not data:
                        raise Problem("The console's system ended the connection")
                    digest.update(data)
                    out.write(data)
                    size -= len(data)
                    progress.add(len(data))
                hashes[content["id"]] = digest.hexdigest()
                if digest.hexdigest()[:32] != content["id"]:
                    raise Problem("A file of the update arrived damaged: " + content["id"])
            out.write(session.meta)
            out.write(update_xml(info, hashes))
            for _, data in tail:
                out.write(data)
        os.replace(part, here)
    except BaseException:
        part.unlink(missing_ok=True)
        raise
    finally:
        progress.end()
        session.close()
    print(f"Done: {here}")
    return here


def install(console, path):
    if not console.json("api/info")["uploads"]:
        raise Problem('Turn on "Take updates from the PC" in YADT\'s settings first, then share again')
    size, progress = path.stat().st_size, Progress(path.stat().st_size, path.name)

    def data():
        with open(path, "rb") as file:
            for block in iter(lambda: file.read(CHUNK), b""):
                progress.add(len(block))
                yield block

    console.request("PUT", "api/upload", urllib.parse.urlencode({"name": path.name}), {"X-YADT": "1", "Content-Length": str(size)}, data()).read()
    progress.end()
    print("The file is on the console. Confirm there whether to install it.")


def check(folder):
    lists = [folder] if folder.is_file() else sorted([*folder.rglob("SHA256SUMS"), *folder.rglob("*.sha256")])
    if not lists:
        raise Problem("There is no SHA256SUMS here")
    wrong = count = 0
    for sums in lists:
        for line in sums.read_text(encoding="utf-8").splitlines():
            expected, name = line[:64], line[66:]
            path, digest = sums.parent / name, hashlib.sha256()
            pieces = [path] if path.is_file() else pieces_of(path)
            for piece in pieces:
                with open(piece, "rb") as file:
                    for block in iter(lambda: file.read(CHUNK), b""):
                        digest.update(block)
            count += 1
            if not pieces or digest.hexdigest() != expected:
                wrong += 1
                print(("MISSING  " if not pieces else "WRONG    ") + str(path))
    if wrong:
        raise Problem(f"{wrong} of {count} files are not right")
    print(f"All {count} files are right")


def pieces_of(path):
    """name.00, name.01 and so on, as YADT writes them for FAT32."""
    pieces = []
    while (piece := path.with_name(f"{path.name}.{len(pieces):02d}")).is_file():
        pieces.append(piece)
    return pieces


def join(folder):
    count = 0
    for first in sorted(folder.rglob("*.00")):
        path = first.with_suffix("")
        pieces = pieces_of(path)
        # Only what YADT split: all pieces but the last have its size.
        if len(pieces) < 2 or path.exists() or any(p.stat().st_size != 0xFFFF0000 for p in pieces[:-1]):
            continue
        whole = path.with_name(path.name + ".part")
        with open(whole, "wb") as out:
            for piece in pieces:
                with open(piece, "rb") as file:
                    for block in iter(lambda: file.read(CHUNK), b""):
                        out.write(block)
        if whole.stat().st_size != sum(p.stat().st_size for p in pieces):
            raise Problem(f"{path} could not be written completely")
        os.replace(whole, path)
        for piece in pieces:
            piece.unlink()
        count += 1
        print(path)
    print(f"{count} files put together")


def names(folder):
    count = 0
    for listing in sorted(folder.rglob("RENAMED.txt")):
        root = listing.parent
        # From the inside out, so that the paths stay right.
        for path in sorted(root.rglob("*%*"), key=lambda p: len(p.parts), reverse=True):
            real = urllib.parse.unquote(path.name, errors="surrogateescape")
            if real == path.name:
                continue
            target = path.parent / real
            if "/" in real or "\\" in real or real in (".", "..") or target.exists():
                print(f"Left as it is: {path}")
                continue
            try:
                path.rename(target)
                count += 1
            except OSError:
                print(f"This PC cannot store the name {real!r}: {path}")
    print(f"{count} names restored. The names in SHA256SUMS are the ones from before.")


def main():
    local = {"check": check, "join": join, "names": names}
    if len(sys.argv) > 1 and sys.argv[1] in local:
        parser = argparse.ArgumentParser(prog="yadt.py " + sys.argv[1])
        parser.add_argument("folder", type=Path)
        return local[sys.argv[1]](parser.parse_args(sys.argv[2:]).folder)
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("address", help="as shown on the console")
    parser.add_argument("--code", default="", help="the number on the console's screen")
    parser.add_argument("--port", type=int, default=8080)
    commands = parser.add_subparsers(dest="command", required=True)
    command = commands.add_parser("list", help="show what the console shares")
    command.add_argument("path", nargs="?", default="")
    command = commands.add_parser("get", help="copy a file or folder")
    command.add_argument("path")
    command.add_argument("target", type=Path, nargs="?", default=Path("."))
    command = commands.add_parser("nand", help="copy the NAND and compare it")
    command.add_argument("target", type=Path)
    command.add_argument("--only", nargs="+", help="partitions, such as BootPartition1Root")
    command = commands.add_parser("yolo", help="get everything, while YOLO Dump runs on the console")
    command.add_argument("target", type=Path)
    command = commands.add_parser("update", help="save a game's installed update as NSP, straight from the console's system")
    command.add_argument("title", help="the game's ID")
    command.add_argument("target", type=Path, nargs="?", default=Path("."))
    command = commands.add_parser("install", help="send an update to the console")
    command.add_argument("file", type=Path)
    args = parser.parse_args()
    console = Console(args.address, args.code, args.port)
    if args.command == "list":
        for child in sorted(console.children(args.path), key=lambda c: (not c["folder"], c["name"].lower())):
            print(child["name"] + "/" if child["folder"] else f"{child['name']}  ({size_text(child['size'])})")
    elif args.command == "get":
        get(console, args.path, args.target)
    elif args.command == "nand":
        nand(console, args.target, args.only)
    elif args.command == "yolo":
        yolo(console, args.target)
    elif args.command == "update":
        fetch_update(args.address, console.json("api/update", urllib.parse.urlencode({"app": args.title})), args.target)
    else:
        install(console, args.file)


if __name__ == "__main__":
    try:
        main()
    except (Problem, OSError) as problem:
        sys.exit(str(problem))
    except KeyboardInterrupt:
        sys.exit("\nStopped. Run it again to go on.")
