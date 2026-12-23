#!/usr/bin/env python3
"""Keep every version label equal to the VERSION file.

  python tools/version.py          check (exit 1 on any mismatch)
  python tools/version.py --write  update every label from VERSION
"""
from __future__ import annotations
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NUM = r"\d+\.\d+"
A = rf"(Alpha )({NUM})"
# (file, pattern with the version in group 2, expected number of matches)
LABELS = [
    ("README.md", rf"(\A# SE OpenOS Engineering Lab )({NUM})", 1),
    ("virtual-device-lab/README.md", rf"(\A# SE OpenOS Virtual Device Lab — Alpha )({NUM})", 1),
    ("virtual-device-lab/core.js", rf"(VERSION=\")({NUM})(?=\.0-virtual)", 1),
    ("kernel/README.md", rf"(\A# Generic AArch64 kernel \(Alpha )({NUM})", 1),
    ("native-ios/Sources/SEOpenOS/SEOpenOSRootView.swift", A, 3),
    ("safety-lab.html", rf"(Lab )({NUM})", 3),
    ("simulator.py", rf"(Engineering Lab )({NUM})", 1),
    ("windows/Run-Release-Validation.bat", A, 1),
] + [entry for site in ("ui-pwa", "install-site") for entry in (
    (f"{site}/index.html", A, 1),
    (f"{site}/app.js", A, 3),
    (f"{site}/sw.js", rf"(se-openos-alpha)({NUM})(?=-static-v1)", 1),
    (f"{site}/BUILD-STATUS.txt", A, 1),
    (f"{site}/README.md", A, 1),
    (f"{site}/INSTALL-ON-IPHONE.md", A, 1),
)]


def current() -> str:
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    if not re.fullmatch(NUM, version):
        raise ValueError(f"VERSION must look like 1.5, got {version!r}")
    return version


def problems() -> list[str]:
    version, found = current(), []
    for rel, pattern, count in LABELS:
        hits = [m.group(2) for m in re.finditer(pattern, (ROOT / rel).read_text(encoding="utf-8"))]
        if len(hits) != count:
            found.append(f"{rel}: expected {count} version labels, found {len(hits)}")
        found += [f"{rel}: says {hit}, VERSION is {version}" for hit in hits if hit != version]
    elf = ROOT / "kernel" / "kernel.elf"
    if elf.exists() and f"Build: alpha-{version}\n".encode() not in elf.read_bytes():
        found.append(f"kernel/kernel.elf: not built as {version}; run make in kernel/")
    return found


def write() -> None:
    version = current()
    for rel, pattern, _ in LABELS:
        path = ROOT / rel
        raw = path.read_bytes().decode("utf-8")
        path.write_bytes(re.sub(pattern, lambda m: m.group(1) + version, raw).encode("utf-8"))


if __name__ == "__main__":
    if "--write" in sys.argv[1:]:
        write()
    issues = problems()
    print("\n".join(issues) or f"PASS: every version label says {current()}")
    raise SystemExit(bool(issues))
