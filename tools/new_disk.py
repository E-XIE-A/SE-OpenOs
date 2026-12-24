#!/usr/bin/env python3
"""What is on a new SE OpenOS disk. The runner, the tests and the Windows app all make their disks here.

  python tools/new_disk.py disk.img [SIZE_MB]      refuses to replace a file

The kernel runs the programs in /bin and /apps only if they come from the same build. So a disk that
was made earlier needs the new ones: refresh() below. app/disks.py does it before every start.
"""
from __future__ import annotations
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

BIN = ROOT / "kernel" / "bin"                       # built by "make" in kernel/
FOLDERS = {"/bin": BIN, "/apps": ROOT / "kernel" / "apps"}      # text programs, and programs with a window
ADDONS = ROOT / "kernel" / "addons"                 # one folder for each: the program and a file called about
MOVED = ("/bin/lamps", "/bin/lantern")              # add-ons since 4.0
WELCOME = b"This file is on the disk of SE OpenOS.\nChange it, then press Ctrl+S.\n"


class NotBuilt(Exception):
    pass


def programs() -> dict[str, bytes]:
    """{path on the disk: contents} of everything that belongs to this build."""
    found = {}
    for folder, source in FOLDERS.items():
        files = sorted(p for p in source.iterdir() if p.is_file()) if source.is_dir() else []
        if not files:
            raise NotBuilt("The programs for the disk are missing: run make in kernel/, or use the release ZIP.")
        found.update({f"{folder}/{p.name}": p.read_bytes() for p in files})
    for folder in sorted(p for p in ADDONS.iterdir() if p.is_dir()) if ADDONS.is_dir() else []:
        for name in (folder.name, "about"):
            if not (folder / name).is_file():
                raise NotBuilt("The add-ons for the disk are missing: run make in kernel/, or use the release ZIP.")
            found[f"/addons/{folder.name}/{name}"] = (folder / name).read_bytes()
    return found


def refresh(disk: sefs.Image) -> list[str]:
    """Put the programs of this build on a disk that already exists. Returns what was missing or different.
    Changes only those files, and only in memory; the caller saves the image. SefsError: they do not fit.
    An add-on that was removed stays away, and which ones are switched on is not touched."""
    def kind(path):                                 # None if there is nothing with this name
        try:
            ino = disk.lookup(path)[3]
        except sefs.SefsError:                      # what should be a folder above it is a file
            return None
        return disk.inode(ino)[0] if ino else None
    changed, first = [], not kind("/addons")
    for old in MOVED:                               # first, because it makes room; a copy in /bin could not be switched off
        if first and kind(old) == sefs.FILE:
            disk.remove(old)
            changed.append(old)
    for path, content in programs().items():
        folder = path.rsplit("/", 1)[0]
        addon = path.startswith("/addons/")
        # Something else of the owner's with that name is not ours to change, and no reason to leave the rest undone.
        if addon and not first and (kind(folder) != sefs.DIRECTORY or kind(path) == sefs.DIRECTORY):
            continue
        for part in ["/addons", folder] if addon else [folder]:
            if not disk.lookup(part)[3]:
                disk.mkdir(part)
        ino = disk.lookup(path)[3]
        if not ino or disk.read(path) != content:
            disk.write(path, content)
            changed.append(path)
    if first and ADDONS.is_dir():
        disk.write("/addons/on", "".join(f"{p.name}\n" for p in sorted(ADDONS.iterdir()) if p.is_dir()).encode())
        changed.append("/addons/on")
    for old in MOVED:                               # still there on an older disk: keep it working
        content = (ADDONS / Path(old).name / Path(old).name).read_bytes()
        if kind(old) == sefs.FILE and disk.read(old) != content:
            disk.write(old, content)
            changed.append(old)
    return changed


def image(size_mb: int, files=(), starter: bool = True) -> sefs.Image:
    """A new disk with every program in /bin and /apps, and the add-ons. files: more (path, contents), or (path, None) for a folder."""
    disk = sefs.Image.create(size_mb << 20)
    refresh(disk)
    if starter:
        disk.mkdir("/home")
        disk.write("/home/welcome", WELCOME)
    for path, content in files:
        disk.mkdir(path) if content is None else disk.write(path, content)
    return disk


def main(argv=None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if not 1 <= len(args) <= 2 or args[0].startswith("-"):
        print(__doc__)
        return 2
    target = Path(args[0])
    try:
        disk = image(int(args[1]) if len(args) > 1 else 16)
        with target.open("xb") as file:
            file.write(disk.data)
    except FileExistsError:
        print(f"{target} already exists. Nothing was changed.")
        return 1
    except (NotBuilt, sefs.SefsError, ValueError) as error:
        print(error)
        return 1
    print(f"Made {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
