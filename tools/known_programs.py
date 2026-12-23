#!/usr/bin/env python3
"""Writes kernel/perm_known.h: the SHA-256 of every program for the disk, for the kernel build.

  known_programs.py OUTPUT FILE ...

The kernel runs a file from the disk without a signature only if its hash is in this list and it has
the same name. Permissions are not decided here: "line_NAME" is the line of that name in
kernel/perm_programs.h, and a program without one stops the build."""
from __future__ import annotations
import hashlib
import re
import sys
from pathlib import Path


def text(files: list[Path]) -> str:
    out = ["/* Made by tools/known_programs.py. */"]
    names = [f.name for f in files]
    for file, name in zip(files, names):
        if not re.fullmatch(r"[a-z][a-z0-9_]{0,14}", name) or names.count(name) > 1:
            raise SystemExit(f"known_programs: {file}: a program needs a name of its own, up to 15 small letters, digits and _")
        digest = ", ".join(f"0x{b:02x}" for b in hashlib.sha256(file.read_bytes()).digest())
        out.append(f"{{ line_{name}, {{ {digest} }} }},")
    return "\n".join(out) + "\n"


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    Path(sys.argv[1]).write_text(text([Path(f) for f in sys.argv[2:]]), encoding="ascii")
