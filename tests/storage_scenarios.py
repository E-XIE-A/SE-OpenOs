"""Disk scenarios for run_kernel_qemu.py. Every image is a temporary file, never the user's disk.img."""
from __future__ import annotations
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import sefs  # noqa: E402

MB = 1 << 20
CUTS = (0, 1, 9, 33, 34, 35, 60, 100, 150, 300, 500, 700)       # a sample; --cuts tries every sector


def formatted(size_mb, files=()):
    def make(path):
        image = sefs.Image.create(size_mb * MB)
        for name, content in files:
            image.mkdir(name) if content is None else image.write(name, content)
        image.save(path)
    return make


def raw(content):
    return lambda path: path.write_bytes(content)


def damaged(change):
    def make(path):
        image = sefs.Image.create(MB)
        image.write("/note", b"text\n")
        change(image)
        path.write_bytes(image.data)
    return make


def flip(at):
    def change(image):
        image.data[at(image)] ^= 0x40
    return change


def clean(path):
    problems, notes = sefs.Image.load(path).check()
    return [f"disk: {p}" for p in problems + notes]


def holds(name, content):
    def after(path):
        try:
            found = sefs.Image.load(path).read(name)
        except sefs.SefsError as error:
            return [str(error)]
        return clean(path) + ([] if found == content else [f"{name} holds {found!r}"])
    return after


def consistent(path):
    """After a power cut the journal may still hold work, so notes are fine; problems are not."""
    return [f"disk: {p}" for p in sefs.Image.load(path).check()[0]]


def cut(scenario, sectors):
    return scenario(f"disk-cut-{sectors}", f"test=cut-{sectors}", "128M", 1, disk=formatted(1), after=consistent,
                    want=[rf"POWER CUT after {sectors} sectors"], forbid=["KERNEL", "CUT-WORK"],
                    then=scenario("check", "test=cut-check", "128M", 1, want=["CUT-CHECK: PASS"], forbid=["KERNEL PANIC", "KERNEL FAULT"], after=clean))


def broken_disks(scenario, forbid):
    if sys.platform == "win32":                     # QEMU's error injection cannot take a path with a drive letter
        return []
    first = sefs.Image.create(MB).first             # the data of the first file; its neighbour is the root directory
    # The third flush is the first one of the close; creating the file took two.
    third_flush = ('[set-state]\nstate = "1"\nevent = "flush_to_disk"\nnew_state = "2"\n'
                   '[set-state]\nstate = "2"\nevent = "flush_to_disk"\nnew_state = "3"\n'
                   '[inject-error]\nstate = "3"\nevent = "flush_to_disk"\nerrno = "5"\nonce = "off"\n')
    return [
        scenario("disk-read-error", disk=formatted(1, [("/note", b"text\n"), ("/fine", b"ok\n")]), forbid=forbid,
                 errors=f'[inject-error]\nevent = "read_aio"\nerrno = "5"\nsector = "{first * 8}"\nonce = "off"\n',
                 send=["cat /note", "cat /fine", "write /more x", "cat /more", "off"], want=["/note: damaged", r"\nok\n", r"cat /more\nx\n"]),
        scenario("disk-flush-error", disk=formatted(1), after=consistent, forbid=forbid,
                 errors='[inject-error]\nevent = "flush_to_disk"\nerrno = "5"\nonce = "off"\n',
                 send=["write /note x", "ls", "off"], want=["filesystem: disk error, files are off", "/note: no usable disk", "/: no usable disk"]),
        scenario("disk-close-error", disk=formatted(1), after=consistent, forbid=forbid, errors=third_flush,
                 send=["run fstest close-error", "off"], want=["filesystem: disk error, files are off", "Finished with status 0"]),
        # The same moment, when a program or a command of the shell has written the file with ">".
        scenario("disk-redirect-error", disk=formatted(1), after=consistent, forbid=forbid + [r"\nCOPIED"], errors=third_flush,
                 send=["run sh", "echo hello > /note && echo COPIED", "exit 0", "off"], want=["filesystem: disk error, files are off", "sh: /note: damaged or read-only disk"],
                 then=scenario("command", after=consistent, forbid=forbid + [r"\nCOPIED"], errors=third_flush, send=["run sh", "pwd > /other && echo COPIED", "exit 0", "off"],
                               want=["filesystem: disk error, files are off", "sh: /other: damaged or read-only disk"])),
    ]


def scenarios(scenario, suite, forbid):
    off = r"\[--\] disk: damaged or unreadable; files are off"
    note = [("/note", b"text\n")]
    disk_suite = suite + [r"\[ok\] disk: \d+ KiB", "PASS: files: no disk block, file slot or memory page is lost"]
    no_disk = forbid + ["SKIP: files"]
    noise = random.Random(1).randbytes(MB)
    return [
        scenario("selftest-disk", "test=all", disk=formatted(3), after=clean, want=disk_suite, forbid=no_disk),
        scenario("selftest-disk-16M-1cpu", "test=all", "128M", 1, disk=formatted(16), after=clean, want=disk_suite, forbid=no_disk),
        scenario("disk-persist", disk=formatted(1, [("/from-host", b"hello from the host\n")]), forbid=forbid,
                 send=["ls", "cat /from-host", "mkdir /home", "write /home/note remember me", "cat /home/note", "ls /home", "df", "off"],
                 want=["20  from-host", r"\nhello from the host", r"\nremember me\n", r" 12  note", r"\d+ KiB, \d+ KiB free, room for \d+ more files"],
                 after=holds("/home/note", b"remember me\n"),
                 then=scenario("reboot", forbid=forbid, after=clean,
                               send=["cat /home/note", "rm /home", "rm /home/note", "rm /home", "cat /home/note", "ls /home", "rm /", "write x y", "off"],
                               want=[r"\nremember me\n", "/home: already exists, or the directory is not empty", "/home/note: not found", "/home: not found",
                                     "/: bad path", "x: bad path"])),
        scenario("disk-full", disk=formatted(1, [("/big", bytes(MB - 36 * 4096))]), after=clean, forbid=forbid,
                 send=["df", "write /a 1", "write /b 2", "write /c 3", "write /d 4", "cat /a", "rm /big", "write /c 3", "cat /c", "off"],
                 want=["(/[abcd]: the disk is full\n[^/]*)+", r"cat /a\n1\n", r"cat /c\n3\n"]),
        scenario("disk-write-nothing", disk=formatted(1), forbid=forbid, after=holds("/a", b"\n"),
                 send=["x" * 63, "write /a", "ls", "write", "off"], want=[r"write /a\nopenos> ls\n +1  a\n", r"openos> write\n: bad path"]),
        scenario("disk-none", send=["ls", "cat /a", "write /a b", "df", "off"], want=[r"\[--\] no disk; files are off", "/: no usable disk", "/a: no usable disk", "No usable disk", "Shutting down"], forbid=forbid),
        scenario("disk-blank", "test=all", disk=raw(bytes(MB)), want=suite + ["no SEFS filesystem on it", "SKIP: files: no usable disk"], forbid=forbid),
        scenario("disk-noise", disk=raw(noise), send=["ls", "off"], want=["no SEFS filesystem on it", "/: no usable disk"], forbid=forbid),
        scenario("disk-one-sector", disk=raw(bytes(512)), send=["ls", "off"], want=[off, "/: no usable disk"], forbid=forbid),
        scenario("disk-bad-superblock", disk=damaged(flip(lambda i: 20)), send=["ls", "off"], want=[off], forbid=forbid),
        scenario("disk-cut-short", disk=damaged(lambda i: i.data.__delitem__(slice(MB // 2, None))), send=["ls", "off"], want=[off], forbid=forbid),
        scenario("disk-bad-root", disk=damaged(flip(lambda i: i._inode_at(1) + 20)), send=["ls", "off"], want=[off], forbid=forbid),
        scenario("disk-bad-file", disk=damaged(flip(lambda i: i._inode_at(2) + 20)), forbid=forbid,
                 send=["cat /note", "rm /note", "write /other fine", "cat /other", "off"], want=["/note: damaged", r"\nfine\n"]),
        scenario("disk-read-only", disk=formatted(1, note), read_only=True, forbid=forbid, after=holds("/note", b"text\n"), patience=90,     # for "selftest"
                 send=["cat /note", "write /note x", "rm /note", "mkdir /d", "selftest", "off"],
                 want=["KiB free, read-only", r"\ntext\n", "/note: damaged or read-only disk", "/d: damaged or read-only disk", "SKIP: files: the disk is read-only", ", 0 failed"]),
        scenario("disk-old-interface", disk=formatted(1), legacy=True, send=["ls", "off"], want=["old interface, ignored", "no disk; files are off"], forbid=forbid),
    ] + broken_disks(scenario, forbid) + [cut(scenario, n) for n in CUTS]
