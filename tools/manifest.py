#!/usr/bin/env python3
"""The list of checksums that goes into a release, so the desktop app can notice a damaged file.

It finds files changed by accident, such as a bad download. It is not a signature: someone who
can change a file can also change this list.
"""
from __future__ import annotations
import hashlib
import json
import re
from pathlib import Path, PurePosixPath

NAME = "release-manifest.json"
KERNEL = "kernel/kernel.elf"


class ManifestError(Exception):
    pass


def covered(root: Path) -> list[str]:
    apps = sorted(p.relative_to(root).as_posix() for p in (root / "app").glob("*.py"))
    programs = sorted(p.relative_to(root).as_posix() for folder in ("apps", "bin") for p in (root / "kernel" / folder).glob("*"))
    programs += sorted(p.relative_to(root).as_posix() for p in (root / "kernel" / "addons").glob("*/*"))
    return ["VERSION", KERNEL, *programs, "tools/manifest.py", "tools/new_disk.py", "tools/sefs.py", "tools/version.py", "windows/SE-OpenOS.bat", *apps]


def build(root: Path) -> str:
    version = (root / "VERSION").read_text(encoding="utf-8").strip()
    files = {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in covered(root)}
    return json.dumps(dict(format=1, version=version, files=files), indent=2) + "\n"


def parse(text: str) -> dict:
    """{"version": ..., "files": {name: sha256}}. ManifestError when anything is not as build() writes it."""
    try:
        data = json.loads(text)
        files = data["files"]
        good = data["format"] == 1 and isinstance(data["version"], str) and KERNEL in files and all(
            re.fullmatch(r"[0-9a-f]{64}", digest) and ".." not in PurePosixPath(name).parts and not re.match(r"[/\\]|.:", name)
            for name, digest in files.items())
    except (ValueError, KeyError, TypeError, AttributeError, RecursionError) as error:
        raise ManifestError("the checksum list cannot be read") from error
    if not good:
        raise ManifestError("the checksum list is damaged")
    return data
