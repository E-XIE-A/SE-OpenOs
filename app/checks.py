"""Is this PC ready, and are the SE OpenOS files whole? Reads and reports; installs nothing."""
from __future__ import annotations
import hashlib
import importlib.util
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

from app import disks, host

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import manifest  # noqa: E402

PYTHON_LINK = "https://www.python.org/downloads/windows/"
QEMU_LINK = "https://www.qemu.org/download/#windows"
MIN_PYTHON = (3, 10)
MIN_QEMU = (7, 1)                           # the first with the cortex-a76 processor the kernel is started on
NEED_MB, WANT_MB = 100, 500
OK, NOTE, FIX = "ok", "note", "fix"


@dataclass
class Check:
    title: str
    state: str                              # OK, NOTE (works, but worth knowing) or FIX (must be fixed first)
    detail: str
    help: str = ""
    link: str = ""


@dataclass
class Qemu:
    path: str
    version: tuple = ()
    error: str = ""

    @property
    def text(self) -> str:
        return ".".join(map(str, self.version))


# ---- this PC ----
def find_qemu() -> str | None:
    # Not shutil.which: on Windows it looks in the current folder first, and that can be a folder with downloads.
    for folder in os.get_exec_path():
        path = os.path.join(folder, "qemu-system-aarch64" + (".exe" if host.WINDOWS else ""))
        if os.path.isabs(path) and os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    places = [Path(base) / "qemu" for base in (os.environ.get("ProgramW6432"), os.environ.get("ProgramFiles")) if base]
    if host.WINDOWS:
        places += [Path(r"C:\msys64\ucrt64\bin"), Path(r"C:\msys64\mingw64\bin")]
    return next((str(p / "qemu-system-aarch64.exe") for p in places if (p / "qemu-system-aarch64.exe").is_file()), None)


def ask_qemu(path: str | None) -> Qemu | None:
    """None when there is no QEMU. `error` is set when it is there but does not work."""
    if not path:
        return None
    try:
        result = subprocess.run([path, "--version"], stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace",
                                timeout=30, **host.no_window())
    except subprocess.TimeoutExpired:
        return Qemu(path, error="it did not answer within 30 seconds")
    except OSError as error:
        return Qemu(path, error=error.strerror or str(error))
    match = re.search(r"version (\d+)\.(\d+)(?:\.(\d+))?", result.stdout)
    if result.returncode or not match:
        return Qemu(path, error="it did not say which version it is")
    return Qemu(path, tuple(int(n) for n in match.groups(default="0")))


def check_python(version=None) -> Check:
    version = tuple(version or sys.version_info[:3])
    text = "Python " + ".".join(map(str, version))
    if version[:2] < MIN_PYTHON:
        return Check("Python", FIX, f"{text} is too old.", "Install a newer Python (3.10 or later), then open this app again.", PYTHON_LINK)
    return Check("Python", OK, text)


def check_qemu(qemu: Qemu | None) -> Check:
    steps = "Open the official page, choose Windows, and run the newest 64-bit installer. Keep the folder it suggests. " \
            "Then come back and press Check again."
    if not qemu:
        return Check("QEMU", FIX, "QEMU is not installed. It is the free program that SE OpenOS runs inside.", steps, QEMU_LINK)
    if qemu.error:
        return Check("QEMU", FIX, f"QEMU is installed but does not work: {qemu.error}.", "Install it again. " + steps, QEMU_LINK)
    if qemu.version[:2] < MIN_QEMU:
        return Check("QEMU", FIX, f"QEMU {qemu.text} is too old. SE OpenOS needs {MIN_QEMU[0]}.{MIN_QEMU[1]} or later.", steps, QEMU_LINK)
    return Check("QEMU", OK, f"QEMU {qemu.text}, in {Path(qemu.path).parent}")


def check_space(home: Path) -> Check:
    try:
        home.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryFile(dir=home) as f:
            f.write(b"x")
            f.flush()
        free = shutil.disk_usage(home).free >> 20
    except OSError as error:
        return Check("Your folder", FIX, f"Nothing can be saved in {home}: {disks.explain(error)}",
                     "Free some space, or make the folder writable: right-click it, choose Properties and clear Read-only.")
    shown = f"{free / 1024:,.0f} GB" if free >= 10240 else f"{free:,} MB"
    if free < NEED_MB:
        return Check("Disk space", FIX, f"Only {shown} free. SE OpenOS needs {NEED_MB} MB.",
                     "Delete files you do not need, or open Windows Settings, System, Storage.")
    if free < WANT_MB:
        return Check("Disk space", NOTE, f"{shown} free. That is enough to run, but tight for backups.")
    return Check("Disk space", OK, f"{shown} free. Disks and backups are kept in {home}")


# ---- system files ----
AGAIN = "Do not start it. Get the SE OpenOS ZIP again, choose Extract All, and use the new folder. Your disks are kept."


def read_kernel(root: Path = ROOT) -> tuple[bytes, Check]:
    """The kernel and what is known about it. Start exactly these bytes, not the file read a second time."""
    path = root / manifest.KERNEL
    try:
        data = path.read_bytes()
    except OSError as error:
        return b"", Check("Kernel", FIX, f"kernel.elf cannot be read: {disks.explain(error)}", AGAIN)
    try:
        version = (root / "VERSION").read_text(encoding="utf-8").strip()
    except (OSError, UnicodeDecodeError):
        version = ""
    if data[:6] != b"\x7fELF\x02\x01" or len(data) < 64 or struct.unpack_from("<H", data, 18)[0] != 183:
        return data, Check("Kernel", FIX, "kernel.elf is damaged: it is not an ARM64 program.", AGAIN)
    try:
        listed = manifest.parse((root / manifest.NAME).read_text(encoding="utf-8"))["files"][manifest.KERNEL]
    except FileNotFoundError:
        if f"Build: alpha-{version}\n".encode() not in data:
            return data, Check("Kernel", FIX, f"kernel.elf was not built as version {version or 'unknown'}.", AGAIN)
        return data, Check("Kernel", NOTE, f"Version {version}. This copy has no checksum list, so damage cannot be ruled out.",
                           "That is normal for a copy of the source code. A release ZIP includes the list.")
    except (OSError, UnicodeDecodeError, manifest.ManifestError) as error:
        return data, Check("Kernel", FIX, f"The kernel cannot be checked: {error}.", AGAIN)
    if hashlib.sha256(data).hexdigest() != listed:
        return data, Check("Kernel", FIX, "kernel.elf is damaged: its checksum is not the one in the release.", AGAIN)
    return data, Check("Kernel", OK, f"Checksum matches the release ({listed[:12]}…)")


def check_app_files(root: Path = ROOT) -> Check | None:
    """The other files in the checksum list. None when there is no list; read_kernel says so already."""
    try:
        files = manifest.parse((root / manifest.NAME).read_text(encoding="utf-8"))["files"]
    except (OSError, UnicodeDecodeError, manifest.ManifestError):
        return None
    bad = []
    for name, digest in files.items():
        try:
            if name != manifest.KERNEL and hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
                bad.append(name)
        except OSError:
            bad.append(name)
    if bad:
        return Check("App files", FIX, f"Changed or missing: {', '.join(bad[:4])}{' and more' if len(bad) > 4 else ''}", AGAIN)
    return Check("App files", OK, f"{len(files) - 1} files match the release")


def check_versions(root: Path = ROOT) -> Check:
    try:
        spec = importlib.util.spec_from_file_location("se_openos_version", root / "tools" / "version.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        problems = module.problems()
        version = module.current()
    except (OSError, ValueError, SyntaxError) as error:
        return Check("Version labels", FIX, f"The version cannot be read: {error}", AGAIN)
    if problems:
        return Check("Version labels", NOTE, f"{len(problems)} do not agree. {problems[0]}", "Files from two versions may be mixed. "
                     "If something does not work, get the ZIP again.")
    return Check("Version labels", OK, f"Every label says {version}")


def check_disks(store: disks.Disks) -> list[Check]:
    found = []
    try:
        names = [d.name for d in store.disks()]
    except disks.DiskError as error:
        return [Check("Disks", FIX, str(error))]
    for name in names:
        title = f"Disk {name}"
        try:
            health = store.check(name)
        except disks.DiskBusy:
            found.append(Check(title, NOTE, "In use, so it was not checked. Shut down SE OpenOS first."))
        except disks.DiskError as error:
            found.append(Check(title, NOTE, str(error), "Open Disks and restore a backup, or start with another disk."))
        else:
            if health.problems:
                found.append(Check(title, NOTE, f"Damaged: {health.problems[0]}", "Open Disks and restore a backup, or start with another disk."))
            else:
                found.append(Check(title, OK, f"Healthy. {health.summary}"))
    if strange := store.misnamed():
        found.append(Check("Disks folder", NOTE, f"{strange[0]} has a name that QEMU may not be able to open, so it is not in the list.",
                           "On the Disks page, press Add file and give it a plain name."))
    return found or [Check("Disks", OK, "None yet. One is made when you start SE OpenOS.")]
