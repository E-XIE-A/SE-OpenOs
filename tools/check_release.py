#!/usr/bin/env python3
"""Check the files of a finished release, the way somebody who downloads them would have to trust them.

  python3 tools/check_release.py FOLDER            checksums, contents, labels, papers
  python3 tools/check_release.py FOLDER --build    also builds the kernel from the ZIP and compares every byte
  python3 tools/check_release.py FOLDER --boot     also starts the kernel from the ZIP in QEMU

FOLDER holds the three ZIP files that release-build.py makes, each with its .sha256 file.
It checks that a release is complete and undamaged. It cannot tell who made it: the files are not signed.
Without --build and --boot nothing from the ZIP is started. These two run its Makefile and its test
program, so use them only for a release that you trust.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import re
import stat
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath
from zipfile import BadZipFile, ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import manifest  # noqa: E402
import sign  # noqa: E402
import version as labels  # noqa: E402

BUILT = ("kernel/kernel.elf", "kernel/bin", "kernel/apps", "kernel/addons")
BOOTS = ("selftest-512M", "whole-system")
UNWANTED = re.compile(r"(^|/)(\.git|__pycache__|\.pytest_cache|keys)(/|$)|\.(pyc|pyo|o|stamp|img|key)$")
PRIVATE_KEY = re.compile(re.escape(sign.KEY_HEADER.encode()) + rb"\s+[0-9a-f]{64}")
MOST = 400 * 1024 * 1024                    # unpacked; far more than any release
ENTRIES = 20_000                            # files in one ZIP


def papers(version: str) -> list[str]:
    """What the project plan asks of every release."""
    return ["VERSION", "README.md", "LICENSE", "kernel/README.md", "kernel/Makefile", "kernel/kernel.elf", f"RELEASE-NOTES-ALPHA-{version}.md", f"SECURITY-REVIEW-ALPHA-{version}.md",
            f"TEST-RESULTS/ALPHA-{version}/pytest.txt", f"TEST-RESULTS/ALPHA-{version}/kernel/summary.json"]


def checksum(path: Path) -> list[str]:
    note = Path(str(path) + ".sha256")
    if not note.is_file():
        return [f"{path.name}: its .sha256 file is missing"]
    words = note.read_text(encoding="ascii", errors="replace").split()
    if len(words) != 2 or words[1] != path.name:
        return [f"{note.name}: does not name {path.name}"]
    return [] if hashlib.sha256(path.read_bytes()).hexdigest() == words[0] else [f"{path.name}: the checksum is wrong"]


def contents(zf: ZipFile, name: str, top: str = "") -> list[str]:
    """Is it safe to unpack, whole, and free of things that do not belong there?"""
    problems = []
    if sum(entry.file_size for entry in zf.infolist()) > MOST:
        return [f"{name}: far too large when unpacked"]
    if len(zf.infolist()) > ENTRIES:
        return [f"{name}: too many files"]
    # As Windows sees them: no difference between capitals and small letters, and no dots or spaces at the end.
    names = ["/".join(part.rstrip(". ") for part in entry.filename.lower().split("/")) for entry in zf.infolist()]
    if len(set(names)) != len(names):
        problems.append(f"{name}: a file is in it twice")
    for entry in zf.infolist():
        path = entry.filename
        if path.startswith(("/", "\\")) or "\\" in path or ":" in path or ".." in PurePosixPath(path).parts or not path.startswith(top):
            problems.append(f"{name}: {path!r} would be unpacked outside its folder")
        elif stat.S_ISLNK(entry.external_attr >> 16):
            problems.append(f"{name}: {path} is a link")
        elif UNWANTED.search(path) and path != "SE-OpenOS.utm/Data/disk.img":       # the empty disk of the machine for UTM
            problems.append(f"{name}: {path} does not belong in a release")
    if problems:
        return problems
    try:
        bad = zf.testzip()
    except Exception as error:              # damaged, encrypted, or packed in a way that Python does not know
        return [f"{name}: damaged ({error})"]
    return [f"{name}: {bad} is damaged"] if bad else []


def engineering(root: Path, version: str) -> list[str]:
    problems = [f"missing: {name}" for name in papers(version) if not (root / name).is_file()]
    if problems:
        return problems
    if (root / "VERSION").read_text(encoding="utf-8").strip() != version:
        problems.append("VERSION: not the version in the file name")
    for name in papers(version)[6:8]:
        if "@@" in (root / name).read_text(encoding="utf-8"):
            problems.append(f"{name}: not finished, it still has a gap to fill in")
    summary = json.loads((root / papers(version)[9]).read_text(encoding="utf-8"))
    failed = [s["name"] for s in summary["results"] if not s["passed"]]
    if failed or not summary["results"] or summary["version"] != version:
        problems.append(f"the stored kernel tests are not a pass of this version: {failed or 'empty or old'}")
    last = (root / papers(version)[8]).read_text(encoding="utf-8").strip().splitlines()[-1:]
    if not last or not re.search(r"\d+ passed", last[0]) or re.search(r"failed|error", last[0]):
        problems.append("the stored Python tests are not a pass")
    if b"trusted key: []" not in (root / "kernel/kernel.elf").read_bytes():
        problems.append("the kernel does not say that it trusts no signing key")
    try:
        listed = manifest.parse((root / manifest.NAME).read_text(encoding="utf-8"))
        problems += [f"{name}: not as the checksum list says" for name, digest in listed["files"].items()
                     if not (root / name).is_file() or hashlib.sha256((root / name).read_bytes()).hexdigest() != digest]
        if listed["version"] != version:
            problems.append("the checksum list is for another version")
    except (manifest.ManifestError, OSError) as error:
        problems.append(f"{manifest.NAME}: {error}")
    problems += [f"{path.relative_to(root)}: holds a private key" for path in root.rglob("*") if path.is_file() and PRIVATE_KEY.search(path.read_bytes())]
    ours, labels.ROOT = labels.ROOT, root   # our own check reads its files; nothing from the ZIP is started
    try:
        wrong = labels.problems()
    except (OSError, ValueError) as error:
        wrong = [str(error)]
    finally:
        labels.ROOT = ours
    return problems + (["the version labels do not agree: " + "; ".join(wrong)] if wrong else [])


def tree(root: Path, name: str) -> dict[str, bytes]:
    path = root / name
    files = [path] if path.is_file() else [p for p in path.rglob("*") if p.is_file()]
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in files}


def build(root: Path) -> list[str]:
    before = {name: data for part in BUILT for name, data in tree(root, part).items()}
    made = subprocess.run(["make", "-s", "-C", str(root / "kernel"), "clean", "all"], capture_output=True, text=True)
    if made.returncode:
        return ["the kernel does not build: " + made.stderr[-300:]]
    after = {name: data for part in BUILT for name, data in tree(root, part).items()}
    return [f"{name}: different when built again" for name in sorted(before.keys() | after.keys()) if before.get(name) != after.get(name)]


def boot(root: Path) -> list[str]:
    problems = []
    with tempfile.TemporaryDirectory() as out:
        for name in BOOTS:
            done = subprocess.run([sys.executable, str(root / "tests/run_kernel_qemu.py"), "--only", name, "--output", out], capture_output=True, text=True)
            if done.returncode:
                problems.append(f"{name}: " + "; ".join(done.stdout.splitlines()[:3]))
    return problems


def check(folder: Path, with_build=False, with_boot=False):
    """Yields (what was looked at, its problems)."""
    found = sorted(folder.glob("SE-OpenOS-Engineering-Lab-*.zip"))
    if len(found) != 1:
        yield "the files", [f"{len(found)} Engineering Lab ZIPs in {folder}, expected one"]
        return
    lab = found[0]
    version = lab.stem.removeprefix("SE-OpenOS-Engineering-Lab-")
    mobile, phone = folder / f"SE-OpenOS-Mobile-Install-Ready-{version}.zip", folder / f"SE-OpenOS-{version}.utm.zip"
    wrong = [f"{path.name}: missing" for path in (mobile, phone) if not path.is_file()]
    wrong = wrong or [f"{path.name}: far too large" for path in (lab, mobile, phone) if path.stat().st_size > MOST]
    yield "the files", wrong
    if wrong:
        return
    yield "checksums", [p for path in (lab, mobile, phone) for p in checksum(path)]
    top = f"SE-OpenOS-Engineering-Lab-{version}/"
    problems = []
    for path, inside in ((lab, top), (mobile, ""), (phone, "")):
        try:
            with ZipFile(path) as zf:
                problems += contents(zf, path.name, inside)
        except BadZipFile as error:
            problems.append(f"{path.name}: {error}")
    yield "contents of the ZIPs", problems
    if problems:
        return                              # do not unpack it
    with tempfile.TemporaryDirectory() as scratch:
        with ZipFile(lab) as zf:
            zf.extractall(scratch)
        root = Path(scratch) / top
        try:
            wrong = engineering(root, version)
        except (ValueError, KeyError, TypeError, AttributeError, OSError, RecursionError) as error:
            wrong = [f"cannot be read: {type(error).__name__}: {error}"]
        yield "papers, labels, stored results and keys", wrong
        if any(p.startswith("missing: ") for p in wrong):
            return
        with ZipFile(mobile) as zf:
            page = {n: zf.read(n) for n in zf.namelist()}
        source = {name.removeprefix("install-site/"): data for name, data in tree(root, "install-site").items()}
        yield "the web demo is the one in the project", [] if page == source and "index.html" in page else ["its files differ"]
        with ZipFile(phone) as zf:
            kernels = [zf.read(n) for n in zf.namelist() if n.endswith("Data/kernel.elf")]
        yield "the machine for UTM has the same kernel", [] if kernels == [(root / "kernel/kernel.elf").read_bytes()] else ["its kernel differs"]
        if with_boot:                       # before the build, so that it is the kernel from the ZIP
            yield "the kernel starts and passes: " + ", ".join(BOOTS), boot(root)
        if with_build:
            yield "building it again gives the same bytes", build(root)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--build", action="store_true")
    parser.add_argument("--boot", action="store_true")
    args = parser.parse_args()
    good = True
    for what, problems in check(args.folder, args.build, args.boot):
        good = good and not problems
        print("PASS:" if not problems else "FAIL:", what)
        for problem in problems[:20]:
            print("     ", problem)
    left = [what for what, done in (("not built again", args.build), ("not started", args.boot)) if not done]
    print("RELEASE:", "PASS" if good else "FAIL", *([f"({', '.join(left)})"] if left else []))
    return not good


if __name__ == "__main__":
    raise SystemExit(main())
