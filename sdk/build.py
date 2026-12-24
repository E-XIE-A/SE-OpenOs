#!/usr/bin/env python3
"""Build a program for SE OpenOS with clang and lld, on Linux or Windows.

  build.py PROGRAM.c [MORE.c ...] [-o OUTPUT]     the default output is build/PROGRAM
  build.py PROGRAM.c --install disk.img           also copy it to /bin/PROGRAM in a disk image

The kernel does not know your program. README.md in this folder says how to run it.
Do not change an image while QEMU is using it.
"""
from __future__ import annotations
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
USER = ROOT / "kernel" / "user"
FLAGS = ["--target=aarch64-none-elf", "-std=gnu11", "-ffreestanding", "-fno-builtin", "-fno-pic", "-fstack-protector-strong",
         "-mstack-protector-guard=global", "-mgeneral-regs-only", "-mstrict-align", "-Os", "-Wall", "-Wextra", "-I", str(USER)]
LINK = ["-nostdlib", "-s", "-z", "max-page-size=64", "-T", str(USER / "lib" / "tool.ld")]


def find(name: str, variable: str) -> str:
    """The tool from the environment variable, the PATH or the usual place on Windows."""
    wanted = os.environ.get(variable) or name
    # Not shutil.which: on Windows it looks in the current folder first, and that can be a folder with downloads.
    places = [""] if os.path.dirname(wanted) else [folder for folder in os.get_exec_path() if os.path.isabs(folder)]
    places += [str(Path(base) / "LLVM" / "bin") for base in (os.environ.get("ProgramFiles"), os.environ.get("ProgramW6432")) if base]
    for place in places:
        for ending in ((".exe", "") if os.name == "nt" else ("",)):
            path = os.path.join(place, wanted + ending)
            if os.path.isfile(path) and os.access(path, os.X_OK):
                return path
    raise SystemExit(f"{wanted} was not found. Linux: install the packages clang and lld. Windows: install LLVM from https://releases.llvm.org "
                     f"and choose to add it to the PATH. Or set {variable}.")


def run(command: list) -> None:
    if subprocess.run([str(c) for c in command]).returncode:
        raise SystemExit("The build failed.")


def build(sources: list, output: Path) -> None:
    clang, lld = find("clang", "CLANG"), find("ld.lld", "LD_LLD")
    with tempfile.TemporaryDirectory() as folder:
        objects = []
        for number, source in enumerate([USER / "start.S", USER / "perm_guard.c", *sources, USER / "lib" / "mem.c"]):
            objects.append(Path(folder) / f"{number}.o")
            run([clang, *FLAGS, "-c", source, "-o", objects[-1]])
        made = Path(folder) / "program"
        run([lld, *LINK, *objects[:-1], "--start-lib", objects[-1], "--end-lib", "-o", made])
        output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(made, output)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("sources", nargs="+", type=Path)
    parser.add_argument("-o", "--output", type=Path)
    parser.add_argument("--install", type=Path, metavar="IMAGE", help="copy the program into this disk image")
    parser.add_argument("--path", help="where it goes in the image (default: /bin/PROGRAM)")
    options = parser.parse_args(argv)
    for source in options.sources:
        if source.suffix != ".c" or not source.is_file():
            parser.error(f"{source} is not a .c file")
    name = options.sources[0].stem
    output = options.output or Path("build") / name
    build(options.sources, output)
    print(f"Built {output} ({output.stat().st_size} bytes)")
    if options.install:
        sys.path.insert(0, str(ROOT / "tools"))
        import sefs
        path = options.path or f"/bin/{name}"
        try:
            image = sefs.Image.load(options.install)
            if not options.path:
                sefs.make_folder(image, "/bin")
            image.write(path, output.read_bytes())
            image.save(options.install)
        except (sefs.SefsError, OSError) as error:
            raise SystemExit(f"Not copied to {options.install}: {error}")
        print(f"Copied to {path} in {options.install}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
