"""Storage tests on the host: tools/sefs.py, and kernel/fs.c built with memory checks (needs gcc)."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import threading
import zlib

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

TOOL = [sys.executable, str(ROOT / "tools" / "sefs.py")]
KEEP = os.environ.get("SEFS_KEEP_EVERY", "40")       # 1 checks the image after every single sector (minutes)


def tool(*args, code=0):
    result = subprocess.run(TOOL + [str(a) for a in args], capture_output=True)
    assert result.returncode == code, result.stdout + result.stderr
    return result.stdout


def test_tool_round_trip(tmp_path):
    source = tmp_path / "in"
    (source / "sub" / "deeper").mkdir(parents=True)
    big = bytes(i * 7 % 251 for i in range(300000))
    (source / "sub" / "big.bin").write_bytes(big)
    (source / "sub" / "deeper" / "a").write_bytes(b"x")
    (source / "empty").write_bytes(b"")
    image = tmp_path / "disk.img"
    tool("mkfs", image, 16, source)
    assert image.stat().st_size == 16 << 20
    assert tool("ls", image).split() == [b"0", b"empty", b"dir", b"sub"]
    assert tool("get", image, "/sub/big.bin") == big
    assert tool("check", image).strip() == b"clean"
    (tmp_path / "new").write_bytes(b"new")
    for _ in range(3):                               # replacing gives the old space back
        tool("put", image, tmp_path / "new", "/sub/big.bin")
    tool("get", image, "/sub/big.bin", tmp_path / "out")
    assert (tmp_path / "out").read_bytes() == b"new"
    assert tool("check", image).strip() == b"clean"
    assert [p.name for p in tmp_path.iterdir() if p.suffix == ".new"] == []


def test_tool_refuses_bad_input(tmp_path):
    image = tmp_path / "disk.img"
    tool("mkfs", image, 1)
    for path in ("x", "/", "/a/b", "//a", "/..", "/a/../b", "/" + "n" * 32, "/é"):
        before = image.read_bytes()
        tool("put", image, ROOT / "VERSION", path, code=1)
        assert image.read_bytes() == before
    tool("get", image, "/none", code=1)
    tool("mkfs", tmp_path / "x", 0, code=1)
    tool("mkfs", tmp_path / "x", 2000, code=1)
    big = tmp_path / "big"
    big.write_bytes(bytes(2 << 20))
    tool("put", image, big, "/big", code=1)
    for content in (b"", bytes(1 << 20), b"\xff" * 5000, sefs.MAGIC + bytes(9000)):
        big.write_bytes(content)
        for command in ("ls", "check"):
            tool(command, big, code=1)


def test_check_finds_damage(tmp_path):
    image = sefs.Image.create(1 << 20)
    image.mkdir("/d")
    image.write("/d/f", b"data" * 40000)
    image.write("/g", b"x")
    assert image.check() == ([], [])
    file, other = image.lookup("/d/f")[3], image.lookup("/g")[3]
    node = image.inode(file)

    def broken(change):
        copy = sefs.Image(bytearray(image.data))
        change(copy)
        return " ".join(copy.check()[0])

    def flip(at):
        def change(c):
            c.data[at] ^= 1
        return change
    entry = image.lookup("/g")[2]
    assert "marked free" in broken(lambda c: c.mark(node[3][0], False))
    assert "belongs to nothing" in broken(lambda c: c.mark(c.alloc(), True))
    assert "must not be free" in broken(lambda c: c.mark(3, False))
    assert "is damaged" in broken(flip(image._inode_at(file) + 30))
    assert "entry is damaged" in broken(flip(entry + 9))
    assert "in no directory" in broken(lambda c: c.data.__setitem__(slice(entry, entry + 64), bytes(64)))
    assert "used twice" in broken(lambda c: c.add_entry(1, "again", file))
    assert "two entries" in broken(lambda c: c.add_entry(1, "g", file))
    assert "belongs to inodes" in broken(lambda c: c.set_inode(other, 1, 1, 1, node[3], 0))
    assert "past the end" in broken(lambda c: c.set_inode(file, 1, 1, 10, *node[3:]))
    assert "bad block" in broken(lambda c: c.set_inode(other, 1, 1, 1, [2] + [0] * 25, 0))
    assert "marked as deleted" in broken(lambda c: c.set_inode(file, 1, 0, *node[2:]))


def test_a_journal_is_used_only_if_it_is_whole():
    """The app writes a user's disk after reading it. Half a journal, from a power cut, must change nothing."""
    before = sefs.Image.create(1 << 20)
    before.write("/note", b"old")
    after = sefs.Image(bytearray(before.data))
    after.write("/note", b"new")
    block = sefs.BLOCK
    blocks = [n for n in range(before.bitmap, before.blocks) if before.data[n * block:n * block + block] != after.data[n * block:n * block + block]]
    copies = b"".join(bytes(after.data[n * block:n * block + block]) for n in blocks)

    def disk(magic=sefs.JOURNAL_MAGIC, count=len(blocks), targets=blocks, damage=None):
        head = bytearray(512)
        struct.pack_into("<III", head, 0, magic, count, 0)
        struct.pack_into(f"<{len(targets)}I", head, 12, *targets)
        struct.pack_into("<I", head, 8, zlib.crc32(copies, zlib.crc32(head)))
        data = bytearray(before.data)
        data[before.journal * block:before.journal * block + 512] = head
        data[(before.journal + 1) * block:(before.journal + 1) * block + len(copies)] = copies
        if damage is not None:
            data[damage] ^= 1
        return sefs.Image(data)
    whole = disk()
    assert whole.replayed and whole.read("/note") == b"new" and whole.check()[0] == []
    at = before.journal * block
    for bad in (disk(damage=at + block + 100), disk(damage=at + 12), disk(magic=1), disk(count=0), disk(count=sefs.JOURNAL_MAX + 1),
                disk(targets=[0, *blocks[1:]]), disk(targets=[before.blocks, *blocks[1:]])):
        assert not bad.replayed and bad.read("/note") == b"old" and bad.check()[0] == []


@pytest.fixture(scope="module")
def harness(tmp_path_factory):
    gcc = shutil.which("gcc")
    if not gcc or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc on Linux")
    folder = tmp_path_factory.mktemp("fs")
    program = folder / "fuzz"
    subprocess.run([gcc, "-O1", "-g", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-include", "string.h",
                    "-I", str(ROOT / "kernel"), str(ROOT / "tests" / "fuzz_fs.c"), "-o", str(program)], check=True, timeout=120)
    base = folder / "base.img"
    sefs.Image.create(1 << 20).save(base)
    return program, base


def run_and_check_images(harness, mode):
    """The kernel's code says every state is right; an independent checker must agree."""
    program, base = harness
    size = base.stat().st_size
    read_end, write_end = os.pipe()
    process = subprocess.Popen([str(program), mode, str(base), f"/dev/fd/{write_end}", KEEP],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, pass_fds=[write_end])
    os.close(write_end)
    timer = threading.Timer(1200, process.kill)
    timer.start()
    checked = 0
    try:
        with os.fdopen(read_end, "rb") as images:
            while data := images.read(size):
                assert len(data) == size
                problems, notes = sefs.Image(bytearray(data)).check()
                assert problems == [], f"image {checked}"
                if checked % 2:
                    assert notes == [], f"image {checked}: mounting left work undone"
                checked += 1
    finally:
        if sys.exc_info()[0]:
            process.kill()
        output = process.communicate()[0].decode()
        timer.cancel()
    assert process.returncode == 0, output
    assert checked > 50
    print(output, checked, "images checked")


def test_power_cut_at_every_sector(harness):
    run_and_check_images(harness, "cut")


def test_every_disk_request_can_fail(harness):
    run_and_check_images(harness, "error")


def test_corrupted_disks_do_no_harm(harness):
    program, base = harness
    result = subprocess.run([str(program), "damage", str(base), "10000", "1"], capture_output=True, text=True, timeout=300)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "no memory errors" in result.stdout
