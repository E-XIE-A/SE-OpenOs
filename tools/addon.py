#!/usr/bin/env python3
"""Put your own programs on a SE OpenOS disk as add-ons. Run this on your PC while SE OpenOS is shut down.

  python tools/addon.py list DISK.img
  python tools/addon.py add  DISK.img PROGRAM --about "what it is" [--name NAME] [--window]

An add-on is one program and a line that says what it is. In SE OpenOS it then shows up in the launcher, and
its name can be typed in the shell. There, "addons" lists them, "addons off NAME" switches one off, and
"addons remove NAME" deletes it. The kernel starts an add-on only if it is signed with the key that your
kernel trusts, and gives it no more than its signature asks for. See documentation/ADD-ONS.md.
"""
from __future__ import annotations
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "tools")]
import sefs  # noqa: E402
import sign  # noqa: E402
from app import disks  # noqa: E402

ON = "/addons/on"


class AddonError(Exception):
    pass


def switched_on(disk: sefs.Image) -> list[str]:
    return disk.read(ON).decode("ascii", "replace").split() if disk.lookup(ON)[3] else []


def installed(disk: sefs.Image) -> dict[str, str]:
    """{name: what it is}"""
    found = {}
    for name, kind, _ in disk.listing("/addons") if disk.lookup("/addons")[3] else []:
        about = f"/addons/{name}/about"
        try:
            if kind != sefs.DIRECTORY or not disk.lookup(f"/addons/{name}/{name}")[3]:
                continue
            found[name] = ""                        # also if the description is not a file
            text = disk.read(about) if disk.lookup(about)[3] else b""
        except sefs.SefsError:
            continue
        # The disk may come from somebody else: nothing in it may control the window it is printed in.
        found[name] = "".join(c if c.isprintable() else "." for c in text[:160].decode("utf-8", "replace").split("\n")[0])
    return found


def add(disk: sefs.Image, program: bytes, name: str, about: str, window: bool = False) -> bool:
    """Installs it, or replaces the one with this name, and switches it on."""
    if not re.fullmatch(r"[a-z][a-z0-9_-]{0,26}", name) or name == "on":
        raise AddonError("Use 1 to 27 small letters, digits, - and _ for the name, and start with a letter.")
    if not about.strip() or len(about) > 47 or not about.isascii() or not about.isprintable():
        raise AddonError("Say what it is in 1 to 47 plain characters.")
    if not program.startswith(b"\x7fELF"):
        raise AddonError("This file is not a program for SE OpenOS.")
    for folder in ("/addons", f"/addons/{name}"):
        if not disk.lookup(folder)[3]:
            disk.mkdir(folder)
    disk.write(f"/addons/{name}/{name}", program)
    disk.write(f"/addons/{name}/about", (about.strip() + "\n" + ("window\n" if window else "")).encode())
    disk.write(ON, "".join(f"{n}\n" for n in [*(n for n in switched_on(disk) if n != name), name]).encode())
    return True


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="job", required=True)
    sub.add_parser("list").add_argument("disk", type=Path)
    p = sub.add_parser("add")
    p.add_argument("disk", type=Path)
    p.add_argument("program", type=Path)
    p.add_argument("--about", required=True)
    p.add_argument("--name")
    p.add_argument("--window", action="store_true")
    o = parser.parse_args(argv)
    try:
        if o.job == "list":
            disk = sefs.Image.load(o.disk)
            for name, about in installed(disk).items():
                print(f"{'on' if name in switched_on(disk) else 'off':4} {name:16} {about}")
            return 0
        program, name = o.program.read_bytes(), o.name or o.program.stem
        disks.change(o.disk, lambda disk: add(disk, program, name, o.about, o.window))
    except (AddonError, sefs.SefsError, disks.DiskError, OSError) as error:
        print(f"addon: {error}", file=sys.stderr)
        return 1
    print(f"{name} is on the disk and switched on.")
    if sign.split(program)[1] is None:
        print("It is not signed, so the kernel will refuse to start it. documentation/ADD-ONS.md shows how to sign it.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
