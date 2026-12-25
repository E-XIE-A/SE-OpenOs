#!/usr/bin/env python3
"""Puts the web page together: build/site/ for a web server, and build/se-openos.html, one file with everything.

  python3 web/build_site.py        after "make" in kernel/ and in web/ (or: make -C web site)

The disk is a new one from tools/new_disk.py, with the programs of this build. Both it and the kernel are
compressed. Nothing here depends on the time, so the same sources give the same files.
"""
from __future__ import annotations
import base64
import hashlib
import shutil
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "tools"))
import new_disk  # noqa: E402

BUILD, SOURCE, ICONS = HERE / "build", HERE / "site", ROOT / "install-site" / "assets"
DISK_MB = 16
SEARCH = ("SE OpenOS is a small open-source operating system written from scratch in C, and this page runs it. "
          "An emulator of a 64-bit ARM computer starts its real kernel in the browser. "
          "It has a home screen, programs, files and an on-screen keyboard, and works with a finger or a mouse. "
          "Everything is inside this one page; nothing is sent anywhere.")


def packed(data: bytes) -> bytes:
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


def system() -> bytes:
    """The kernel and the new disk: four sizes, then both, compressed."""
    kernel, disk = (ROOT / "kernel" / "kernel.elf").read_bytes(), bytes(new_disk.image(DISK_MB).data)
    a, b = packed(kernel), packed(disk)
    return struct.pack("<4I", len(a), len(kernel), len(b), len(disk)) + a + b


def replaced(html: str, old: str, new: str) -> str:
    if html.count(old) != 1:
        raise SystemExit(f"index.html does not contain exactly one {old!r}")
    return html.replace(old, new)


def one_file(text: dict[str, str], data: dict[str, bytes], icon: bytes) -> str:
    """No manifest and no service worker, because both need files of their own."""
    link = "data:image/png;base64," + base64.b64encode(icon).decode()
    one = replaced(text["index.html"], '<link rel="manifest" href="manifest.webmanifest">\n', "")
    policy = next(line for line in one.splitlines(keepends=True) if "Content-Security-Policy" in line)
    one = replaced(one, policy, "")
    one = replaced(one, "<title>SE OpenOS</title>\n", f'<title>SE OpenOS</title>\n<meta name="claude:search" content="{SEARCH}">\n')
    one = replaced(one, 'href="icon-192.png"', f'href="{link}"')
    one = replaced(one, 'href="icon-180.png"', f'href="{link}"')
    one = replaced(one, '<link rel="stylesheet" href="style.css">', f"<style>\n{text['style.css']}</style>")
    for name in ("engine.js", "page.js"):
        if "</script" in text[name]:
            raise SystemExit(f"{name} must not contain the end of a script")
    parts = [f'<script type="text/plain" id="file-{name}">{base64.b64encode(content).decode()}</script>' for name, content in data.items()]
    parts += [f'<script id="engine">\n{text["engine.js"]}</script>', "<script>window.seOpenosFiles = true;</script>", f"<script>\n{text['page.js']}</script>"]
    return replaced(one, '<script src="page.js"></script>', "\n".join(parts))


def main() -> int:
    wasm = BUILD / "emu.wasm"
    if not wasm.is_file():
        print("build/emu.wasm is missing: run make -C web site")
        return 1
    site = BUILD / "site"
    shutil.rmtree(site, ignore_errors=True)
    site.mkdir(parents=True)
    text = {name: (SOURCE / name).read_text(encoding="utf-8") for name in ("index.html", "style.css", "page.js", "sw.js", "manifest.webmanifest")}
    text["engine.js"] = (SOURCE / "sefs.js").read_text(encoding="utf-8") + (SOURCE / "engine.js").read_text(encoding="utf-8").replace("'use strict';\n", "", 1)
    data = {"emu.wasm": wasm.read_bytes(), "system.bin": system()}
    icons = {p.name: p.read_bytes() for p in sorted(ICONS.glob("icon-*.png"))}
    everything = hashlib.sha256()
    for name, content in sorted({**{k: v.encode() for k, v in text.items()}, **data, **icons}.items()):
        everything.update(f"{name} {len(content)}\n".encode() + content)
    version = f"{(ROOT / 'VERSION').read_text(encoding='utf-8').strip()}-{everything.hexdigest()[:12]}"
    text["page.js"] = text["page.js"].replace("@VERSION@", version)
    files = ["./", "style.css", "page.js", "engine.js", "manifest.webmanifest", *data, *icons]
    text["sw.js"] = text["sw.js"].replace("@VERSION@", version).replace("@FILES@", str(files))
    for name, content in text.items():
        (site / name).write_text(content, encoding="utf-8", newline="\n")
    for name, content in {**data, **icons}.items():
        (site / name).write_bytes(content)
    single = BUILD / "se-openos.html"
    single.write_text(one_file(text, data, icons["icon-180.png"]), encoding="utf-8", newline="\n")
    total = sum(p.stat().st_size for p in site.iterdir())
    print(f"{site}: {len(list(site.iterdir()))} files, {total / 1e6:.2f} MB, version {version}")
    print(f"{single}: {single.stat().st_size / 1e6:.2f} MB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
