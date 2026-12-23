#!/usr/bin/env python3
"""What is on a new SE OpenOS disk. The runner, the tests and the Windows app all make their disks here.

  python tools/new_disk.py disk.img [SIZE_MB]      refuses to replace a file
"""
from __future__ import annotations
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

FOLDERS = ("apps", "bin")                           # from kernel/, built by "make" there: programs with a window, and commands
WELCOME = b"This file is on the disk of SE OpenOS.\nChange it, then press Ctrl+S.\n"


class NotBuilt(Exception):
    pass


def image(size_mb: int, files=(), starter: bool = True) -> sefs.Image:
    """A new disk with every program in /apps and /bin. files: more (path, contents), or (path, None) for a folder."""
    disk = sefs.Image.create(size_mb << 20)
    for name in FOLDERS:
        folder = ROOT / "kernel" / name
        programs = sorted(p for p in folder.iterdir() if p.is_file()) if folder.is_dir() else []
        if not programs:
            raise NotBuilt("The programs for the disk are missing: run make in kernel/, or use the release ZIP.")
        disk.mkdir(f"/{name}")
        for program in programs:
            disk.write(f"/{name}/{program.name}", program.read_bytes())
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
