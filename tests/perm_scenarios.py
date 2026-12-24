"""Permission, signing and audit scenarios for run_kernel_qemu.py.

Every key here is made for one run and forgotten. The kernels that trust it are built in a
temporary folder, so kernel/kernel.elf never trusts a test key."""
from __future__ import annotations
import atexit
import functools
import hashlib
import random
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import app_scenarios  # noqa: E402
import screen_qemu  # noqa: E402
import sefs  # noqa: E402
import new_disk  # noqa: E402
import sign  # noqa: E402

SEED, OTHER = secrets.token_bytes(32), secrets.token_bytes(32)
CUTS = (0, 1, 8, 25, 33, 40, 57, 75, 90, 130, 180, 260, 400, 700, 900, 1100, 1300)       # a sample of the moments for a power cut
LATE_CUTS = (0, 20, 45, 80, 120, 160, 220, 300, 500)       # with the wrong order of steps, 36 to 144 give a false alarm
RECORD = struct.Struct("<QQIIQ64s32s")
RNG = ("-global", "virtio-mmio.force-legacy=false", "-device", "virtio-rng-device")


@functools.lru_cache(None)
def built() -> Path:
    """The kernel folder of a temporary copy, built so that it trusts SEED's key."""
    folder = Path(tempfile.mkdtemp(prefix="se-keyed-"))
    atexit.register(shutil.rmtree, folder, ignore_errors=True)
    shutil.copy(ROOT / "VERSION", folder)
    shutil.copytree(ROOT / "kernel", folder / "kernel", ignore=shutil.ignore_patterns("*.o", "*.elf", "*.map", "*.stamp"))
    shutil.copytree(ROOT / "tools", folder / "tools", ignore=shutil.ignore_patterns("__pycache__"))
    result = subprocess.run(["make", "-s", "-C", str(folder / "kernel"), "all", f"PERM_TRUSTED_KEY={sign.public_key(SEED).hex()}"],
                            capture_output=True, text=True)
    if result.returncode:
        raise SystemExit("the kernel for the signing tests does not build:\n" + result.stderr[-2000:])
    return folder / "kernel"


def keyed_kernel() -> Path:
    return built() / "kernel.elf"


def program(name: str) -> bytes:
    return (built() / "user" / f"{name}.elf").read_bytes()


def disk(files):
    """files() is called when the scenario starts, because it needs built programs."""
    def make(path):
        image = sefs.Image.create(4 << 20)
        for folder in ("/bin", "/apps", "/data"):
            image.mkdir(folder)
        for name, content in files().items():
            image.write(name, content)
        image.save(path)
    return make


def signed_files():
    test, bits = program("permtest"), sign.BITS["console"] | sign.BITS["files-read"]
    good = sign.sign(test, SEED, "permtest", bits, paths=[("/data", 1)], open_files=4)
    hello = sign.sign(program("hello"), SEED, "hello-signed", sign.BITS["console"])

    def changed(at, value):
        out = bytearray(good)
        out[at:at + len(value)] = value
        return bytes(out)
    foot = len(good) - sign.SIZE
    flipped = bytearray(good)
    flipped[0x4000 + 40] ^= 1
    return {
        "/data/x": b"public\n", "/secret": b"secret\n", "/bin/good": good, "/bin/hello": hello,
        "/bin/flipped": bytes(flipped),
        "/bin/bad-sig": changed(len(good) - 1, bytes([good[-1] ^ 8])),
        "/bin/more": changed(foot + 24, struct.pack("<I", 255)),                 # asks for every permission
        "/bin/wider": changed(foot + 96, b"/\0\0\0\0"),                           # "/" in place of "/data"
        "/bin/swapped": hello[:-sign.SIZE] + good[-sign.SIZE:],                   # the footer of another program
        "/bin/swap-sig": hello[:-64] + good[-64:],
        "/bin/short": good[:0x4000 + 100] + good[-sign.SIZE:],
        "/bin/longer": good[:-sign.SIZE] + bytes(16) + good[-sign.SIZE:],
        "/bin/other": sign.sign(test, OTHER, "permtest", 255, paths=[("/", 3)]),
        "/bin/cut": good[:-100], "/bin/stripped": test, "/bin/garbage": b"\x7fELF" + bytes(3000), "/bin/empty": b"",
    }


def known_disk(path):
    """A new disk, with copies of /bin/ls and /bin/rm that are not quite right."""
    ls, rm = (new_disk.BIN / "ls").read_bytes(), (new_disk.BIN / "rm").read_bytes()
    flipped = bytearray(ls)
    flipped[len(ls) // 2] ^= 1
    new_disk.image(4, [("/home", None), ("/home/ls", ls), ("/home/dir", ls), ("/home/a", None), ("/home/a/ls", rm), ("/home/b", None), ("/home/b/ls", bytes(flipped)),
                       ("/home/c", None), ("/home/c/ls", ls[:-1]), ("/home/d", None), ("/home/d/ls", ls + b"\0"), ("/home/keep", b"x\n")], starter=False).save(path)


def programs_unchanged(path):
    image = sefs.Image.load(path)
    problems = [f"disk: {p}" for part in image.check() for p in part]
    for folder, source in new_disk.FOLDERS.items():
        there = {n: image.read(f"{folder}/{n}") if kind == sefs.FILE else None for n, kind, _ in image.listing(folder)}
        if there != {p.name: p.read_bytes() for p in source.iterdir()}:
            problems.append(f"{folder} was changed: {sorted(there)}")
    if not image.lookup("/home/keep")[3] or image.read("/home/keep") != b"x\n":
        problems.append("/home/keep was changed")
    return problems


REFUSED = ("flipped", "bad-sig", "more", "wider", "swapped", "swap-sig", "short", "longer", "other")


# ---- the audit files, checked by code that shares nothing with the kernel ---- #
def audit_records(image) -> tuple:
    """(problems, records) of the chain in /audit."""
    try:
        head = image.read("/audit/head")
        files = [image.read(p) for p in ("/audit/old", "/audit/log") if image.lookup(p)[3]]
    except sefs.SefsError as error:
        return [f"audit: {error}"], []
    records, last, number, problems = [], None, 0, []
    for data in files:
        magic, first, before = struct.unpack_from("<8sQ32s", data)
        if magic != b"SEAUDIT1" or len(data) % 128 or (last is not None and (before != last or first != number + 1)):
            problems.append("audit: a file has a bad header")
        last, number = before, first - 1
        for at in range(128, len(data), 128):
            raw = data[at:at + 128]
            n, ticks, event, _, pid, text, digest = RECORD.unpack(raw)
            last = hashlib.sha256(b"SEOS audit v1" + last + raw[:96]).digest()
            number += 1
            if digest != last or n != number:
                problems.append(f"audit: record {n} breaks the chain")
            records.append((n, event, pid, text.rstrip(b"\0").decode("ascii"), digest))
    if struct.unpack_from("<8sQQ32s", head)[::3] != (b"SEAUDITH", last) or struct.unpack_from("<Q", head, 8)[0] != number:
        problems.append("audit: the head does not match")
    return problems, records


def audit_holds(*texts, continues=0, first=True):
    def after(path):
        image = sefs.Image.load(path)
        problems, records = audit_records(image)
        problems += [f"disk: {p}" for part in image.check() for p in part]
        problems += [f"audit: no record with {t!r}" for t in texts if not any(t in r[3] for r in records)]
        if first and records and records[0][0] != 1:
            problems.append("audit: it does not begin at record 1")
        if sum(r[1] == 1 for r in records) < continues:
            problems.append("audit: the second start did not continue the chain")
        return problems
    return after


def tampered(change):
    """After the first start: damage /audit/log as somebody with the disk could."""
    def after(path):
        problems = audit_holds("address 0x8")(path)
        image = sefs.Image.load(path)
        image.write("/audit/log", change(image.read("/audit/log")))
        image.save(path)
        return problems
    return after


def changed_behind_head(path):
    """After the first start: the head is two records behind, as a power cut can leave it. Then somebody changes the newest record."""
    problems = audit_holds("address 0x8")(path)
    image = sefs.Image.load(path)
    records = audit_records(image)[1]
    if len(records) < 4:
        return problems + ["audit: too few records for this test"]
    head, log = image.read("/audit/head"), image.read("/audit/log")
    image.write("/audit/head", head[:8] + struct.pack("<Q", records[-3][0]) + head[16:24] + records[-3][4] + head[56:])
    image.write("/audit/log", flip(log, len(log) - 128 + 45))
    image.save(path)
    return problems


def with_hash(then):
    """The second start looks for the hash that a careful user wrote down, and for one that never existed."""
    def after(path):
        problems = audit_holds("address 0x8")(path)
        _, records = audit_records(sefs.Image.load(path))
        then["send"] = [f"audit find {records[-1][4].hex()[:12]}" if records else "bogus", "audit find 0123456789abcdef"] + then["send"]
        return problems
    return after


def flip(data: bytes, at: int) -> bytes:
    return data[:at] + bytes([data[at] ^ 1]) + data[at + 1:]


def cut(scenario, sectors, forbid, kind="cut"):
    """kind late: the sectors are counted from the moment when the second new file begins (kernel/perm_exec.c)."""
    def after(path):
        return [f"disk: {p}" for p in sefs.Image.load(path).check()[0]]
    return scenario(f"perm-audit-{kind}-{sectors}", f"test=audit-{kind}-{sectors}", "128M", 1, disk=blank, after=after,
                    want=[r"POWER CUT after \d+ sectors" if kind == "late" else f"POWER CUT after {sectors} sectors"], forbid=["KERNEL", "AUDIT-WORK"],
                    then=scenario("check", "test=audit-check", "128M", 1, want=["AUDIT-CHECK: state [02]"], forbid=forbid + [r"\[!!\] audit"]))


def noise(path):
    """Audit files full of rubbish, as a hostile disk could have them."""
    source, image = random.Random(6), sefs.Image.create(1 << 20)
    image.mkdir("/audit")
    image.write("/audit/head", source.randbytes(128))
    image.write("/audit/log", b"SEAUDIT1" + b"\xff" * 8 + source.randbytes(5000 * 128 - 16)[:128 * 300 - 16])
    image.write("/audit/old", source.randbytes(12345))
    image.save(path)


def blocked(path):
    image = sefs.Image.create(1 << 20)
    image.write("/audit", b"not a directory\n")
    image.save(path)


def almost_full(path):
    image = sefs.Image.create(1 << 20)
    image.write("/big", bytes(600_000))
    image.write("/flood", b"echo x > /bin/a\n" * 20)
    image.save(path)


def storage(size_mb):
    return lambda path: sefs.Image.create(size_mb << 20).save(path)


blank = storage(1)


def scenarios(scenario, suite, forbid):
    out = [
        scenario("perm-quick", "test=perm", disk=storage(3), after=audit_holds(first=False), want=["PERM-TEST: passed", "audit: the log goes on after that"], forbid=forbid + ["SKIP"]),
        scenario("perm-quick-no-disk", "test=perm", "128M", 1, want=["PERM-TEST: passed", "SKIP: permission tests for files"], forbid=forbid),
        scenario("perm-selftest-rng", "test=all", cpus=1, extra=RNG, want=suite + ["random numbers: seeded by the entropy device"], forbid=forbid + ["WEAK"]),
        scenario("perm-stack-guard", "test=smash", want=["KERNEL PANIC: a stack buffer was overrun in thread 'main'"], forbid=["KERNEL FAULT"]),
        scenario("perm-console", forbid=forbid,
                 send=["perms", "perms ps", "perms something", "run /x", "run-unsigned", "run probe null", "run spin &", "kill 2", "audit",
                       "audit verify", "audit find 12", "audit find 0123456789ab", "auditx", "off"],
                 want=[r"random numbers: WEAK", "No trusted key was built in", "ps:\n  permissions: console inspect\n", "something: not a program of this system",
                       "Could not start it", "run-unsigned: command not found", r"FAULT +probe: ESR 0x\w+, address 0x8", r"kill +stops pid 2, spin", r"Last record \d+, hash [0-9a-f]{16}",
                       "Memory: complete and unchanged\nDisk:   no usable disk", "at least the first 8 digits", "NOT FOUND", "auditx: command not found"]),
        # The programs of this build run with their own permissions; anything that only looks like one does not.
        scenario("perm-known-programs", disk=known_disk, forbid=forbid, after=programs_unchanged,
                 send=["perms /bin/ls", "perms /home/dir", "run /bin/ls /home", "run /home/ls /home/a", "run /home/dir /home", "run-unsigned /home/dir /home", "run sh",
                       *[f"/home/{d}/ls /home/keep" for d in "abcd"], "/home/dir", "cp /bin/rm /bin/ls", "mv /bin/rm /bin/ls", "rm /bin/ls", "echo x > /bin/ls", "mkdir /apps/x", "cp /home/keep /bin/new",
                       "ls /bin | grep -c .", "exit 0", "audit", "off"],
                 want=["/bin/ls: part of this build\n  permissions: files-read console r:/\n", "/home/dir: not from this build, and not signed\n  permissions: console\n", r"run /bin/ls /home\na/\nb/\nc/\nd/\ndir\nkeep\nls\nFinished with status 0",
                       r"run /home/ls /home/a\nls\nFinished with status 0", r"run /home/dir /home\n/home/dir: not from this build, and not signed\. 'run-unsigned'", r"run-unsigned /home/dir /home\n.*/home: not allowed\nFinished with status 1",
                       *[f"sh: /home/{d}/ls: not from this build, and not signed" for d in "abcd"], "sh: /home/dir: not from this build", "cp: /bin/ls: not allowed", "mv: .*not allowed", "rm: /bin/ls: not allowed", "sh: /bin/ls: not allowed",
                       "mkdir: /apps/x: not allowed", "cp: /bin/new: not allowed", r"SIGNATURE +refused: ls: not from this build", r"program +from disk: dir, pid \d+, permissions 0x8"]),
        # Files, the network and the shell together. The web server sees /www only, whatever its visitors ask for.
        scenario("perm-files-and-network", disk=known_disk, forbid=forbid, after=programs_unchanged,
                 send=["mkdir /www", "write /www/index.html a page from the disk", "write /secret mine", "run serve 8080 &", "run sh", "fetch http://127.0.0.1:8080/ > /home/page", "wc /home/page",
                       "fetch http://127.0.0.1:8080/../secret", "fetch http://127.0.0.1:8080/ > /bin/ls", "fetch http://127.0.0.1:8080/ | grep -c page", "ping 127.0.0.1", "netstat", "/bin/ls /home/page", "exit 0", "audit", "off"],
                 want=[r"\n1 5 21 /home/page\n", r"/\.\./secret\n(serve: .*\n)?404 Not Found\n", "sh: /bin/ls: not allowed", r"grep -c page\n(serve: .*\n)?1\n", r"\n1  \*:8080  .*listening", r"\n/home/page\n",
                       "use +serve: uses network", "use +fetch: uses network", "use +ping: uses network", r"DENIED +sh: change /bin/ls"]),
        scenario("perm-audit-persist", disk=blank, forbid=forbid, send=["run probe null", "off"], want=["audit log: will be kept on the disk"],
                 then=scenario("reboot", forbid=forbid, after=audit_holds("address 0x8", "address 0xfffffff040200000", continues=2),
                               send=["run probe read-kernel", "audit verify", "ls /audit", "off"],
                               want=[r"\[ok\] audit log: complete and unchanged, \d+ records", "Found: it is record", "NOT FOUND",
                                     r"Memory: complete and unchanged\nDisk:   complete and unchanged, \d+ records", r"log\n"])),
        scenario("perm-audit-replay", disk=blank, forbid=forbid, send=["run probe null", "run probe null", "off"], after=tampered(lambda d: d[:-128]),
                 then=scenario("reboot", forbid=forbid, send=["audit", "audit verify", "ls /audit", "off"], after=audit_holds("shortened or replaced"),
                               want=[r"\[!!\] audit log: SHORTENED", "DAMAGE +audit files: shortened or replaced", "Disk:   complete and unchanged", "bad.log", "bad.head"])),
        scenario("perm-audit-changed", disk=blank, forbid=forbid, send=["run probe null", "off"], after=tampered(lambda d: flip(d, 128 + 45)),
                 then=scenario("reboot", forbid=forbid, send=["audit verify", "off"], after=audit_holds("broken"),
                               want=[r"\[!!\] audit log: BROKEN", "Disk:   complete and unchanged"])),
        scenario("perm-audit-changed-late", disk=blank, forbid=forbid, send=["run probe null"] * 4 + ["off"], after=changed_behind_head,
                 then=scenario("reboot", forbid=forbid, send=["audit verify", "off"], after=audit_holds("broken"),
                               want=[r"\[!!\] audit log: BROKEN", "Disk:   complete and unchanged"])),
        scenario("perm-audit-noise", disk=noise, forbid=forbid, send=["audit verify", "ls /audit", "off"], after=audit_holds("broken"),
                 want=[r"\[!!\] audit log: BROKEN", "Disk:   complete and unchanged", "12345  bad.old"]),
        # A program fills the disk and then causes more records than one log file holds: the log must still go on.
        scenario("perm-audit-full-disk", ram="128M", cpus=1, disk=almost_full, forbid=forbid + ["cannot be written", "STOPPED"], after=audit_holds("address 0x8", first=False),
                 send=["run sh", "cat /big > /fill", "exit 0"] + ["run sh /flood"] * 110 + ["audit verify", "write /note still room", "cat /note", "run probe null", "audit verify", "off"],
                 want=["sh: cat: status 1", r"\nstill room\n", r"Disk:   complete and unchanged, [3-5]\d\d records"]),
        scenario("perm-audit-blocked", disk=blocked, forbid=forbid, send=["run probe null", "audit verify", "write /x fine", "cat /x", "off"],
                 want=["audit: the log cannot be written to the disk", "Memory: complete and unchanged", "has STOPPED at record 0", r"\nfine\n"]),
    ] + [cut(scenario, n, forbid) for n in CUTS] + [cut(scenario, n, forbid, "late") for n in LATE_CUTS]
    persist = next(s for s in out if s["name"] == "perm-audit-persist")
    persist["after"] = with_hash(persist["then"])
    if not shutil.which("make") or not shutil.which("clang") or not sys.platform.startswith("linux"):       # the Makefile needs a Unix shell
        print("SKIP: the signed-program scenarios need make and clang on Linux", file=sys.stderr)
        return out
    sends = ["perms", "perms /bin/good", "run /bin/good signed", "run /bin/hello", "run /bin/cut", "run /bin/stripped", "run-unsigned /bin/stripped minimal",
             "run-unsigned /bin/stripped signed", "run-unsigned /bin/garbage", "run-unsigned /bin/empty", "run /bin/none"]
    sends += [f"{how} /bin/{name} signed" for name in REFUSED for how in ("run", "run-unsigned")] + ["perms /bin/other", "perms /bin/more", "perms /bin/stripped", "audit", "ps", "off"]
    signed = scenario("perm-signed", disk=disk(signed_files), send=sends, forbid=forbid + ["/bin/(" + "|".join(REFUSED) + ").*\n(signed: exactly|Finished)"],
                      after=audit_holds("from disk: permtest", ": the signature is wrong", ": signed with a key"),
                      want=["Trusted key: " + sign.public_key(SEED).hex(), r"signed by the trusted key\n  name permtest, version 1\n  permissions: files-read console r:/data\n  open files: 4, disk space: 0 KiB",
                            r"run /bin/good signed\nsigned: exactly what the manifest says\nFinished with status 0", r"run /bin/hello\nHello from a protected program.*\n.*\nFinished with status 0",
                            r"/bin/cut: not from this build, and not signed", r"/bin/stripped: not from this build, and not signed", r"stripped minimal\nunsigned: console only\nFinished with status 0", r"stripped signed\nFinished with status 1",
                            "/bin/garbage: not a program", "/bin/empty: not a program", "No program called '/bin/none'", "/bin/other: signed with a key that this kernel does not trust",
                            "/bin/more: the signature is wrong", r"/bin/stripped: not from this build, and not signed\n  permissions: console\n"]
                           + [rf"{how} /bin/{name} signed\n/bin/{name}: REFUSED" for name in REFUSED for how in ("run", "run-unsigned")])
    # Signed programs with the names of the system's own: they get what their manifest says, not what the name suggests.
    at, text, tabs, combo = app_scenarios.at, app_scenarios.text, app_scenarios.tabs, app_scenarios.combo
    window = sign.BITS["screen"] | sign.BITS["inspect"]
    impostors = dict(screen_qemu.screen("perm-impostor", steps=[
        ("wait", "openos> "), ("keys", "run spin &\n"), ("wait", "Started as pid 1"), ("keys", "run /apps/monitor\n"), tabs("1 console 2 monitor"), text(at(1, 76, 54), "spin", "bright", "chosen"),
        ("keys", "\t\n"), ("keys", "\t\n"), text(at(1, 20, 368), "It could not be stopped.", "dim"), combo("alt", "w"), ("wait", "status 0"),
        ("keys", "run /apps/launcher &\n"), tabs("1 console 2 launcher"), combo("alt", "spc"), ("see", app_scenarios.launcher_open), ("keys", ["esc"]), tabs("1 console 2 launcher"),
        combo("alt", "1"), ("keys", "off\n")], want=["Shutting down"], forbid=forbid, devices=app_scenarios.DEVICES), kernel=keyed_kernel,
        disk=disk(lambda: {"/apps/monitor": sign.sign(program("app_monitor"), SEED, "monitor", window), "/apps/launcher": sign.sign(program("app_clock"), SEED, "launcher", window)}),
        after=audit_holds("monitor: no permission: system"))
    default = scenario("perm-no-trusted-key", disk=disk(signed_files), forbid=forbid + ["signed: exactly"], send=["run /bin/good signed", "run-unsigned /bin/good signed", "perms /bin/good", "off"],
                       want=["(?s)good: REFUSED.*good: REFUSED.*good: signed with a key that this kernel does not trust"])
    return out + [dict(signed, kernel=keyed_kernel), impostors, default]
