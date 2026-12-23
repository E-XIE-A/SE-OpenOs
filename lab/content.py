"""What the files written by kernel/user/lab_work.c must hold, worked out on the host.

The guest checks its own files, but a broken guest could agree with itself. This is the second opinion.
"""
from __future__ import annotations
import random
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

MASK = (1 << 64) - 1
SLOTS = 6
HOST_FILE = ("/host", bytes(i * 13 % 251 for i in range(30000)))     # put there before any fault, never touched by the guest
_PLAIN = bytes((at * 31 + (at >> 9) * 7) & 255 for at in range(512 * 256))          # repeats after this


class Rng:
    """splitmix64, as in lab_work.c and lab.c."""

    def __init__(self, seed: int):
        self.state = seed & MASK

    def next(self) -> int:
        self.state = z = self.state + 0x9E3779B97F4A7C15 & MASK
        z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9 & MASK
        z = (z ^ z >> 27) * 0x94D049BB133111EB & MASK
        return z ^ z >> 31

    def below(self, n: int) -> int:
        return self.next() % n


def pattern(key: int, size: int) -> bytes:
    out = bytearray((_PLAIN * (size // len(_PLAIN) + 1))[:size])
    for lane in range(4):
        add = key >> 8 * lane & 255
        out[lane::4] = out[lane::4].translate(bytes((i + add) & 255 for i in range(256)))
    return bytes(out)


def choice(seed: int, version: int) -> tuple[int, int]:
    """(slot, size) that save number version of this seed uses."""
    rng = Rng(seed ^ version * 1000003 & MASK)
    slot, large = rng.below(SLOTS), rng.below(4) == 0
    return slot, 32 + rng.below(70000 if large else 6000)


def save_content(slot: int, version: int, size: int) -> bytes:
    return f"{slot} {version} {size}".encode().ljust(32) + pattern(version * 8 + slot, size)[32:]


def put_save(image: sefs.Image, seed: int, version: int) -> tuple[int, int, int]:
    slot, size = choice(seed, version)
    image.write(f"/save/s{slot}", save_content(slot, version, size))
    return slot, version, size


def new_disk(size_mb: int, seed: int, saves: int) -> tuple[sefs.Image, dict]:
    """A disk that already has files on it. Also returns {slot: (version, size)}."""
    image = sefs.Image.create(size_mb << 20)
    image.write(*HOST_FILE)
    image.mkdir("/save")
    held = {}
    for version in range(1, saves + 1):
        slot, _, size = put_save(image, seed, version)
        held[slot] = (version, size)
    return image, held


def interrupted(before: sefs.Image, after: sefs.Image) -> bytearray:
    """The disk as a power cut leaves it between "journal complete" and "changes in place"."""
    data = bytearray(before.data)
    metadata = set(range(before.bitmap, before.first))
    for ino in range(1, after.inode_count):
        node = after.inode(ino)
        if node and node[0] == sefs.DIRECTORY:
            metadata.update(after.pointers(node))
        if node and node[4]:
            metadata.add(node[4])
    changed = []
    for b in range(before.bitmap, before.blocks):
        new = after.data[b * sefs.BLOCK:(b + 1) * sefs.BLOCK]
        if new != data[b * sefs.BLOCK:(b + 1) * sefs.BLOCK]:
            if b in metadata:
                changed.append((b, new))
            elif after.used(b):
                data[b * sefs.BLOCK:(b + 1) * sefs.BLOCK] = new
    assert 0 < len(changed) <= sefs.JOURNAL_MAX
    copies = b"".join(new for _, new in changed)
    head = bytearray(sefs.SECTOR)
    struct.pack_into(f"<3I{len(changed)}I", head, 0, sefs.JOURNAL_MAGIC, len(changed), 0, *(b for b, _ in changed))
    struct.pack_into("<I", head, 8, zlib.crc32(copies, zlib.crc32(head)))
    at = before.journal * sefs.BLOCK
    data[at:at + len(head)] = head
    data[at + sefs.BLOCK:at + sefs.BLOCK + len(copies)] = copies
    return data


def examine(data) -> tuple[list[str], list[str], dict]:
    """(problems, notes, {slot: (version, size)}) of an image as the next start would find it."""
    try:
        image = sefs.Image(bytearray(data))
        problems, notes = image.check()
        if problems:
            return [f"disk: {p}" for p in problems], notes, {}
        names = {name for name, _, _ in image.listing("/")}
        if image.read(HOST_FILE[0]) != HOST_FILE[1]:
            problems.append("/host changed")
        held = {}
        for name, _, size in image.listing("/save") if "save" in names else []:
            if name == "new":                       # not finished, so nothing was promised
                continue
            content = image.read(f"/save/{name}")
            words = content[:32].split()
            if len(words) != 3 or not all(w.isdigit() for w in words) or f"s{int(words[0])}" != name or int(words[2]) != size \
                    or content != save_content(*map(int, words)):
                problems.append(f"/save/{name} is damaged")
            else:
                held[int(words[0])] = (int(words[1]), size)
        for name, kind, size in image.listing("/lab") if "lab" in names else []:
            if kind != sefs.FILE or image.read(f"/lab/{name}") != pattern(int(name[:8], 16), size):
                problems.append(f"/lab/{name} is not what was written")
        return problems, notes, held
    except (sefs.SefsError, ValueError) as error:
        return [f"disk: {error}"], [], {}


def lost_power(log: list, base: bytes, rng: random.Random, at: int | None = None) -> tuple[bytearray, bytearray, bytearray, int]:
    """Cut the power somewhere in a log of ("write", offset, bytes) and ("flush",) entries.

    Everything before the last flush is on the disk. Of what came later each sector may be there or not.
    Returns (that image, only what was flushed, everything written so far, the position of the cut).
    """
    at = rng.randrange(len(log) + 1) if at is None else at
    flush = max((i for i in range(at) if log[i][0] == "flush"), default=0)
    safe = bytearray(base)
    for entry in log[:flush]:
        if entry[0] == "write":
            safe[entry[1]:entry[1] + len(entry[2])] = entry[2]
    torn, full = bytearray(safe), bytearray(safe)
    for entry in log[flush:at]:
        if entry[0] != "write":
            continue
        _, offset, data = entry
        full[offset:offset + len(data)] = data
        keep = rng.choice((0.0, 0.5, 1.0))
        for i in range(0, len(data), sefs.SECTOR):
            if rng.random() < keep:
                torn[offset + i:offset + i + sefs.SECTOR] = data[i:i + sefs.SECTOR]
    return torn, safe, full, at
