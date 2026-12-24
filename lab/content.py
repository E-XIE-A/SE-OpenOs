"""What the files written by kernel/user/lab_work.c must hold, worked out on the host.

The guest checks its own files, but a broken guest could agree with itself. This is the second opinion.
"""
from __future__ import annotations
import hashlib
import random
import re
import struct
import sys
import zlib
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import new_disk as disks  # noqa: E402
import sefs  # noqa: E402
import sign  # noqa: E402

KERNEL = ROOT / "kernel"                            # the build whose programs go on the disk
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


@contextmanager
def _of_build(source: Path):
    """The kernel runs only the programs of its own build, so another kernel needs other files in /bin, /apps and /addons."""
    was = disks.FOLDERS, disks.ADDONS
    disks.FOLDERS, disks.ADDONS = {"/bin": source / "bin", "/apps": source / "apps"}, source / "addons"
    try:
        yield
    except disks.NotBuilt as error:
        raise SystemExit(str(error)) from error
    finally:
        disks.FOLDERS, disks.ADDONS = was


def programs(source: Path = KERNEL) -> dict[str, bytes]:
    with _of_build(source):                                 # without the descriptions of the add-ons
        return {name: data for name, data in disks.programs().items() if not name.endswith("/about")}


def new_disk(size_mb: int, seed: int, saves: int, files=(), source: Path = KERNEL) -> tuple[sefs.Image, dict]:
    """A disk as tools/new_disk.py makes it, with all programs, and with files that were saved before.
    files: more (path, contents), or (path, None) for a folder. Also returns {slot: (version, size)}."""
    with _of_build(source):
        image = disks.image(size_mb, [HOST_FILE, ("/save", None), *files])
    held = {}
    for version in range(1, saves + 1):
        slot, _, size = put_save(image, seed, version)
        held[slot] = (version, size)
    return image, held


# ---- things that are not what they seem ----
def damaged_program(rng: random.Random, good: dict[str, bytes] | None = None) -> tuple[str, bytes]:
    """(what is wrong, the file). The kernel must refuse to start any of them by itself."""
    data = bytearray(rng.choice(list((good or programs()).values())))
    phoff, = struct.unpack_from("<Q", data, 32)
    count, = struct.unpack_from("<H", data, 56)
    odd = (0, 1, 0xFFF, 0x4000, 0x400000, 0xFFFFFFFF, 1 << 36, 1 << 47, 0xFFFFFFF040200000, 1 << 63, (1 << 64) - 1, (1 << 64) - 0x4000)

    def field() -> None:                            # one number in the headers becomes an extreme one
        at, size = rng.choice([(24, 8), (32, 8), (54, 2), (56, 2)] + [(phoff + 56 * i + offset, size) for i in range(count)
                              for offset, size in ((0, 4), (4, 4), (8, 8), (16, 8), (32, 8), (40, 8), (48, 8))])
        data[at:at + size] = (rng.choice(odd) & (1 << 8 * size) - 1).to_bytes(size, "little")

    def flip(end: int) -> None:
        data[rng.randrange(end)] ^= 1 << rng.randrange(8)
    kind = rng.choice(("cut", "header", "field", "code", "zeros", "noise", "longer", "empty", "text"))
    if kind == "cut":
        del data[rng.randrange(len(data)):]
    elif kind == "header":
        for _ in range(rng.choice((1, 2, 8))):
            flip(phoff + 56 * count)
    elif kind == "field":
        for _ in range(rng.choice((1, 1, 3))):
            field()
    elif kind == "code":
        for _ in range(rng.choice((1, 5, 100))):
            flip(len(data))
    elif kind == "zeros":
        at = rng.randrange(len(data))
        n = min(rng.choice((64, 4096, 1 << 20)), len(data) - at)
        data[at:at + n] = bytes(n)
    elif kind == "noise":
        data[rng.choice((0, 4, 64)):] = rng.randbytes(rng.randrange(1, 9000))
    elif kind == "longer":
        data += rng.randbytes(rng.randrange(1, 60000))
    elif kind == "empty":
        data.clear()
    else:
        data[:] = b"#!/bin/sh\necho this is not a program\n"
    return kind, bytes(data)


def remove(image: sefs.Image, path: str) -> None:
    _, _, at, ino = image.lookup(path)
    image.free(ino)
    image.data[at:at + sefs.ENTRY.size] = bytes(sefs.ENTRY.size)


def audit_files(image: sefs.Image) -> dict[str, bytes]:
    return {name: image.read(f"/audit/{name}") for name, kind, _ in image.listing("/audit") if kind == sefs.FILE and name in ("head", "log", "old")}


def tamper(image: sefs.Image, older: dict[str, bytes], rng: random.Random) -> str:
    """Somebody has the disk while the machine is off and changes the audit log. Returns what was done."""
    there = [name for name, kind, _ in image.listing("/audit") if kind == sefs.FILE and name in ("log", "old", "head")]
    name = rng.choice(there)
    data = bytearray(image.read(f"/audit/{name}"))
    log = image.read("/audit/log")
    kind = rng.choice(("nothing", "one bit", "one bit", "one bit", "cut", "cut at a record", "removed", "noise", "head", "longer", "forged", "copied", "older"))
    if kind == "one bit":
        data[rng.randrange(len(data))] ^= 1 << rng.randrange(8)
    elif kind == "cut":
        del data[rng.randrange(len(data)):]
    elif kind == "cut at a record":
        name, data = "log", bytearray(log[:128 * rng.randrange(1, len(log) // 128 + 1)])
    elif kind == "noise":
        data[:] = rng.randbytes(rng.choice((0, 5, 128, 128 * 300)))
    elif kind == "head":                            # another promise about where the log begins and ends
        name, data = "head", bytearray(image.read("/audit/head"))
        at = rng.choice((8, 16))
        struct.pack_into("<Q", data, at, max(0, struct.unpack_from("<Q", data, at)[0] + rng.choice((-1, 1, -200, 1 << 40))))
    elif kind == "longer":
        name, data = "log", bytearray(log + rng.randbytes(128 * rng.randrange(1, 3)))
    elif kind == "forged":                          # a record that nobody made, with the right hash: cannot be noticed (perm_audit.c says so)
        number, = struct.unpack_from("<Q", log, len(log) - 128) if len(log) > 128 else (struct.unpack_from("<Q", log, 8)[0] - 1,)
        record = struct.pack("<QQIIQ64s", number + 1, 5, 6, 0, 0, b"nobody was here")
        name, data = "log", bytearray(log + record + hashlib.sha256(b"SEOS audit v1" + (log[-32:] if len(log) > 128 else log[16:48]) + record).digest())
    elif kind == "copied":
        data[:] = image.read(f"/audit/{rng.choice(there)}")
    if kind == "older":                             # all files as they were before
        for old in there:
            remove(image, f"/audit/{old}")
        for old, was in older.items():
            image.write(f"/audit/{old}", was)
    elif kind == "removed":
        remove(image, f"/audit/{name}")
    elif kind != "nothing":
        image.write(f"/audit/{name}", bytes(data))
    return f"{kind}: {name}" if kind not in ("nothing", "older") else kind


# ---- signed programs ----
MAGIC = b"SEOSIGN1"                                 # where the footer begins (kernel/perm_sign.c)
PATHS = re.findall(r'"([^"]+)"', next(line for line in (ROOT / "kernel/user/lab_paths.h").read_text(encoding="ascii").splitlines() if line.startswith("#define LAB_PATHS")))


def signed_program(rng: random.Random, seed: bytes, good: bytes) -> tuple[str, bytes, str]:
    """(file name, a program with a right signature, its name in the audit log). The file name tells lab.c what the
    signature allows, and lab_rights.c then checks that the kernel gives it exactly that."""
    bits = rng.choice((255, 255 & ~(1 << rng.randrange(8)), rng.getrandbits(8)))
    paths = {}
    for _ in range(rng.randrange(4)):
        if right := rng.randrange(1, 4) & bits:
            paths[rng.randrange(len(PATHS))] = right
    files, kib = rng.randrange(25), rng.choice((0, 4, 16, 64, 9999))
    name = "ok-" + "-".join(map(str, [files, kib, 1, bits, len(paths), *(n for pair in paths.items() for n in pair)]))
    shown = f"lab-{rng.getrandbits(32):08x}"
    return name, sign.sign(good, seed, shown, bits, paths=[(PATHS[p], r) for p, r in paths.items()], open_files=files, disk_kib=kib, version=rng.getrandbits(40)), shown


def forged_program(rng: random.Random, one: bytes, two: bytes, stranger: bytes) -> tuple[str, bytes]:
    """(what must happen, the file), made from two files with right signatures. "no": it has a footer, but a wrong one;
    "un": it no longer has one, so it is like any program from outside."""
    size, data = sign.SIZE, bytearray(one)
    kind = rng.randrange(9)
    if kind == 0:                                   # one bit anywhere
        data[rng.randrange(len(data))] ^= 1 << rng.randrange(8)
    elif kind == 1:                                 # one bit in what the signature promises
        data[rng.randrange(len(data) - size + 8, len(data))] ^= 1 << rng.randrange(8)
    elif kind == 2:                                 # everything is allowed, says the footer
        struct.pack_into("<I", data, len(data) - size + 24, 255)
        struct.pack_into("<II", data, len(data) - size + 32, 24, 0xFFFFFFFF)
    elif kind == 3:                                 # the promise of another program: both began as the same one, so make a difference
        data[-size:] = two[-size:]
        data[rng.randrange(len(data) - size)] ^= 1 << rng.randrange(8)
    elif kind == 4:                                 # only its signature
        data[-64:] = two[-64:]
    elif kind == 5:                                 # signed by somebody else
        data = bytearray(sign.sign(one[:-size], stranger, "lab-stranger", 255, paths=[("/", 3)], open_files=24))
    elif kind == 6:                                 # some bytes less or more in the program
        at = rng.randrange(100, len(data) - size)
        data[at:at + rng.choice((0, 1, 8, 4096))] = rng.randbytes(rng.choice((1, 8, 16)))
    elif kind == 7:                                 # cut
        del data[-rng.randrange(1, size * 2):]
    else:                                           # something after the end
        data += rng.randbytes(rng.choice((1, 8, 512)))
    if bytes(data) == one:
        data[200] ^= 1
    return "no" if len(data) >= size and data[-size:][:8] == MAGIC else "un", bytes(data)


def noisy_settings(rng: random.Random) -> tuple[str, bytes | None]:
    """(what it is, contents of /etc/settings; None: a folder has that name)."""
    good = b"accent=steel\nclock=24\npointer=5\n"
    kind = rng.choice(("noise", "noise", "half right", "huge", "empty", "folder", "one line", "good"))
    if kind == "folder":
        return kind, None
    if kind == "half right":
        lines = [rng.choice((b"accent=steel", b"accent=", b"accent=gold", b"=", b"clock=12", b"clock=\xff", b"pointer=9", b"pointer=0", b"pointer=2", rng.randbytes(20)))
                 for _ in range(rng.randrange(1, 60))]
        return kind, rng.choice((b"\n", b"\r\n")).join(lines)
    return kind, {"noise": rng.randbytes(rng.randrange(1, 3000)), "huge": good * 20000, "empty": b"", "one line": b"accent=" + b"s" * 100000, "good": good}[kind]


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


RECORD = struct.Struct("<QQIIQ64s32s")                # kernel/perm.h: number, ticks, event, 0, pid, text, hash
BOOT, DENIED, SIGNATURE, STARTED, LIMIT, LEFT_OUT = 1, 2, 3, 4, 8, 9        # some of the events


def audit(image: sefs.Image) -> tuple[list[str], list[tuple]]:
    """(problems, records) of the audit log on the disk, judged without anything from the kernel. After a power cut
    the log may be ahead of its head, but never behind it. No program can write there, whatever it is allowed."""
    there = {name for name, _, _ in image.listing("/audit")} if any(name == "audit" for name, _, _ in image.listing("/")) else set()
    problems = [f"/audit/{name}: the kernel found its own log damaged" for name in sorted(there) if name.startswith("bad.")]
    head = image.read("/audit/head") if "head" in there else None
    files = [image.read(f"/audit/{name}") for name in ("old", "log") if name in there]
    if head is None:
        return problems + ["the audit log has no head"] * bool(files), []
    magic, promised, oldest, promised_hash = struct.unpack_from("<8sQQ32s", head.ljust(56, b"\0"))
    if magic != b"SEAUDITH" or len(head) != 128:
        return [*problems, "the head of the audit log is damaged"], []
    records, number, last, start, passed = [], None, bytes(32), None, not files and not promised
    for data in files:
        magic, first, before = struct.unpack_from("<8sQ32s", data.ljust(48, b"\0"))
        if magic != b"SEAUDIT1" or not data or len(data) % 128 or not 0 < first <= 1 << 48 or (first == 1 and before != bytes(32)) \
                or (number is not None and (first != number + 1 or before != last)):
            return [*problems, "a file of the audit log is damaged"], records
        start, number, last = start or first, first - 1, before
        passed = passed or (number, last) == (promised, promised_hash)
        for at in range(128, len(data), 128):
            record = RECORD.unpack_from(data, at)
            last = hashlib.sha256(b"SEOS audit v1" + last + data[at:at + 96]).digest()
            number += 1
            if record[0] != number or record[6] != last:
                return [*problems, f"the audit log is damaged at record {number}"], records
            records.append((number, record[2], record[4], record[5].rstrip(b"\0").decode("ascii", "replace")))
            passed = passed or (number, last) == (promised, promised_hash)
    if not passed or (start or 0) > oldest:
        problems.append(f"the audit log ends at record {number} and begins at {start}, but {oldest} to {promised} were promised")
    return problems, records


def examine(data, touched: bool = False, source: Path = KERNEL) -> tuple[list[str], list[str], dict]:
    """(problems, notes, {slot: (version, size)}) of an image as the next start would find it.
    touched: a user was free to change any file, so only the filesystem itself and the audit log are judged."""
    try:
        image = sefs.Image(bytearray(data))
        problems, notes = image.check()
        problems = problems or audit(image)[0]
        if problems or touched:
            return [f"disk: {p}" for p in problems], notes, {}
        names = {name for name, _, _ in image.listing("/")}
        if image.read(HOST_FILE[0]) != HOST_FILE[1]:
            problems.append("/host changed")
        problems += [f"the program {path} changed" for path, right in programs(source).items() if image.read(path) != right]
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
            if name.startswith(".new-"):            # left by a cp that was stopped
                continue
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
