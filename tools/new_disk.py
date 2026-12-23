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
    return found


def refresh(disk: sefs.Image) -> list[str]:
    """Put the programs of this build on a disk that already exists. Returns what was missing or different.
    Changes only those files, and only in memory; the caller saves the image. SefsError: they do not fit."""
    changed = []
    for path, content in programs().items():
        folder = path.rsplit("/", 1)[0]
        if not disk.lookup(folder)[3]:
            disk.mkdir(folder)
        ino = disk.lookup(path)[3]
        if not ino or disk.read(path) != content:
            disk.write(path, content)
            changed.append(path)
    return changed


def image(size_mb: int, files=(), starter: bool = True) -> sefs.Image:
    """A new disk with every program in /bin and /apps. files: more (path, contents), or (path, None) for a folder."""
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
