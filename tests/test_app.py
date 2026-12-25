"""The desktop app: checks, disks, starting and stopping, and its real window. No phone, no network."""
import os
import re
import shutil
import signal
import stat
import subprocess
import sys
import textwrap
import time
import zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
NEW = [(name, True, 4096) for name in ("addons", "apps", "bin", "home")]         # what every new disk starts with, see tools/new_disk.py
USED = sorted([*NEW, ("audit", True, 4096)])              # and after the first start: the kernel keeps its audit log there
from app import checks, disks, host, machine  # noqa: E402
import manifest  # noqa: E402  (tools/, put on the path by app.checks)
import sign  # noqa: E402

QEMU = checks.find_qemu()
needs_qemu = pytest.mark.skipif(not QEMU, reason="QEMU is not installed")
linux = pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux only")
ODD = "José's dïsks, 中文 (1)"
PRIVATE = sign.KEY_HEADER + "\n" + "0" * 64 + "\n"         # looks like a key; no real one is ever in the project


@pytest.fixture
def home(tmp_path):
    return tmp_path / ODD


@pytest.fixture
def store(home):
    return disks.Disks(home)


def python(code, *args, **more):
    """Run code in another process, so that it can crash."""
    return subprocess.run([sys.executable, "-c", f"import sys; sys.path.insert(0, {str(ROOT)!r})\n" + textwrap.dedent(code), *map(str, args)],
                          capture_output=True, text=True, timeout=60, **more)


def system_copy(folder, with_list=True):
    """A small copy of a release: only what the app reads."""
    for name in manifest.covered(ROOT):
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, folder / name)
    if with_list:
        (folder / manifest.NAME).write_text(manifest.build(folder), encoding="utf-8")
    return folder


# ---- system files ----
def test_whole_release_is_accepted_and_a_damaged_kernel_is_not(tmp_path):
    root = system_copy(tmp_path / ODD)
    kernel, check = checks.read_kernel(root)
    assert check.state == checks.OK and kernel == (ROOT / "kernel/kernel.elf").read_bytes()
    assert checks.check_app_files(root).state == checks.OK
    path = root / "kernel" / "kernel.elf"
    for damaged in (kernel[:-1], kernel[:5000] + bytes([kernel[5000] ^ 1]) + kernel[5001:], b"", kernel[:40], b"<html>not found</html>" * 90):
        path.write_bytes(damaged)
        assert checks.read_kernel(root)[1].state == checks.FIX
    path.unlink()
    assert checks.read_kernel(root)[1].state == checks.FIX


def test_copy_without_a_checksum_list_says_so(tmp_path):
    root = system_copy(tmp_path, with_list=False)
    check = checks.read_kernel(root)[1]
    assert check.state == checks.NOTE and "no checksum list" in check.detail
    assert checks.check_app_files(root) is None
    (root / "VERSION").write_text("9.9")
    assert checks.read_kernel(root)[1].state == checks.FIX


@pytest.mark.parametrize("text", ["", "{", "[]", "{}", '{"format": 2}', '{"format":1,"version":"2.5","files":{}}',
                                  '{"format":1,"version":"2.5","files":{"kernel/kernel.elf":"short"}}',
                                  '{"format":1,"version":"2.5","files":{"kernel/kernel.elf":5}}', "[" * 5000,
                                  '{"format":1,"version":"2.5","files":{"kernel/kernel.elf":"%s","../x":"%s"}}' % ("a" * 64, "a" * 64),
                                  '{"format":1,"version":"2.5","files":{"kernel/kernel.elf":"%s","C:/x":"%s"}}' % ("a" * 64, "a" * 64)], ids=range(11))
def test_damaged_checksum_list_blocks_the_start(tmp_path, text):
    root = system_copy(tmp_path)
    (root / manifest.NAME).write_text(text)
    assert checks.read_kernel(root)[1].state == checks.FIX


def test_changed_or_missing_app_file_is_named(tmp_path):
    root = system_copy(tmp_path)
    (root / "tools/sefs.py").write_text("# changed")
    (root / "app/disks.py").unlink()
    check = checks.check_app_files(root)
    assert check.state == checks.FIX and "tools/sefs.py" in check.detail and "app/disks.py" in check.detail


def test_version_labels(tmp_path):
    assert checks.check_versions().state == checks.OK
    assert checks.check_versions(tmp_path).state == checks.FIX
    assert checks.check_versions(system_copy(tmp_path)).state == checks.FIX        # the labelled files are missing there


@pytest.fixture(scope="module")
def release(tmp_path_factory):
    """What the user gets: the ZIP that release-build.py makes, unpacked in a folder with an awkward name."""
    base = tmp_path_factory.mktemp("release")
    tree = base / "tree"
    shutil.copytree(ROOT, tree, ignore=shutil.ignore_patterns(".git", "TEST-RESULTS", "__pycache__", ".pytest_cache", "*.img"))
    (tree / manifest.NAME).write_text("left over from an older release")
    for name in ("keys/developer.key", "keys/notes.txt", "kernel/second.key"):          # private: must not go into the ZIP
        (tree / name).parent.mkdir(exist_ok=True)
        (tree / name).write_text(PRIVATE)
    result = subprocess.run([sys.executable, str(tree / "release-build.py")], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert len(list(base.glob("*.zip"))) == len(list(base.glob("*.zip.sha256"))) == 3
    with zipfile.ZipFile(next(base.glob("SE-OpenOS-Engineering-Lab-*.zip"))) as z:
        assert len(z.namelist()) == len(set(z.namelist()))
        z.extractall(base / ODD)
    return next((base / ODD).iterdir())


def test_a_release_holds_no_private_key_and_trusts_none(release):
    assert not (release / "keys").exists() and not list(release.rglob("*.key"))
    tree = release.parents[1] / "tree"

    def refused():
        result = subprocess.run([sys.executable, str(tree / "release-build.py")], capture_output=True, text=True, timeout=120)
        return result.returncode and result.stdout + result.stderr
    (tree / "notes.txt").write_text(PRIVATE)
    assert "notes.txt holds a private key" in refused()
    (tree / "notes.txt").unlink()
    kernel = tree / manifest.KERNEL
    kernel.write_bytes(kernel.read_bytes().replace(b"trusted key: []", b"trusted key: [" + b"ab" * 32 + b"]"))
    assert "trusts a signing key" in refused()


def test_release_zip_holds_a_correct_checksum_list(release):
    assert checks.read_kernel(release)[1].state == checks.OK
    assert checks.check_app_files(release).state == checks.OK
    assert checks.check_versions(release).state == checks.OK
    listed = set(manifest.parse((release / manifest.NAME).read_text())["files"])
    assert {f"app/{p.name}" for p in (ROOT / "app").glob("*.py")} | {"kernel/kernel.elf", "windows/SE-OpenOS.bat"} <= listed


# ---- this PC ----
def fake_qemu(folder, script):
    path = folder / "qemu-system-aarch64"
    path.write_text(f"#!/bin/sh\n{script}\n")
    path.chmod(0o755)
    return str(path)


def test_missing_qemu_is_explained_with_the_official_link(monkeypatch, tmp_path):
    monkeypatch.setenv("PATH", str(tmp_path))
    monkeypatch.setenv("ProgramFiles", str(tmp_path))
    monkeypatch.delenv("ProgramW6432", raising=False)
    monkeypatch.setattr(host, "WINDOWS", False)
    assert checks.find_qemu() is None
    check = checks.check_qemu(checks.ask_qemu(None))
    assert check.state == checks.FIX and check.link == "https://www.qemu.org/download/#windows" and "not installed" in check.detail
    (tmp_path / "qemu").mkdir()
    exe = tmp_path / "qemu" / "qemu-system-aarch64.exe"
    exe.write_bytes(b"MZ")
    assert checks.find_qemu() == str(exe)


def test_a_qemu_in_the_current_folder_is_never_started(monkeypatch, tmp_path):
    """It could have come with a download. Windows itself, and Python's shutil.which, look there first."""
    import run_kernel_qemu
    here, there = tmp_path / "here", tmp_path / "there"
    for folder in (here, there):
        folder.mkdir()
        for name in ("qemu-system-aarch64", "qemu-system-aarch64.exe"):
            (folder / name).write_bytes(b"MZ")
            (folder / name).chmod(0o755)
    monkeypatch.chdir(here)
    monkeypatch.setenv("PATH", os.pathsep.join([".", "", str(there)]))
    right = str(there / ("qemu-system-aarch64.exe" if host.WINDOWS else "qemu-system-aarch64"))
    assert checks.find_qemu() == run_kernel_qemu.find_qemu() == right
    monkeypatch.setenv("PATH", ".")
    for name in ("ProgramFiles", "ProgramW6432"):
        monkeypatch.delenv(name, raising=False)
    assert run_kernel_qemu.find_qemu() is None and str(here) not in str(checks.find_qemu()) and not str(checks.find_qemu()).startswith(".")


@linux
@pytest.mark.parametrize("script, state, words", [
    ("echo QEMU emulator version 6.2.0", "fix", "6.2.0 is too old"), ("echo QEMU emulator version 7.0.95", "fix", "too old"),
    ("echo 'QEMU emulator version 7.1.0 (v7.1.0-11925)'", "ok", "7.1.0"), ("echo QEMU emulator version 10.2", "ok", "10.2.0"),
    ("echo hello", "fix", "does not work"), ("exit 3", "fix", "does not work"), ("echo QEMU emulator version 9.0.0; exit 1", "fix", "does not work")])
def test_old_and_broken_qemu(tmp_path, script, state, words):
    check = checks.check_qemu(checks.ask_qemu(fake_qemu(tmp_path, script)))
    assert check.state == state and words in check.detail


def test_qemu_that_cannot_start(tmp_path):
    path = tmp_path / "qemu-system-aarch64.exe"
    path.write_bytes(b"not a program")
    path.chmod(0o755)
    assert "does not work" in checks.check_qemu(checks.ask_qemu(str(path))).detail


def test_python_version():
    assert checks.check_python((3, 9, 1)).state == checks.FIX and checks.check_python((3, 9, 1)).link.startswith("https://www.python.org/")
    assert checks.check_python((3, 10, 0)).state == checks.check_python((4, 0, 0)).state == checks.OK


def test_disk_space(monkeypatch, home):
    for free, state in ((99, checks.FIX), (400, checks.NOTE), (5000, checks.OK)):
        monkeypatch.setattr(shutil, "disk_usage", lambda p, free=free: shutil._ntuple_diskusage(1 << 40, 0, free << 20))
        assert checks.check_space(home).state == state


def test_folder_that_cannot_be_written(tmp_path, monkeypatch):
    (tmp_path / "file").write_text("in the way")
    assert checks.check_space(tmp_path / "file" / "home").state == checks.FIX

    def refuse(*a, **k):
        raise PermissionError(13, "Permission denied")
    monkeypatch.setattr(checks.tempfile, "TemporaryFile", refuse)
    check = checks.check_space(tmp_path)
    assert check.state == checks.FIX and "read-only" in check.detail


# ---- disks ----
def test_disk_life(store, home, tmp_path):
    path = store.create("My disk", 16)
    assert path.stat().st_size == 16 << 20 and store.check("My disk").problems == []
    with pytest.raises(disks.DiskExists):
        store.create("My disk", 16)
    note = tmp_path / "ñote.txt"
    note.write_bytes(b"one")
    store.copy_in("My disk", note, "/note.txt")
    saved = store.backup("My disk")
    again = store.backup("My disk")
    assert saved != again and {b.path for b in store.backups()} == {saved, again}
    note.write_bytes(b"two two")
    with pytest.raises(disks.DiskExists):
        store.copy_in("My disk", note, "/note.txt")
    assert store.files("My disk") == [*NEW, ("note.txt", False, 3)]
    store.copy_in("My disk", note, "/note.txt", overwrite=True)
    out = tmp_path / "out.txt"
    store.copy_out("My disk", "/note.txt", out)
    assert out.read_bytes() == b"two two"
    with pytest.raises(disks.DiskExists):
        store.copy_out("My disk", "/note.txt", out)
    with pytest.raises(disks.DiskExists):
        store.restore(saved, "My disk")
    assert store.files("My disk") == [*NEW, ("note.txt", False, 7)]
    kept = store.restore(saved, "My disk", overwrite=True)
    assert store.files("My disk") == [*NEW, ("note.txt", False, 3)]
    assert store.restore(kept, "Copy") is None
    assert store.files("Copy") == [*NEW, ("note.txt", False, 7)] and [d.name for d in store.disks()] == ["Copy", "My disk"]
    assert not list(home.rglob("*.partial")) and not list(home.rglob("*.new"))


@pytest.mark.parametrize("name", ["", " ", "..", "a/b", "a\\b", "nul", "COM1", "é", "x" * 41, "a.b", "-x", "a:b", "a,b"])
def test_disk_names_that_cannot_work_are_refused(store, name):
    with pytest.raises(disks.DiskError):
        store.create(name, 16)
    assert not store.folder.exists()


def test_names_for_the_other_side():
    assert disks.suggest_name("Ünïcode näme.txt") == "Unicode_name.txt"
    assert disks.suggest_name("中文.txt") == "__.txt"
    assert disks.suggest_name("a" * 60 + ".txt") == "a" * 27 + ".txt"
    for name in ("", "..", ".", "中", "x" * 99, "." * 40, "a/b", "\x00", "é" * 50):
        assert disks.sefs.name_ok(disks.suggest_name(name).encode())
    assert [disks.windows_name(n) for n in ("a:b", "NUL", "con.txt", "x.", "ok.txt", "...")] == ["a_b", "_NUL", "_con.txt", "x", "ok.txt", "file"]


def test_a_disk_is_never_replaced_without_asking(store, tmp_path, monkeypatch):
    mine = store.create("Mine", 16)
    disks.sefs.make_folder(image := disks.sefs.Image.load(mine), "/home")
    image.write("/home/note", b"important")
    image.save(mine)
    before, other = mine.read_bytes(), store.create("Other", 16)
    backup = store.backup("Other")
    for replace in (lambda: store.add(other, "Mine"), lambda: store.restore(backup, "Mine"), lambda: store.create("Mine", 16),
                    lambda: disks.write_file(mine, [b"x"], 1)):
        with pytest.raises(disks.DiskExists):
            replace()
        assert mine.read_bytes() == before
    if not disks.host.WINDOWS:                              # a drive that knows no links, such as many USB sticks
        def no_links(*names):
            raise OSError(1, "Operation not permitted")
        monkeypatch.setattr(disks.os, "link", no_links)
        with pytest.raises(FileExistsError):
            disks._publish(other, mine, False, None)
        assert mine.read_bytes() == before
        assert disks.write_file(tmp_path / "new", [b"abc"], 3) and (tmp_path / "new").read_bytes() == b"abc"


def test_a_copy_that_was_not_stored_whole_is_not_kept(store, tmp_path, monkeypatch):
    target = tmp_path / "copy"
    target.write_bytes(b"old")
    with pytest.raises(disks.DiskError, match="did not store it correctly"):
        disks.write_file(target, [b"abc"], 5, overwrite=True)           # less arrived than was promised
    monkeypatch.setattr(disks, "digest_of", lambda path: "something else")
    with pytest.raises(disks.DiskError, match="did not store it correctly"):
        disks.write_file(target, [b"abc"], 3, overwrite=True)
    assert target.read_bytes() == b"old" and [p.name for p in tmp_path.glob("copy*")] == ["copy"]


def test_damaged_disk_is_reported_and_never_written(store, tmp_path):
    path = store.create("d", 16)
    image = disks.sefs.Image.load(path)
    image.data[image.bitmap * 4096 + 3000 // 8] |= 1 << 3000 % 8          # a block in use that belongs to nothing
    path.write_bytes(image.data)
    before = path.read_bytes()
    assert store.check("d").problems
    note = tmp_path / "n"
    note.write_text("x")
    with pytest.raises(disks.DiskError, match="damaged"):
        store.copy_in("d", note, "/n")
    with pytest.raises(disks.DiskError, match="damaged"):
        store.add(path, "e")
    assert path.read_bytes() == before and checks.check_disks(store)[0].state == checks.NOTE
    saved = store.backup("d")                       # a damaged disk may still be worth keeping
    with pytest.raises(disks.DiskError, match="damaged"):
        store.restore(saved, "new")


def test_any_bytes_as_a_disk_give_a_plain_message(store):
    import random
    rng = random.Random(3)
    path = store.create("d", 16)
    good = bytearray(path.read_bytes()[:1 << 20])
    cases = [b"", b"x", bytes(4096), good[:4096], bytes(good), rng.randbytes(9000)]
    for _ in range(40):
        bad = bytearray(path.read_bytes()) if not cases else bytearray(good + bytes(15 << 20))
        for _ in range(rng.randrange(1, 60)):
            bad[rng.randrange(31 * 4096)] = rng.randrange(256)
        cases.append(bytes(bad))
    for data in cases:
        path.write_bytes(data)
        for use in (lambda: store.check("d"), lambda: store.files("d"), lambda: checks.check_disks(store)):
            try:
                use()
            except disks.DiskError as error:
                assert str(error).endswith(".")


# ---- a disk from an older version ----
def older(path, full=False):
    """A disk as another version left it: one other program, no /apps, and files of the user. Returns its bytes."""
    image = disks.sefs.Image.create(16 << 20)
    for name, content in (("/bin", None), ("/bin/ls", b"from another version"), ("/bin/mine", b"my own program"), ("/home", None),
                          ("/home/letter", b"Dear reader\n" * 5000)):
        image.mkdir(name) if content is None else image.write(name, content)
    while full and (free := sum(not image.used(block) for block in range(image.blocks))) > 40:
        image.write(f"/home/big{free}", bytes(min(disks.sefs.MAX_SIZE, (free - 30) * disks.sefs.BLOCK)))
    path.parent.mkdir(parents=True, exist_ok=True)
    image.save(path)
    return path.read_bytes()


def current(path):
    """It has every program of this version, and the user's files are as they were."""
    image = disks.sefs.Image.load(path)
    return image.check() == ([], []) and all(image.read(name) == content for name, content in disks.new_disk.programs().items()) \
        and image.read("/bin/mine") == b"my own program" and image.read("/home/letter") == b"Dear reader\n" * 5000


def test_an_older_disk_gets_the_programs_of_this_version(store):
    older(store.path("Old"))
    assert sorted(store.refresh("Old")) == sorted([*disks.new_disk.programs(), "/addons/on"]) and current(store.path("Old"))
    was = store.path("Old").stat()
    assert store.refresh("Old") == []                       # nothing to do: nothing is written
    now = store.path("Old").stat()
    assert (now.st_ino, now.st_mtime_ns) == (was.st_ino, was.st_mtime_ns)
    store.create("New", 16)
    assert store.refresh("New") == [] and not list(store.home.rglob("*.partial"))


@pytest.mark.parametrize("moment, done", [
    ("disks.os.fsync = lambda file: os._exit(9)", False),
    ("disks.os.replace = lambda a, b: os._exit(9)", False),
    ("real = disks.os.replace; disks.os.replace = lambda a, b: (real(a, b), os._exit(9))", True)])
def test_a_crash_while_programs_are_replaced_leaves_a_whole_disk(store, home, moment, done):
    before = older(store.path("Old"))
    result = python(f"""
        import os
        from pathlib import Path
        from app import disks
        {moment}
        disks.Disks(Path(sys.argv[1])).refresh("Old")
        """, home)
    assert result.returncode == 9, result.stderr[-300:]
    assert current(store.path("Old")) if done else store.path("Old").read_bytes() == before
    store.clean_up()
    store.refresh("Old")
    assert current(store.path("Old"))


def test_a_disk_that_cannot_get_the_programs_is_left_as_it_is(store, monkeypatch):
    path = store.path("Old")
    # Damaged, or not a disk at all: refused, and the app does not start it.
    image = disks.sefs.Image(bytearray(older(path)))
    image.add_entry(disks.sefs.ROOT, "home", image.new_inode(disks.sefs.FILE, b""))
    image.save(path)
    before = path.read_bytes()
    with pytest.raises(disks.DiskDamaged, match="is damaged"):
        store.refresh("Old")
    assert path.read_bytes() == before
    path.write_bytes(b"x" * 70000)
    with pytest.raises(disks.DiskError, match="cannot be used"):
        store.refresh("Old")
    assert path.read_bytes() == b"x" * 70000
    # Whole, but there is no room: on the disk itself, then on this computer. It can still be used.
    before = older(path, full=True)
    with pytest.raises(disks.NotRefreshed, match="could not be replaced"):
        store.refresh("Old")
    assert path.read_bytes() == before and store.check("Old").problems == []
    before = older(path)
    monkeypatch.setattr(disks.shutil, "disk_usage", lambda p: shutil._ntuple_diskusage(1 << 40, 0, 5 << 20))
    with pytest.raises(disks.NotRefreshed, match="only 5 MB is free"):
        store.refresh("Old")
    assert path.read_bytes() == before


@needs_qemu
@linux
def test_the_runner_brings_an_older_disk_up_to_date(tmp_path):
    def run(disk):                                  # the first characters are lost while the serial port is switched on
        return subprocess.run([sys.executable, str(ROOT / "tests" / "run_kernel_qemu.py"), "--interactive", "--no-net", "--disk", str(disk)],
                              input="\n\nrun /bin/ls /home\noff\n", capture_output=True, text=True, timeout=120).stdout
    path = tmp_path / "old disk.img"
    older(path)
    said = run(path)
    assert "Replaced" in said and "letter" in said and "Shutting down" in said and current(path), said[-800:]
    assert "Replaced" not in run(path)
    image = disks.sefs.Image(bytearray(older(path)))
    image.add_entry(disks.sefs.ROOT, "home", image.new_inode(disks.sefs.FILE, b""))
    image.save(path)
    said = run(path)
    assert "is damaged" in said and "Shutting down" in said and disks.sefs.Image.load(path).read("/bin/ls") == b"from another version", said[-800:]


def test_damaged_backup_is_not_restored(store):
    store.create("d", 16)
    saved = store.backup("d")
    data = bytearray(saved.read_bytes())
    data[-5] ^= 1                                   # in free space: only the checksum can tell
    saved.write_bytes(data)
    before = store.path("d").read_bytes()
    with pytest.raises(disks.DiskError, match="checksum"):
        store.restore(saved, "d", overwrite=True)
    assert store.path("d").read_bytes() == before and len(store.backups()) == 1


def test_too_large_file_is_refused_before_it_is_read(store, tmp_path):
    store.create("d", 16)
    big = tmp_path / "big"
    with open(big, "wb") as f:
        if sys.platform == "win32":                     # "sparse", or Windows really writes a terabyte of zeros
            import ctypes
            import msvcrt
            done = ctypes.c_ulong()
            assert ctypes.windll.kernel32.DeviceIoControl(ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno())), 0x900C4, None, 0, None, 0, ctypes.byref(done), None)
        f.seek((1 << 40) - 1)
        f.write(b"\0")
    with pytest.raises(disks.DiskError, match="too large"):
        store.copy_in("d", big, "/big")
    with pytest.raises(disks.DiskError, match="too large"):
        store.add(big, "big")


def test_full_drive_is_noticed_first(store, monkeypatch):
    store.create("d", 16)
    monkeypatch.setattr(disks.shutil, "disk_usage", lambda p: shutil._ntuple_diskusage(1 << 40, 0, 5 << 20))
    with pytest.raises(disks.DiskError, match="needs 16 MB and only 5 MB is free"):
        store.backup("d")
    assert store.backups() == [] and store.check("d").problems == []


@linux
def test_drive_that_fills_up_in_the_middle_leaves_everything_as_it_was(store, home, tmp_path):
    store.create("d", 16)
    (tmp_path / "n").write_text("new")
    before = store.path("d").read_bytes()
    result = python("""
        import resource, signal
        from pathlib import Path
        from app import disks
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (5 << 20, 5 << 20))       # every write fails after 5 MB
        store = disks.Disks(Path(sys.argv[1]))
        for job in (lambda: store.backup("d"), lambda: store.copy_in("d", Path(sys.argv[2]), "/n"), lambda: store.create("e", 16)):
            try:
                job()
            except disks.DiskError as error:
                print(error)
        """, home, tmp_path / "n")
    assert result.stdout.count("the drive is full") == 3, result
    assert store.path("d").read_bytes() == before and store.backups() == [] and [d.name for d in store.disks()] == ["d"]
    assert not list(home.rglob("*.partial"))


def test_read_only_folder(store, monkeypatch, tmp_path):
    store.create("d", 16)
    real = open

    def refuse(path, mode="r", *a, **k):
        if "w" in mode and str(path).endswith(".partial"):
            raise PermissionError(13, "Permission denied")
        return real(path, mode, *a, **k)
    monkeypatch.setattr("builtins.open", refuse)
    for job in (lambda: store.backup("d"), lambda: store.create("e", 16)):
        with pytest.raises(disks.DiskError, match="read-only or protected"):
            job()


@linux
@pytest.mark.skipif(not hasattr(os, "geteuid") or os.geteuid() == 0, reason="root may write anywhere")
def test_really_read_only_folder(store):
    store.create("d", 16)
    store.folder.chmod(stat.S_IRUSR | stat.S_IXUSR)
    try:
        with pytest.raises(disks.DiskError, match="read-only"):
            store.create("e", 16)
    finally:
        store.folder.chmod(0o700)


CRASH = """
    import os, signal
    from pathlib import Path
    from app import disks
    store = disks.Disks(Path(sys.argv[1]))
    real, count = disks._read, 0
    def dies(file, size):
        for i, chunk in enumerate(real(file, size)):
            if i == 7:
                os.kill(os.getpid(), signal.SIGKILL) if hasattr(signal, "SIGKILL") else os._exit(9)
            yield chunk
    disks._read = dies
    """


def test_crash_during_backup_leaves_no_backup_and_a_whole_disk(store, home):
    store.create("d", 16)
    before = store.path("d").read_bytes()
    result = python(CRASH + "store.backup('d')", home)
    assert result.returncode != 0
    assert len(list(home.rglob("*.partial"))) == 1 and store.backups() == []
    assert store.path("d").read_bytes() == before
    assert store.clean_up() == 1 and not list(home.rglob("*.partial"))
    assert store.backup("d").read_bytes() == before


def test_crash_just_before_a_disk_is_replaced_keeps_the_old_one(store, home, tmp_path):
    store.create("d", 16)
    (tmp_path / "n").write_text("new")
    before = store.path("d").read_bytes()
    result = python("""
        import os
        from pathlib import Path
        from app import disks
        disks.os.replace = lambda a, b: os._exit(9)
        disks.Disks(Path(sys.argv[1])).copy_in("d", Path(sys.argv[2]), "/n")
        """, home, tmp_path / "n")
    assert result.returncode == 9, result
    assert store.path("d").read_bytes() == before and store.clean_up() == 1


def test_only_own_leftovers_are_removed(store, home):
    store.create("d", 16)
    (home / "backups").mkdir()
    for name in ("disks/d.img.123.partial", "backups/x.img.sha256.9.partial"):
        (home / name).write_text("half")
    for name in ("disks/holiday.partial", "disks/notes.txt", "backups/d.img"):
        (home / name).write_text("mine")
    assert store.clean_up() == 2
    assert sorted(p.name for p in home.rglob("*") if p.is_file()) == ["d.img", "d.img", "holiday.partial", "notes.txt"]


def test_copying_out_cannot_replace_a_disk_or_a_backup(store, tmp_path):
    store.create("d", 16)
    (tmp_path / "n").write_text("new")
    store.copy_in("d", tmp_path / "n", "/n")
    saved = store.backup("d")
    for target in (store.path("d"), saved, store.folder / "new.txt"):
        with pytest.raises(disks.DiskError, match="another folder"):
            store.copy_out("d", "/n", target, overwrite=True)
    assert store.check("d").problems == [] and store.files("d") == [*NEW, ("n", False, 3)] and not (store.folder / "new.txt").exists()


def test_disk_with_a_name_that_qemu_may_not_open_is_mentioned(store):
    store.create("d", 16)
    store.path("d").rename(store.folder / "дискета.img")
    assert store.disks() == [] and "дискета.img" in checks.check_disks(store)[0].detail
    store.add(store.folder / "дискета.img", "plain")
    assert [d.name for d in store.disks()] == ["plain"] and store.check("plain").problems == []


def test_disk_held_by_another_program_is_left_alone(store, home, tmp_path):
    store.create("d", 16)
    (tmp_path / "n").write_text("new")
    saved = store.backup("d")
    holder = subprocess.Popen([sys.executable, "-c", f"import sys; sys.path.insert(0, {str(ROOT)!r})\nfrom pathlib import Path\nfrom app import disks\n"
                               "with disks.hold(Path(sys.argv[1])):\n print('held', flush=True)\n sys.stdin.read()", str(store.path("d"))],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        assert holder.stdout.readline().strip() == "held"
        assert store.busy("d")
        for job in (lambda: store.check("d"), lambda: store.backup("d"), lambda: store.files("d"), lambda: store.copy_in("d", tmp_path / "n", "/n"),
                    lambda: store.restore(saved, "d", overwrite=True), lambda: store.refresh("d")):
            with pytest.raises(disks.DiskBusy):
                job()
        assert "In use" in checks.check_disks(store)[0].detail and len(store.backups()) == 1
    finally:
        holder.communicate("")
    assert not store.busy("d")


@pytest.mark.skipif(sys.platform != "win32", reason="Windows only")
def test_disk_opened_the_way_qemu_opens_it_on_windows(store, tmp_path):
    import ctypes
    store.create("d", 16)
    (tmp_path / "n").write_text("new")
    kernel = ctypes.WinDLL("kernel32")
    kernel.CreateFileW.restype = ctypes.c_void_p
    kernel.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    handle = kernel.CreateFileW(str(store.path("d")), 0xC0000000, 1, None, 3, 0, None)      # read and write; others may only read
    try:
        assert handle not in (None, ctypes.c_void_p(-1).value)
        for job in (lambda: store.check("d"), lambda: store.backup("d"), lambda: store.copy_in("d", tmp_path / "n", "/n"), lambda: store.refresh("d")):
            with pytest.raises(disks.DiskBusy):
                job()
    finally:
        kernel.CloseHandle(ctypes.c_void_p(handle))
    assert not store.busy("d")


# ---- running ----
def wait(true, seconds=60):
    end = time.monotonic() + seconds
    while not true():
        assert time.monotonic() < end, "timed out"
        time.sleep(.05)


@pytest.fixture
def pc(home):
    m = machine.Machine(home)
    yield m
    m.kill()


KERNEL = (ROOT / "kernel" / "kernel.elf").read_bytes()


@needs_qemu
def test_start_use_and_shut_down(pc, store, home):
    disk = store.create("My disk", 16)
    pc.start(QEMU, KERNEL, machine.TEXT, 128, disk)
    with pytest.raises(machine.MachineError, match="already"):
        pc.start(QEMU, KERNEL, machine.TEXT, 128, disk)
    wait(lambda: pc.ready)
    assert "memory: 128 MiB" in pc.text and "[ok] disk" in pc.text
    before = disk.read_bytes()
    for job in (lambda: store.backup("My disk"), lambda: store.check("My disk")):
        with pytest.raises(disks.DiskBusy):         # this time the lock is QEMU's own
            job()
    assert disk.read_bytes() == before
    pc.send_line("write /hello from the app")
    wait(lambda: pc.text.count("openos> ") == 2)
    pc.send_line("run sh")
    wait(lambda: "sh> " in pc.text)
    pc._type(b"rm /hello")                          # half a line; shutting down must not run it
    assert pc.stop(30) and not pc.running
    assert pc.ending() == ("SE OpenOS shut down.", False)
    assert store.files("My disk") == [*USED, ("hello", False, 13)] and store.check("My disk").problems == []
    assert "Shutting down" in (home / "logs" / "last-run.log").read_text()
    pc.start(QEMU, KERNEL, machine.TEXT, 128, disk)
    wait(lambda: pc.ready)
    assert "Shutting down" not in pc.text
    pc._type(b"write /half x")                      # the same at the first prompt
    assert pc.stop(30)
    assert store.files("My disk") == [*USED, ("hello", False, 13)]
    pc.start(QEMU, KERNEL, machine.TEXT, 128, None)
    wait(lambda: pc.ready)
    assert "[ok] disk" not in pc.text
    assert "Shutting down" in (home / "logs" / "previous-run.log").read_text()


@needs_qemu
def test_the_app_locks_the_disk_where_qemu_does_not(pc, store, monkeypatch):
    held, start = [], host.spawn

    def spawn(command, folder):
        with monkeypatch.context() as here:
            here.setattr(host, "WINDOWS", sys.platform == "win32")
            return start(command, folder)
    disk = store.create("d", 16)
    monkeypatch.setattr(host, "WINDOWS", True)
    monkeypatch.setattr(host, "lock", held.append)
    monkeypatch.setattr(host, "spawn", spawn)
    pc.start(QEMU, KERNEL, machine.TEXT, 128, disk)
    assert len(held) == 1 and Path(held[0].name) == disk and not held[0].closed
    wait(lambda: pc.ready)
    assert pc.stop(30) and held[0].closed
    monkeypatch.setattr(host, "spawn", lambda cmd, folder: (_ for _ in ()).throw(FileNotFoundError(2, "gone")))
    with pytest.raises(machine.MachineError, match="could not be started"):
        pc.start(QEMU, KERNEL, machine.TEXT, 128, disk)
    assert len(held) == 2 and held[1].closed

    def refuse(file):
        raise OSError(33, "locked")
    monkeypatch.setattr(host, "lock", refuse)
    with pytest.raises(machine.MachineError, match="d is in use"):
        pc.start(QEMU, KERNEL, machine.TEXT, 128, disk)
    assert not pc.running and pc.held is None


@needs_qemu
def test_a_system_that_does_not_answer_is_switched_off(pc):
    pc.start(QEMU, KERNEL, machine.TEXT, 128)
    wait(lambda: pc.ready)
    process = pc.process
    if hasattr(signal, "SIGSTOP"):
        os.kill(process.pid, signal.SIGSTOP)
    else:
        pc._type = lambda data: None
    assert not pc.stop(1)
    assert process.returncode is not None and "switched off" in pc.ending()[0]


@needs_qemu
def test_kernel_crash_is_reported(pc):
    pc.start(QEMU, KERNEL, machine.TEXT, 128)
    wait(lambda: pc.ready)
    pc.send_line("crash")
    wait(lambda: not pc.running)
    pc.kill()
    assert pc.ending()[1] and "crashed" in pc.ending()[0]


def gone(pid):
    if sys.platform == "win32":
        import ctypes
        kernel = ctypes.WinDLL("kernel32")
        kernel.OpenProcess.restype = ctypes.c_void_p
        handle = kernel.OpenProcess(0x100000, False, pid)               # SYNCHRONIZE
        ended = not handle or kernel.WaitForSingleObject(ctypes.c_void_p(handle), 0) == 0
        if handle:
            kernel.CloseHandle(ctypes.c_void_p(handle))
        return ended
    try:
        return "\nState:\tZ" in Path(f"/proc/{pid}/status").read_text()     # ended, and waiting for init
    except (FileNotFoundError, ProcessLookupError):
        return True


ENDS = ["os._exit(1)", "raise SystemExit"] + ([] if sys.platform == "win32" else ["os.kill(os.getpid(), 9)"])


@pytest.mark.parametrize("end", ENDS)
def test_nothing_the_app_starts_outlives_it(home, end):
    home.mkdir()
    result = python(f"""
        import os
        from pathlib import Path
        from app import host
        child = host.spawn([sys.executable, "-c", "print('up', flush=True); import time; time.sleep(300)"], Path(sys.argv[1]))
        assert child.stdout.readline().strip() == b"up"
        print(child.pid, flush=True)
        {end}
        """, home)
    pid = int(result.stdout)
    wait(lambda: gone(pid), 10)


@needs_qemu
@pytest.mark.parametrize("end", ENDS)
def test_qemu_never_outlives_the_app(home, end):
    result = python(f"""
        import os, time
        from pathlib import Path
        from app import checks, machine
        m = machine.Machine(Path(sys.argv[1]))
        m.start(checks.find_qemu(), checks.read_kernel()[0], "text", 128)
        while not m.ready: time.sleep(.05)
        print(m.process.pid, flush=True)
        {end}
        """, home)
    pid = int(result.stdout)
    wait(lambda: gone(pid), 10)


@linux
def test_qemu_that_stops_at_once_is_explained(pc, tmp_path):
    pc.start(fake_qemu(tmp_path, "echo 'qemu: could not open the screen'; exit 1"), KERNEL)
    wait(lambda: not pc.running)
    pc.kill()
    text, bad = pc.ending()
    assert bad and "could not open the screen" in text


def test_start_failures_have_plain_messages(pc, home, monkeypatch):
    with pytest.raises(machine.MachineError, match="could not be started"):
        pc.start(str(home / "nothing here"), KERNEL)
    with pytest.raises(machine.MachineError):
        pc.start("qemu", KERNEL, memory_mb=3)
    with pytest.raises(machine.MachineError):
        pc.start("qemu", KERNEL, mode="phone")
    monkeypatch.setattr(disks.shutil, "disk_usage", lambda p: shutil._ntuple_diskusage(1 << 40, 0, 0))
    with pytest.raises(machine.MachineError, match="not saved"):
        pc.start("qemu", KERNEL)
    assert not pc.running and pc.stop()


def test_qemu_gets_only_short_plain_paths(store, home):
    disk = store.path("My disk").relative_to(home).as_posix()
    for mode in (machine.WINDOW, machine.PHONE, machine.TEXT):
        line = machine.command("qemu", mode, 512, disk)
        assert all(part.isascii() for part in line) and "file=disks/My disk.img" in " ".join(line)
        assert "none" == line[line.index("-nic") + 1] and ("-display" in line) == (mode == machine.TEXT)


def test_the_network_can_be_switched_off(pc):
    """On, programs reach out and nothing reaches in. Off, there is no network device at all."""
    for mode in (machine.WINDOW, machine.PHONE, machine.TEXT):
        on, off = (machine.command("qemu", mode, 512, None, network=n) for n in (True, False))
        assert machine.command("qemu", mode, 512, None) == on and sorted(on) == sorted(off + machine.NETWORK)
        assert "virtio-rng-device" in off and "fwd" not in " ".join(on) and not any("net" in part for part in off)


@linux
def test_a_qemu_without_a_network_says_what_to_do(pc, tmp_path):
    said = "qemu: -netdev user,id=net0: network backend 'user' is not compiled into this binary"
    pc.start(fake_qemu(tmp_path, f'echo "{said}"; exit 1'), KERNEL)
    wait(lambda: not pc.running)
    pc.kill()
    assert pc.ending() == ("This QEMU cannot give SE OpenOS a network. Switch Network off and start again.", True)


def test_typing_that_the_kernel_cannot_read_is_refused(pc):
    for line in ("ключ", "a\nb", "\x03", "x" * 201):
        with pytest.raises(machine.MachineError):
            pc.send_line(line)


def test_typing_on_windows_is_slow_and_uses_line_feeds(pc, monkeypatch):
    sent = []

    class Pipe:
        write, flush, close = sent.append, lambda self: None, lambda self: None

    class Process:
        stdin = stdout = Pipe()
        returncode = 0
        poll = staticmethod(lambda: None)
    pc.process = Process()
    pc.process.stdin.write = sent.append
    monkeypatch.setattr(host, "WINDOWS", True)
    pc.send_line("write /a hello")
    pc.process = None
    assert b"".join(sent) == b"write /a hello\n" and max(map(len, sent)) <= 4


def test_output_becomes_plain_text():
    out = machine.Output()
    for part in (b"one\r\ntw", b"x\b \bo\n\xc3", b"\xa9 \x1b[31m \xff\x07\x7f\n", b"\b\b"):
        out.feed(part)
    assert out.text == "one\ntwo\né [31m \ufffd\n"
    assert not out.prompted
    out.feed(b"openos> \n")
    out.feed(b"0123456789\n" * 60000)
    assert out.prompted and "openos> " not in out.text         # a long log loses its start, but it can still be typed to
    out.text = ""
    out.feed(b"0123456789\n" * 60000)
    assert len(out.text) <= machine.KEEP and out.text.startswith("0123456789\n") and out.dropped


# ---- the window and the launcher ----
def tk_python():
    """A Python with tkinter: this one, or another on this computer."""
    for name in (sys.executable, "python3.12", "python3", "/usr/bin/python3", "python3.13", "python3.11"):
        path = shutil.which(name)
        if path and subprocess.run([path, "-c", "import sys, tkinter; sys.exit(sys.version_info < (3, 10))"], capture_output=True).returncode == 0:
            return path
    return None


def window(home, dpi, size, *args, root=ROOT):
    interpreter = tk_python()
    if not interpreter:
        pytest.skip("no Python with tkinter")
    command = [interpreter, str(root / "tests" / "app_window.py"), str(home), *args]
    if sys.platform != "win32":
        if not (xvfb := shutil.which("xvfb-run")):
            pytest.skip("Xvfb is not installed")
        command = [xvfb, "-a", "-s", f"-screen 0 {size}x24 -dpi {dpi}", *command]
    home.mkdir()
    result = subprocess.run(command, capture_output=True, text=True, timeout=300, errors="replace")
    assert result.returncode == 0 and "WINDOW TEST PASSED" in result.stdout, result.stdout + result.stderr


@needs_qemu
def test_every_page_and_button_in_the_real_window(home, release):
    """From the release, at 100% on a small laptop."""
    window(home, 96, "1366x768", root=release)


@needs_qemu
def test_the_real_window_at_200_percent(home):
    window(home, 192, "1920x1080")


def test_window_without_qemu_shows_what_to_do(home):
    window(home, 120, "1366x768", "--no-qemu")


def test_launcher_file():
    raw = (ROOT / "windows" / "SE-OpenOS.bat").read_bytes()
    assert raw.count(b"\n") == raw.count(b"\r\n") > 20 and raw.isascii() and raw.startswith(b"@echo off\r\n")
    text = raw.decode()
    assert "Python is missing" in text and "https://www.python.org/downloads/windows/" in text and "Extract All" in text
    assert text.count("pause") == 3
    labels = set(re.findall(r"(?m)^:(\w+)", text))
    assert labels == set(re.findall(r"goto (\w+)", text))


@pytest.mark.skipif(sys.platform != "win32", reason="Windows only")
def test_launcher_double_click(tmp_path):
    folder = tmp_path / "SE OpenOS (1)"
    (folder / "windows").mkdir(parents=True)
    launcher = shutil.copy(ROOT / "windows" / "SE-OpenOS.bat", folder / "windows")

    def click(**env):
        result = subprocess.run(["cmd", "/c", "call", str(launcher)], input="\r\n", capture_output=True, text=True, timeout=60, env={**os.environ, **env})
        return result.returncode, result.stdout
    code, text = click()                            # opened inside the ZIP: the rest is missing
    assert code and "Extract All" in text
    (folder / "app").mkdir()
    (folder / "app" / "__main__.py").write_text(textwrap.dedent("""
        import sys, pathlib
        if "--check" in sys.argv:
            print("checked")
            sys.exit(2 * pathlib.Path(__file__).with_name("unfit").exists())
        pathlib.Path(__file__).with_name("opened").write_text("yes")
        """))
    (folder / "app" / "unfit").touch()
    code, text = click()
    assert code and "checked" in text and not (folder / "app" / "opened").exists()
    (folder / "app" / "unfit").unlink()
    code, text = click()
    assert code == 0 and "checked" in text
    wait((folder / "app" / "opened").exists, 30)
    code, text = click(PATH=os.path.join(os.environ["SystemRoot"], "System32"))
    assert "Python is missing" in text or "checked" in text     # some PCs keep py.exe in the Windows folder


def test_launcher_check_says_when_python_is_unfit():
    interpreter = tk_python()
    main = str(ROOT / "app" / "__main__.py")
    if interpreter:
        assert subprocess.run([interpreter, main, "--check"], timeout=30).returncode == 0
    without = subprocess.run([sys.executable, "-c", f"import runpy, sys; sys.modules['tkinter'] = None; sys.argv = ['x', '--check']; "
                              f"runpy.run_path({main!r}, run_name='__main__')"], capture_output=True, text=True, timeout=30)
    assert without.returncode == 2 and "tkinter" in without.stdout and "python.org" in without.stdout


def test_second_copy_of_the_app_does_not_open(home):
    interpreter = tk_python()
    if not interpreter:
        pytest.skip("no Python with tkinter")
    home.mkdir()
    with open(home / "app.lock", "a+b") as held:
        host.lock(held)
        result = subprocess.run([interpreter, str(ROOT / "app" / "__main__.py")], env={**os.environ, "SE_OPENOS_HOME": str(home)},
                                capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and "already open" in result.stderr


def test_the_app_has_no_phone_usb_or_download_code():
    source = "\n".join(p.read_text(encoding="utf-8") for p in (ROOT / "app").glob("*.py"))
    imports = set(re.findall(r"(?m)^\s*(?:import|from) ([\w.]+)", source))
    assert imports <= {"__future__", "app", "app.disks", "codecs", "contextlib", "ctypes", "dataclasses", "errno", "fcntl", "hashlib", "importlib.util",
                       "manifest", "msvcrt", "new_disk", "os", "pathlib", "queue", "re", "sefs", "shutil", "signal", "struct", "subprocess", "sys", "tempfile",
                       "threading", "time", "tkinter", "traceback", "unicodedata", "webbrowser"}
    for word in ("libusb", "usbmux", "idevice", "irecovery", "urlopen", "urlretrieve", "socket", "winget", "pip install", "Get-Pnp", "SetupDi"):
        assert word not in source
    assert "SE OpenOS cannot be installed on an iPhone" in source and "This app never talks to a phone" in source
