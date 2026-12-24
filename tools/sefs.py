#!/usr/bin/env python3
"""Make, read and check SEFS disk images on a normal computer. The format is in kernel/fs.h.

  sefs.py mkfs  IMG SIZE_MB [HOSTDIR]   new image, optionally filled from a folder
  sefs.py ls    IMG [PATH]              list a directory
  sefs.py get   IMG PATH [HOSTFILE]     copy a file out (default: to the screen)
  sefs.py put   IMG HOSTFILE PATH       copy a file in, replacing an existing one
  sefs.py putdir IMG HOSTDIR PATH       copy a folder in; other files that are there stay
                                        (new programs: sefs.py putdir disk.img kernel/bin /bin)
  sefs.py check IMG                     look for damage; changes nothing

Do not change an image while QEMU is using it.
"""
from __future__ import annotations
import argparse
import os
import struct
import sys
import zlib
from pathlib import Path

BLOCK, SECTOR = 4096, 512
MAGIC, VERSION = b"SEFS\r\n\x1a\n", 1
JOURNAL_MAGIC, JOURNAL_MAX = 0x4C4E524A, 24
BITS = BLOCK * 8
MAX_BLOCKS, MAX_INODE_BLOCKS, INODES_PER_BLOCK = 8 * BITS, 128, 32
DIRECT, POINTERS = 26, 1024
MAX_SIZE = (DIRECT + POINTERS) * BLOCK
ROOT, NAME_MAX = 1, 31
FILE, DIRECTORY = 1, 2
SUPER = struct.Struct("<8s10I")
INODE = struct.Struct("<IHHQ26II4x")
ENTRY = struct.Struct("<II32s24x")


class SefsError(Exception):
    pass


def name_ok(name: bytes) -> bool:
    return 0 < len(name) <= NAME_MAX and name not in (b".", b"..") and all(32 <= c < 127 and c != 47 for c in name)


class Image:
    """A whole image in memory. Changes reach the disk only through save()."""

    def __init__(self, data: bytearray, replay: bool = True):
        self.data = data
        if len(data) < BLOCK or data[:8] != MAGIC:
            raise SefsError("this is not a SEFS image")
        fields = SUPER.unpack_from(data)
        (_, version, size, self.blocks, self.journal, self.bitmap, self.bitmap_blocks,
         self.inodes, self.inode_blocks, self.first, crc) = fields
        good = (crc == zlib.crc32(data[:SUPER.size - 4]) and version == VERSION and size == BLOCK
                and self.blocks <= min(MAX_BLOCKS, len(data) // BLOCK) and self.journal == 1 and self.bitmap == 2 + JOURNAL_MAX
                and self.bitmap_blocks == (self.blocks + BITS - 1) // BITS and self.inodes == self.bitmap + self.bitmap_blocks
                and 0 < self.inode_blocks <= MAX_INODE_BLOCKS and self.first == self.inodes + self.inode_blocks < self.blocks)
        if not good:
            raise SefsError("the superblock is damaged")
        self.inode_count = self.inode_blocks * INODES_PER_BLOCK
        self.replayed = replay and self._replay()

    @classmethod
    def create(cls, size: int) -> "Image":
        blocks = size // BLOCK
        inode_blocks = min(MAX_INODE_BLOCKS, max(4, blocks // 128))      # one file for every 16 KiB, at least 128
        bitmap_blocks = (blocks + BITS - 1) // BITS
        bitmap = 2 + JOURNAL_MAX
        inodes = bitmap + bitmap_blocks
        first = inodes + inode_blocks
        if first >= blocks or blocks > MAX_BLOCKS:
            raise SefsError("the size must be from 1 to 1024 MB")
        data = bytearray(blocks * BLOCK)
        head = SUPER.pack(MAGIC, VERSION, BLOCK, blocks, 1, bitmap, bitmap_blocks, inodes, inode_blocks, first, 0)[:-4]
        data[:len(head) + 4] = head + struct.pack("<I", zlib.crc32(head))
        for b in list(range(first)) + list(range(blocks, bitmap_blocks * BITS)):
            data[bitmap * BLOCK + b // 8] |= 1 << b % 8
        image = cls(data)
        image.set_inode(ROOT, DIRECTORY, 1, 0, [0] * DIRECT, 0)
        return image

    @classmethod
    def load(cls, path) -> "Image":
        return cls(bytearray(Path(path).read_bytes()))

    def save(self, path) -> None:
        """Replaces the file in one step, so an interrupted save leaves the old image."""
        path = Path(path)
        temp = path.with_name(path.name + ".new")
        try:
            with open(temp, "wb") as f:
                f.write(self.data)
                f.flush()
                os.fsync(f.fileno())
            os.replace(temp, path)
        finally:
            temp.unlink(missing_ok=True)

    def _replay(self) -> bool:
        at = self.journal * BLOCK
        head = bytearray(self.data[at:at + SECTOR])
        magic, count, crc = struct.unpack_from("<3I", head)
        if magic != JOURNAL_MAGIC or not 0 < count <= JOURNAL_MAX:
            return False
        targets = struct.unpack_from(f"<{count}I", head, 12)
        head[8:12] = bytes(4)
        copies = self.data[at + BLOCK:at + BLOCK * (1 + count)]
        if zlib.crc32(copies, zlib.crc32(head)) != crc or not all(self.bitmap <= t < self.blocks for t in targets):
            return False
        for i, t in enumerate(targets):
            self.data[t * BLOCK:(t + 1) * BLOCK] = copies[i * BLOCK:(i + 1) * BLOCK]
        self.data[at:at + SECTOR] = bytes(SECTOR)
        return True

    # ---- blocks and inodes ----
    def used(self, block: int) -> bool:
        return bool(self.data[self.bitmap * BLOCK + block // 8] >> block % 8 & 1)

    def mark(self, block: int, on: bool) -> None:
        at = self.bitmap * BLOCK + block // 8
        self.data[at] = self.data[at] | 1 << block % 8 if on else self.data[at] & ~(1 << block % 8)

    def alloc(self) -> int:
        bits = self.data[self.bitmap * BLOCK:(self.bitmap + self.bitmap_blocks) * BLOCK]
        for i, byte in enumerate(bits):
            if byte != 255:
                block = i * 8 + next(b for b in range(8) if not byte >> b & 1)
                self.mark(block, True)
                self.data[block * BLOCK:(block + 1) * BLOCK] = bytes(BLOCK)
                return block
        raise SefsError("the image is full")

    def _inode_at(self, ino: int) -> int:
        if not 0 < ino < self.inode_count:
            raise SefsError(f"bad inode number {ino}")
        return self.inodes * BLOCK + ino * INODE.size

    def inode(self, ino: int):
        """(type, links, size, direct, indirect), or None when free."""
        at = self._inode_at(ino)
        raw = self.data[at:at + INODE.size]
        if not any(raw):
            return None
        crc, kind, links, size, *pointers = INODE.unpack(raw)
        if crc != zlib.crc32(raw[4:]) or kind not in (FILE, DIRECTORY) or links > 1 or size > MAX_SIZE \
                or (kind == DIRECTORY and size % BLOCK):
            raise SefsError(f"inode {ino} is damaged")
        return kind, links, size, pointers[:DIRECT], pointers[DIRECT]

    def set_inode(self, ino, kind, links, size, direct, indirect) -> None:
        raw = INODE.pack(0, kind, links, size, *direct, indirect)
        at = self._inode_at(ino)
        self.data[at:at + INODE.size] = struct.pack("<I", zlib.crc32(raw[4:])) + raw[4:]

    def new_inode(self, kind: int, content: bytes = b"") -> int:
        for ino in range(ROOT + 1, self.inode_count):
            at = self._inode_at(ino)
            if not any(self.data[at:at + INODE.size]):
                break
        else:
            raise SefsError("the image has no room for more files")
        if len(content) > MAX_SIZE:
            raise SefsError(f"a file can hold at most {MAX_SIZE} bytes")
        pointers = []
        for i in range(0, len(content), BLOCK):
            block = self.alloc()
            part = content[i:i + BLOCK]
            self.data[block * BLOCK:block * BLOCK + len(part)] = part
            pointers.append(block)
        indirect = 0
        if len(pointers) > DIRECT:
            indirect = self.alloc()
            struct.pack_into(f"<{len(pointers) - DIRECT}I", self.data, indirect * BLOCK, *pointers[DIRECT:])
        direct = pointers[:DIRECT] + [0] * (DIRECT - len(pointers[:DIRECT]))
        self.set_inode(ino, kind, 1, len(content), direct, indirect)
        return ino

    def pointers(self, node) -> list:
        _, _, _, direct, indirect = node
        if not indirect:
            return list(direct)
        if not self.first <= indirect < self.blocks:
            raise SefsError(f"bad block number {indirect}")
        return list(direct) + list(struct.unpack_from(f"<{POINTERS}I", self.data, indirect * BLOCK))

    def content(self, node) -> bytes:
        out = bytearray()
        size, pointers = node[2], self.pointers(node)
        for i in range((size + BLOCK - 1) // BLOCK):
            p = pointers[i]
            if p and not self.first <= p < self.blocks:
                raise SefsError(f"bad block number {p}")
            out += self.data[p * BLOCK:(p + 1) * BLOCK] if p else bytes(BLOCK)
        return bytes(out[:size])

    def free(self, ino: int) -> None:
        node = self.inode(ino)
        for p in self.pointers(node) + [node[4]]:
            if p:
                self.mark(p, False)
        at = self._inode_at(ino)
        self.data[at:at + INODE.size] = bytes(INODE.size)

    # ---- directories ----
    def entries(self, node):
        """Yields (disk offset, inode number, name) for every used entry."""
        pointers = self.pointers(node)
        for i in range(node[2] // BLOCK):
            if not self.first <= pointers[i] < self.blocks:
                raise SefsError(f"bad block number {pointers[i]} in a directory")
            for at in range(pointers[i] * BLOCK, (pointers[i] + 1) * BLOCK, ENTRY.size):
                ino, crc, raw = ENTRY.unpack_from(self.data, at)
                if not ino:
                    continue
                name = raw.rstrip(b"\0")
                if crc != zlib.crc32(struct.pack("<I", ino) + raw) or not name_ok(name) or not ROOT < ino < self.inode_count:
                    raise SefsError("a directory entry is damaged")
                yield at, ino, name.decode("ascii")

    def lookup(self, path: str):
        """(parent inode number, name, entry offset, inode number); the last two are None if missing."""
        if not path.startswith("/"):
            raise SefsError("paths start with /")
        parts = path[1:].split("/") if path != "/" else []
        if not all(name_ok(p.encode("utf-8", "replace")) for p in parts):
            raise SefsError(f"bad path {path!r}: names are 1 to {NAME_MAX} plain characters")
        parent, name, at, ino = None, None, None, ROOT
        for depth, part in enumerate(parts):
            node = self.inode(ino)
            if not node or node[0] != DIRECTORY:
                raise SefsError(f"{path}: not found")
            parent, name = ino, part
            at, ino = next(((a, i) for a, i, n in self.entries(node) if n == part), (None, None))
            if ino is None and depth < len(parts) - 1:
                raise SefsError(f"{path}: not found")
        return parent, name, at, ino

    def add_entry(self, directory: int, name: str, ino: int) -> None:
        kind, links, size, direct, indirect = self.inode(directory)
        pointers = self.pointers((kind, links, size, direct, indirect))
        raw = name.encode("ascii").ljust(32, b"\0")
        entry = ENTRY.pack(ino, zlib.crc32(struct.pack("<I", ino) + raw), raw)
        count = size // BLOCK
        for i in range(count):
            for at in range(pointers[i] * BLOCK, (pointers[i] + 1) * BLOCK, ENTRY.size):
                if not any(self.data[at:at + 4]):
                    self.data[at:at + ENTRY.size] = entry
                    return
        if count == DIRECT + POINTERS:
            raise SefsError("the directory is full")
        block = self.alloc()
        if count < DIRECT:
            direct[count] = block
        else:
            indirect = indirect or self.alloc()
            struct.pack_into("<I", self.data, indirect * BLOCK + 4 * (count - DIRECT), block)
        self.data[block * BLOCK:block * BLOCK + ENTRY.size] = entry
        self.set_inode(directory, kind, links, size + BLOCK, direct, indirect)

    def read(self, path: str) -> bytes:
        *_, ino = self.lookup(path)
        node = ino and self.inode(ino)
        if not node:
            raise SefsError(f"{path}: not found")
        if node[0] != FILE:
            raise SefsError(f"{path}: is a directory")
        return self.content(node)

    def write(self, path: str, content: bytes) -> None:
        parent, name, at, old = self.lookup(path)
        if parent is None or (old and self.inode(old)[0] != FILE):
            raise SefsError(f"{path}: is a directory")
        if old:
            self.free(old)
            self.data[at:at + ENTRY.size] = bytes(ENTRY.size)
        self.add_entry(parent, name, self.new_inode(FILE, content))

    def remove(self, path: str) -> None:
        """Delete a file."""
        *_, at, ino = self.lookup(path)
        if not ino or self.inode(ino)[0] != FILE:
            raise SefsError(f"{path}: not a file")
        self.free(ino)
        self.data[at:at + ENTRY.size] = bytes(ENTRY.size)

    def mkdir(self, path: str) -> None:
        parent, name, _, old = self.lookup(path)
        if old:
            raise SefsError(f"{path}: already exists")
        self.add_entry(parent, name, self.new_inode(DIRECTORY))

    def listing(self, path: str) -> list:
        """Sorted (name, type, size)."""
        *_, ino = self.lookup(path)
        node = ino and self.inode(ino)
        if not node or node[0] != DIRECTORY:
            raise SefsError(f"{path}: not a directory")
        found = []
        for _, child, name in self.entries(node):
            entry = self.inode(child)
            if not entry:
                raise SefsError(f"{name}: its inode is free")
            found.append((name, entry[0], entry[2]))
        return sorted(found)

    # ---- check ----
    def check(self) -> tuple:
        """(problems, notes). Every block and inode must be reachable exactly once."""
        problems, notes = [], []
        if self.replayed:
            notes.append("the journal holds a finished change; it is applied at the next start")
        owner, nodes = {}, {}
        for ino in range(ROOT, self.inode_count):
            try:
                node = self.inode(ino)
                if node:
                    nodes[ino] = (node, self.pointers(node))
            except SefsError as error:
                problems.append(f"inode {ino}: {error}")
        for ino, (node, pointers) in nodes.items():
            blocks = (node[2] + BLOCK - 1) // BLOCK
            for i, p in enumerate(pointers + [node[4]]):
                if not p:
                    if node[0] == DIRECTORY and i < blocks:
                        problems.append(f"inode {ino}: a directory has a gap")
                    continue
                if not self.first <= p < self.blocks:
                    problems.append(f"inode {ino}: bad block number {p}")
                    continue
                if p in owner:
                    problems.append(f"block {p} belongs to inodes {owner[p]} and {ino}")
                if not self.used(p):
                    problems.append(f"block {p} of inode {ino} is marked free")
                if blocks <= i < len(pointers):
                    problems.append(f"inode {ino}: block {p} is past the end of the file")
                owner[p] = ino
        for b in range(self.bitmap_blocks * BITS):
            if self.used(b) != (b < self.first or b >= self.blocks or b in owner):
                if self.used(b):
                    problems.append(f"block {b} is marked used but belongs to nothing")
                elif b not in owner:
                    problems.append(f"block {b} must not be free")
        seen, queue = set(), [(ROOT, "/")]
        while queue:
            ino, path = queue.pop()
            if ino in seen:
                problems.append(f"{path}: inode {ino} is used twice")
                continue
            seen.add(ino)
            if ino not in nodes:
                problems.append(f"{path}: its inode is free or damaged")
                continue
            node = nodes[ino][0]
            if not node[1]:
                problems.append(f"{path}: marked as deleted")
            if node[0] == DIRECTORY:
                names = set()
                try:
                    for _, child, name in self.entries(node):
                        if name in names:
                            problems.append(f"{path}: two entries named {name}")
                        names.add(name)
                        queue.append((child, path.rstrip("/") + "/" + name))
                except SefsError as error:
                    problems.append(f"{path}: {error}")
            elif ino == ROOT:
                problems.append("the root is not a directory")
        for ino, (node, _) in nodes.items():
            if ino not in seen:
                if node[1]:
                    problems.append(f"inode {ino} is in no directory")
                else:
                    notes.append(f"inode {ino} was deleted while open; it is freed at the next start")
        return problems, notes


def make_folder(image: Image, path: str) -> None:
    """Makes a directory unless it is already there."""
    *_, old = image.lookup(path)
    if not old:
        image.mkdir(path)
    elif image.inode(old)[0] != DIRECTORY:
        raise SefsError(f"{path}: is a file")


def add_folder(image: Image, folder: Path, path: str = "") -> None:
    for item in sorted(folder.iterdir()):
        target = f"{path}/{item.name}"
        if item.is_symlink():
            print(f"skipped link {item}", file=sys.stderr)
        elif item.is_dir():
            make_folder(image, target)
            add_folder(image, item, target)
        elif item.is_file():
            image.write(target, item.read_bytes())


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name, *args in (("mkfs", "size_mb", "hostdir?"), ("ls", "path?"), ("get", "path", "hostfile?"),
                        ("put", "hostfile", "path"), ("putdir", "hostdir", "path"), ("check",)):
        p = sub.add_parser(name)
        p.add_argument("img")
        for arg in args:
            p.add_argument(arg.rstrip("?"), nargs="?" if arg.endswith("?") else None)
    o = parser.parse_args(argv)
    try:
        if o.command == "mkfs":
            if not o.size_mb.isdecimal():
                raise SefsError("SIZE_MB must be a whole number")
            image = Image.create(int(o.size_mb) << 20)
            if o.hostdir:
                add_folder(image, Path(o.hostdir))
            image.save(o.img)
            return 0
        image = Image.load(o.img)
        if o.command == "ls":
            for name, kind, size in image.listing(o.path or "/"):
                print(f"{'dir' if kind == DIRECTORY else size:>8}  {name}")
        elif o.command == "get":
            content = image.read(o.path)
            if o.hostfile:
                Path(o.hostfile).write_bytes(content)
            else:
                sys.stdout.buffer.write(content)
        elif o.command == "put":
            image.write(o.path, Path(o.hostfile).read_bytes())
            image.save(o.img)
        elif o.command == "putdir":
            path = o.path.rstrip("/")
            if path:
                make_folder(image, path)
            add_folder(image, Path(o.hostdir), path)
            image.save(o.img)
        else:
            problems, notes = image.check()
            for line in notes:
                print(f"note: {line}")
            for line in problems:
                print(f"DAMAGED: {line}")
            print(f"{len(problems)} problems" if problems else "clean")
            return 1 if problems else 0
        return 0
    except (SefsError, OSError) as error:
        print(f"sefs: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
