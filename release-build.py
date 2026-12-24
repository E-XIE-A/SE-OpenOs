#!/usr/bin/env python3
"""Build SE OpenOS release ZIPs from the checked-in project tree."""
from __future__ import annotations
import hashlib
import re
import subprocess
import sys
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "tools"))
import make_utm  # noqa: E402
import manifest  # noqa: E402
import sign  # noqa: E402
OUT = ROOT.parent
VERSION = (ROOT / "VERSION").read_text(encoding="utf-8").strip()

# Never package a tree whose labels or kernel disagree with VERSION.
subprocess.run([sys.executable, str(ROOT / "tools" / "version.py")], check=True)

# A release goes to other people: its kernel must trust nobody's key, and no private key may be in it.
if b"trusted key: []" not in (ROOT / manifest.KERNEL).read_bytes():
    raise SystemExit("kernel.elf trusts a signing key. Build it again without PERM_TRUSTED_KEY, then make the release.")
PRIVATE_KEY = re.compile(re.escape(sign.KEY_HEADER.encode()) + rb"\s+[0-9a-f]{64}")

# Prevent accidentally packaging a deploy tree that differs from tested source.
for name in ("index.html", "app.js", "styles.css", "sw.js", "manifest.webmanifest"):
    assert (ROOT / "install-site" / name).read_bytes() == (ROOT / "ui-pwa" / name).read_bytes(), name
assert (ROOT / "install-site" / "index.html").is_file()
assert "No phone-backup feature" in (ROOT / "README.md").read_text(encoding="utf-8")


def write_hash(path: Path) -> None:
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    Path(str(path) + ".sha256").write_text(f"{digest}  {path.name}\n", encoding="ascii")

# User-facing deploy bundle: index.html is at the ZIP root after extraction.
mobile = OUT / f"SE-OpenOS-Mobile-Install-Ready-{VERSION}.zip"
with ZipFile(mobile, "w", compression=ZIP_DEFLATED, compresslevel=9) as zf:
    for path in sorted((ROOT / "install-site").rglob("*")):
        if path.is_file():
            zf.write(path, path.relative_to(ROOT / "install-site").as_posix())
write_hash(mobile)

# Full reproducible engineering tree. Exclude Python cache noise and nested release archives.
engineering = OUT / f"SE-OpenOS-Engineering-Lab-{VERSION}.zip"
with ZipFile(engineering, "w", compression=ZIP_DEFLATED, compresslevel=9) as zf:
    for path in sorted(ROOT.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(ROOT)
        if any(part in {".git", "__pycache__", ".pytest_cache", ".mypy_cache", ".ruff_cache", "release-output", "keys", "lab-results"} for part in rel.parts):
            continue
        if rel.as_posix() == manifest.NAME:                     # from the release this tree came from; a new one is made below
            continue
        if path.suffix in {".pyc", ".pyo", ".o", ".stamp", ".img", ".key"}:     # .img, .key: the user's own disks and private keys
            continue
        if PRIVATE_KEY.search(path.read_bytes()):
            raise SystemExit(f"{rel} holds a private key. Move it out of the project, then make the release.")
        zf.write(path, Path(f"SE-OpenOS-Engineering-Lab-{VERSION}") / rel)
    # Only in the ZIP: a list left in the source tree would be wrong after the next kernel build.
    zf.writestr(f"SE-OpenOS-Engineering-Lab-{VERSION}/{manifest.NAME}", manifest.build(ROOT))
write_hash(engineering)

# The machine for the UTM app on iPhone, iPad and Mac.
phone = OUT / f"SE-OpenOS-{VERSION}.utm.zip"
make_utm.write(phone)
write_hash(phone)

# Verify the archives and the root-level install page.
for path in (mobile, engineering, phone):
    with ZipFile(path) as zf:
        bad = zf.testzip()
        assert bad is None, (path.name, bad)
with ZipFile(engineering) as zf:
    top = f"SE-OpenOS-Engineering-Lab-{VERSION}/"
    for name, digest in manifest.parse(zf.read(top + manifest.NAME).decode("utf-8"))["files"].items():
        assert hashlib.sha256(zf.read(top + name)).hexdigest() == digest, name
with ZipFile(mobile) as zf:
    names = set(zf.namelist())
    required = {"index.html", "app.js", "styles.css", "sw.js", "manifest.webmanifest", "_headers", "assets/icon-180.png"}
    assert required.issubset(names), required - names
    assert "install-site/index.html" not in names

print(f"Mobile bundle: {mobile} ({mobile.stat().st_size:,} bytes)")
print(f"Engineering bundle: {engineering} ({engineering.stat().st_size:,} bytes)")
print(f"UTM machine: {phone} ({phone.stat().st_size:,} bytes)")
print(f"Mobile SHA-256: {hashlib.sha256(mobile.read_bytes()).hexdigest()}")
print(f"Engineering SHA-256: {hashlib.sha256(engineering.read_bytes()).hexdigest()}")
print("ZIP integrity: PASS; deploy bundle root index.html: PASS; source/deploy parity: PASS")
