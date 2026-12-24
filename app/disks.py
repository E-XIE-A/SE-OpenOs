"""The user's virtual disks and their backups.

Every write goes to a .partial file first and appears under its real name only when it is complete,
so a crash or a full disk leaves the old file as it was. Nothing is replaced unless the caller says so.
"""
from __future__ import annotations
import errno
import hashlib
import os
import re
import shutil
import sys
import time
import unicodedata
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from app import host

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import new_disk  # noqa: E402
import sefs  # noqa: E402

CHUNK = 1 << 20
SIZES_MB = (16, 32, 64)                     # every change writes the whole disk, so small is quick
MAX_DISK = 1024 << 20
PARTIAL = ".partial"
RESERVED = {"con", "prn", "aux", "nul", *(f"{p}{n}" for p in ("com", "lpt") for n in range(1, 10))}


class DiskError(Exception):
    """The message is a full sentence for the user."""


class DiskBusy(DiskError):
    pass


class DiskExists(DiskError):
    """Ask the user, then call again with overwrite=True."""


class DiskDamaged(DiskError):
    pass


class NotRefreshed(DiskError):
    """The disk is whole and can be used, but it keeps the programs it had."""


@dataclass
class Disk:
    name: str
    path: Path
    size: int
    modified: float


@dataclass
class Health:
    problems: list
    notes: list
    files: int
    used: int
    size: int

    @property
    def summary(self) -> str:
        return f"{self.files} file{'' if self.files == 1 else 's'}, {size_text(self.used)} of {size_text(self.size)} used"


def size_text(size: int) -> str:
    for unit, step in (("GB", 1 << 30), ("MB", 1 << 20), ("KB", 1 << 10)):
        if size >= step:
            return f"{size / step:.1f}".removesuffix(".0") + f" {unit}"
    return f"{size} bytes"


def explain(error: OSError) -> str:
    code, windows = error.errno, getattr(error, "winerror", None)
    if windows in (112, 39) or code in (errno.ENOSPC, errno.EDQUOT, errno.EFBIG):
        return "the drive is full. Free some space and try again."
    if windows == 32:
        return "another program is using it. Close that program and try again."
    if code == errno.EROFS or windows == 19:
        return "the folder is read-only."
    if code in (errno.EACCES, errno.EPERM):
        return "Windows does not allow it. The file or folder is read-only or protected." if host.WINDOWS \
            else "permission denied. The file or folder is read-only or protected."
    if code == errno.ENOENT:
        return "it is not there. It may have been moved or deleted."
    return f"{error.strerror or error}."


@contextmanager
def _plain_errors(what: str):
    try:
        yield
    except OSError as error:
        raise DiskError(f"{what}: {explain(error)}") from error


def check_name(name: str) -> str:
    """Disk names are plain characters: QEMU on Windows cannot open every other name."""
    name = name.strip()
    if not re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9 _()-]{0,38}[A-Za-z0-9_()-])?", name) or name.lower() in RESERVED:
        raise DiskError("Use 1 to 40 letters a-z, digits, spaces, - or _ for a disk name, and start with a letter or digit.")
    return name


def suggest_name(filename: str) -> str:
    """A name SE OpenOS accepts that is close to the Windows one."""
    plain = unicodedata.normalize("NFKD", filename)
    plain = "".join(c if 33 <= ord(c) < 127 and c != "/" else "_" for c in plain if not unicodedata.combining(c))
    stem, dot, end = plain.rpartition(".")
    if stem and len(end) < 10:
        plain = stem[:sefs.NAME_MAX - len(end) - 1] + dot + end
    plain = plain[:sefs.NAME_MAX]
    return plain if sefs.name_ok(plain.encode()) else "file"


def windows_name(name: str) -> str:
    """A file name from a disk is not trusted: it could be NUL or hold a colon."""
    safe = re.sub(r'[<>:"/\\|?*\x00-\x1f]', "_", name).rstrip(". ") or "file"
    return "_" + safe if safe.split(".")[0].strip().lower() in RESERVED else safe


@contextmanager
def hold(path: Path):
    """Open a disk and keep QEMU and other copies of this app away from it."""
    try:
        file = open(path, "r+b")
    except OSError as error:
        if host.in_use(path):               # QEMU on Windows shares its disk for reading only
            raise DiskBusy(f"{path.stem} is in use. Shut down SE OpenOS first.") from error
        raise DiskError(f"{path.stem} cannot be opened: {explain(error)}") from error
    with file:
        try:
            host.lock(file)
        except OSError as error:
            raise DiskBusy(f"{path.stem} is in use. Shut down SE OpenOS first.") from error
        yield file


def _load(file, name: str) -> bytearray:
    """A whole disk image. The size is checked first, because the file can be anything."""
    size = os.fstat(file.fileno()).st_size
    if size > MAX_DISK:
        raise DiskError(f"{name} is not a SE OpenOS disk: it is too large.")
    data, at = bytearray(size), 0
    with _plain_errors(f"{name} cannot be read"), memoryview(data) as view:
        file.seek(0)
        while at < size and (n := file.readinto(view[at:at + CHUNK])):
            at += n
    if at < size:
        raise DiskError(f"{name} cannot be read: the file ended too early.")
    return data


def _read(file, size: int):
    file.seek(0)
    while size and (chunk := file.read(min(CHUNK, size))):
        size -= len(chunk)
        yield chunk


def digest_of(path: Path) -> str:
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest() if hasattr(hashlib, "file_digest") \
            else hashlib.sha256(f.read()).hexdigest()


def _publish(temp: Path, target: Path, overwrite: bool, held) -> None:
    if overwrite:
        if held and host.WINDOWS:
            held.close()                    # Windows cannot replace an open file. If QEMU opens it now, the replace fails.
        for attempt in range(10):
            try:
                os.replace(temp, target)
                break
            except PermissionError as error:                    # a virus scanner may hold a new file for a moment
                if not host.WINDOWS or attempt == 9:
                    if getattr(error, "winerror", None) in (5, 32) and held:
                        raise DiskBusy(f"{target.stem} is in use. Nothing was changed.") from error
                    raise
                time.sleep(0.1)
    elif host.WINDOWS:
        os.rename(temp, target)             # fails when the target exists
    else:
        try:
            os.link(temp, target)           # the same promise on Linux, where rename would replace it
        except FileExistsError:
            raise
        except OSError:                     # a file system without links
            if target.exists():
                raise FileExistsError(errno.EEXIST, "File exists", str(target)) from None
            os.rename(temp, target)
    if not host.WINDOWS:
        folder = os.open(target.parent, os.O_RDONLY)
        try:
            os.fsync(folder)
        finally:
            os.close(folder)


def write_file(target: Path, chunks, size: int, overwrite=False, held=None) -> str:
    """Write a whole file or nothing, read it back, and return its SHA-256."""
    temp = target.with_name(f"{target.name}.{os.getpid()}{PARTIAL}")
    with _plain_errors(f"{target.name} was not saved"):
        if target.exists() and not overwrite:
            raise DiskExists(f"{target.name} already exists.")
        target.parent.mkdir(parents=True, exist_ok=True)
        free = shutil.disk_usage(target.parent).free
        if free < size + CHUNK:
            raise DiskError(f"{target.name} was not saved: it needs {size_text(size)} and only {size_text(free)} is free on this drive.")
        digest, written = hashlib.sha256(), 0
        try:
            with open(temp, "wb") as out:
                for chunk in chunks:
                    out.write(chunk)
                    digest.update(chunk)
                    written += len(chunk)
                out.flush()
                os.fsync(out.fileno())
            if written != size or digest_of(temp) != digest.hexdigest():
                raise DiskError(f"{target.name} was not saved: the drive did not store it correctly.")
            try:
                _publish(temp, target, overwrite, held)
            except FileExistsError:
                raise DiskExists(f"{target.name} already exists.") from None
        finally:
            try:
                temp.unlink(missing_ok=True)
            except OSError:
                pass                        # clean_up() removes it later
    return digest.hexdigest()


class Disks:
    def __init__(self, home: Path):
        self.home, self.folder, self.saved = home, home / "disks", home / "backups"

    # ---- lists ----
    def _list(self, folder: Path) -> list[Disk]:
        found = []
        with _plain_errors(f"{folder} cannot be read"):
            if folder.is_dir():
                for path in folder.glob("*.img"):
                    if path.is_file():
                        info = path.stat()
                        found.append(Disk(path.stem, path, info.st_size, info.st_mtime))
        return found

    def disks(self) -> list[Disk]:
        return sorted((d for d in self._list(self.folder) if self._usable(d.name)), key=lambda d: d.name.lower())

    @staticmethod
    def _usable(name: str) -> bool:
        try:
            return check_name(name) == name
        except DiskError:
            return False

    def misnamed(self) -> list[str]:
        """Files somebody put in the disks folder under a name this app does not offer."""
        return sorted(d.path.name for d in self._list(self.folder) if not self._usable(d.name))

    def backups(self) -> list[Disk]:
        return sorted(self._list(self.saved), key=lambda d: (d.modified, d.name), reverse=True)

    def path(self, name: str) -> Path:
        return self.folder / f"{check_name(name)}.img"

    def clean_up(self) -> int:
        """Remove what an interrupted write left behind. Call only while no other copy of the app runs."""
        count = 0
        for folder in (self.folder, self.saved, self.home / "run"):
            for path in folder.glob(f"*.[0-9]*{PARTIAL}"):       # only names that write_file makes
                try:
                    path.unlink()
                    count += 1
                except OSError:
                    pass
        return count

    # ---- images ----
    @staticmethod
    def _parse(data: bytearray, name: str) -> sefs.Image:
        try:
            return sefs.Image(data)
        except Exception as error:          # any bytes at all may be in this file
            raise DiskError(f"{name} cannot be used: {error}.") from error

    @contextmanager
    def _open(self, name: str):
        """(open file, image)"""
        path = self.path(name)
        with hold(path) as file:
            image = self._parse(_load(file, name), name)
            try:
                yield file, image
            except (DiskError, OSError):
                raise
            except sefs.SefsError as error:
                raise DiskError(f"{str(error)[:1].upper()}{str(error)[1:]}.") from error
            except Exception as error:      # damage that sefs.py does not name
                raise DiskError(f"{name} is damaged and cannot be read.") from error

    @staticmethod
    def _health(image: sefs.Image) -> Health:
        problems, notes = image.check()
        files = sum(1 for i in range(sefs.ROOT, image.inode_count) if (node := _inode(image, i)) and node[0] == sefs.FILE)
        used = sum(image.used(b) for b in range(image.blocks)) * sefs.BLOCK
        return Health(problems, notes, files, used, image.blocks * sefs.BLOCK)

    def check(self, name: str) -> Health:
        with self._open(name) as (_, image):
            return self._health(image)

    def refresh(self, name: str) -> list[str]:
        return refresh(self.path(name))

    def busy(self, name: str) -> bool:
        try:
            with hold(self.path(name)):
                return False
        except DiskBusy:
            return True

    def create(self, name: str, size_mb: int) -> Path:
        target = self.path(name)
        if size_mb not in SIZES_MB:
            raise DiskError(f"Choose one of these sizes: {', '.join(map(str, SIZES_MB))} MB.")
        try:
            data = new_disk.image(size_mb).data
        except new_disk.NotBuilt as error:
            raise DiskError(str(error)) from error
        write_file(target, (memoryview(data)[i:i + CHUNK] for i in range(0, len(data), CHUNK)), len(data))
        return target

    def add(self, source: Path, name: str, overwrite=False) -> Path:
        """Copy a disk file from anywhere into the disks folder."""
        target = self.path(name)
        if source.resolve() == target.resolve():
            raise DiskError("That disk is already in the list.")
        with hold(source) as file:
            self._must_be_healthy(self._parse(_load(file, source.name), source.name), source.name)
            size = os.fstat(file.fileno()).st_size
            self._replace(name, _read(file, size), size, overwrite)
        return target

    @staticmethod
    def _must_be_healthy(image: sefs.Image, name: str) -> None:
        try:
            problems = image.check()[0]
        except Exception:
            problems = ["it cannot be read"]
        if problems:
            raise DiskDamaged(f"{name} is damaged ({problems[0]}). Nothing was changed.")

    def _replace(self, name: str, chunks, size: int, overwrite: bool) -> str:
        target = self.path(name)
        if not target.exists():
            return write_file(target, chunks, size)
        if not overwrite:
            raise DiskExists(f"{name} already exists.")
        with hold(target) as held:
            return write_file(target, chunks, size, overwrite=True, held=held)

    # ---- backups ----
    def backup(self, name: str, label: str = "") -> Path:
        stamp = time.strftime("%Y-%m-%d %H.%M.%S")
        with hold(self.path(name)) as file:
            size = os.fstat(file.fileno()).st_size
            for extra in ["", *(f" ({n})" for n in range(2, 100))]:
                target = self.saved / f"{name} {label}{stamp}{extra}.img"
                try:
                    digest = write_file(target, _read(file, size), size)
                    break
                except DiskExists:
                    continue
            else:
                raise DiskError("Too many backups were made in one second.")
        note = target.with_name(target.name + ".sha256")
        try:
            write_file(note, [f"{digest}  {target.name}\n".encode()], len(digest) + len(target.name) + 3, overwrite=True)
        except DiskError:
            pass                            # the backup itself is complete; restore then checks its structure only
        return target

    def restore(self, backup: Path, name: str, overwrite=False) -> Path | None:
        """Put a backup back. An existing disk is backed up first; returns that backup."""
        target, kept = self.path(name), None
        if target.exists() and not overwrite:
            raise DiskExists(f"{name} already exists.")
        with hold(backup) as file:
            note = backup.with_name(backup.name + ".sha256")
            try:
                expected = note.read_text(encoding="utf-8").split()[0]
            except (OSError, UnicodeDecodeError, IndexError):
                expected = None
            data = _load(file, "That backup")
            if expected and hashlib.sha256(data).hexdigest() != expected:
                raise DiskError("That backup is damaged: its checksum has changed. Nothing was restored.")
            self._must_be_healthy(self._parse(bytearray(data), "That backup"), "That backup")
            if target.exists():
                kept = self.backup(name, "before restore ")
            self._replace(name, [data], len(data), overwrite)
        return kept

    # ---- files inside a disk ----
    def files(self, name: str, folder: str = "/") -> list[tuple[str, bool, int]]:
        """(name, is a folder, size), folders first."""
        with self._open(name) as (_, image):
            listing = [(n, kind == sefs.DIRECTORY, size) for n, kind, size in image.listing(folder)]
        return sorted(listing, key=lambda e: (not e[1], e[0].lower()))

    def copy_in(self, name: str, source: Path, target: str, overwrite=False) -> None:
        with _plain_errors(f"{source.name} cannot be read"):
            if source.stat().st_size > sefs.MAX_SIZE:
                raise DiskError(f"{source.name} is too large. A file in SE OpenOS can hold {size_text(sefs.MAX_SIZE)}.")
            content = source.read_bytes()
        with self._open(name) as (file, image):
            self._must_be_healthy(image, name)
            *_, old = image.lookup(target)
            if old and not overwrite:
                raise DiskExists(f"{target} already exists on {name}.")
            image.write(target, content)
            self._must_be_healthy(image, name)
            write_file(self.path(name), [image.data], len(image.data), overwrite=True, held=file)

    def copy_out(self, name: str, source: str, target: Path, overwrite=False) -> None:
        if target.resolve().parent in (self.folder.resolve(), self.saved.resolve()):
            raise DiskError("Choose another folder. This one is for disks and backups only.")
        with self._open(name) as (_, image):
            content = image.read(source)
        write_file(target, [content], len(content), overwrite=overwrite)


def change(path: Path, edit):
    """Let edit(image) change a disk, all or nothing. It returns something true if there is anything to save.

    A whole new image is written, so an interruption at any moment leaves the old one or the new one.
    A damaged disk, or one that is in use, is not touched."""
    name = path.stem
    with hold(path) as file:
        image = Disks._parse(_load(file, name), name)
        Disks._must_be_healthy(image, name)
        result = edit(image)
        if result:
            Disks._must_be_healthy(image, name)
            write_file(path, [image.data], len(image.data), overwrite=True, held=file)
    return result


def refresh(path: Path) -> list[str]:
    """Give a disk the programs of this version. Returns the paths that were replaced.

    SE OpenOS runs the programs in /bin and /apps only if they come from the same build as its kernel, so
    call this before every start. Every other file on the disk stays as it is. A whole new image is written,
    and only if something is different, so an interruption at any moment leaves the old one or the new one.
    A damaged disk, or one that is in use, is not touched."""
    name = path.stem
    with hold(path) as file:
        image = Disks._parse(_load(file, name), name)
        Disks._must_be_healthy(image, name)
        try:
            changed = new_disk.refresh(image)
            if changed:
                Disks._must_be_healthy(image, name)
                write_file(path, [image.data], len(image.data), overwrite=True, held=file)
        except DiskBusy:
            raise
        except (new_disk.NotBuilt, sefs.SefsError, DiskError) as error:
            raise NotRefreshed(f"The programs on {name} are from another version of SE OpenOS and could not be replaced, "
                               f"so they will not start. The reason: {error}") from error
    return changed


def _inode(image: sefs.Image, number: int):
    try:
        return image.inode(number)
    except sefs.SefsError:
        return None
