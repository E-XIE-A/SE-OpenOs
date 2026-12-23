"""The few things that differ between Windows and Linux."""
from __future__ import annotations
import ctypes
import os
import signal
import subprocess
import sys
from contextlib import suppress
from pathlib import Path

WINDOWS = sys.platform == "win32"
FAR = 0x7fff0000                            # past the end of the largest disk image, so the lock hides no data


def home() -> Path:
    """Disks, backups and logs live outside the program folder, so a new release does not lose them."""
    return Path(os.environ.get("SE_OPENOS_HOME") or Path.home() / "SE OpenOS")


def lock(file) -> None:
    """Lock an open file until it is closed. OSError when another program has it."""
    if WINDOWS:
        import msvcrt
        file.seek(FAR)
        try:
            msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
        finally:
            file.seek(0)
    else:
        import fcntl
        fcntl.lockf(file, fcntl.LOCK_EX | fcntl.LOCK_NB)        # also conflicts with QEMU's own locks


def in_use(path: Path) -> bool:
    """After open() was refused on Windows: is another program using the file? Python's open() does not say."""
    if not WINDOWS:
        return False
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.restype = ctypes.c_void_p
    kernel.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel.CreateFileW(str(path), 0xC0000000, 7, None, 3, 0, None)     # read and write, share everything, must exist
    if handle != ctypes.c_void_p(-1).value:
        kernel.CloseHandle(handle)
        return False
    return ctypes.get_last_error() == 32                                        # ERROR_SHARING_VIOLATION


# ---- no orphans: QEMU must end when this app ends, even if the app is killed ----
class _Basic(ctypes.Structure):
    _fields_ = [("process_time", ctypes.c_int64), ("job_time", ctypes.c_int64), ("flags", ctypes.c_uint32),
                ("min_set", ctypes.c_size_t), ("max_set", ctypes.c_size_t), ("processes", ctypes.c_uint32),
                ("affinity", ctypes.c_size_t), ("priority", ctypes.c_uint32), ("scheduling", ctypes.c_uint32)]


class _Extended(ctypes.Structure):
    _fields_ = [("basic", _Basic), ("io", ctypes.c_uint64 * 6), ("process_memory", ctypes.c_size_t),
                ("job_memory", ctypes.c_size_t), ("peak_process", ctypes.c_size_t), ("peak_job", ctypes.c_size_t)]


_job = None


def _windows_job():
    """A job object. Windows closes it when this app ends, however it ends, and that ends QEMU."""
    global _job
    if _job is None:
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.CreateJobObjectW.restype = ctypes.c_void_p
        kernel.CreateJobObjectW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p]
        kernel.SetInformationJobObject.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
        job = kernel.CreateJobObjectW(None, None)
        limits = _Extended()
        limits.basic.flags = 0x2000                              # KILL_ON_JOB_CLOSE
        if not job or not kernel.SetInformationJobObject(job, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
            raise ctypes.WinError(ctypes.get_last_error())
        _job = job
    return _job


def spawn(command: list, cwd: Path) -> subprocess.Popen:
    """Start a program that cannot outlive this one. On Linux, call this from the main thread."""
    pipes = dict(cwd=str(cwd), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if WINDOWS:
        job = _windows_job()
        process = subprocess.Popen(command, creationflags=subprocess.CREATE_NO_WINDOW, **pipes)
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.AssignProcessToJobObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        if not kernel.AssignProcessToJobObject(job, int(process._handle)) and process.poll() is None:
            error = ctypes.WinError(ctypes.get_last_error())
            process.kill()
            process.wait()
            raise error
        return process
    if not sys.platform.startswith("linux"):
        return subprocess.Popen(command, **pipes)
    libc, parent = ctypes.CDLL(None), os.getpid()

    def follow_parent():
        libc.prctl(1, signal.SIGKILL)                            # PR_SET_PDEATHSIG
        if os.getppid() != parent:
            os._exit(1)
    return subprocess.Popen(command, preexec_fn=follow_parent, **pipes)


def no_window() -> dict:
    return dict(creationflags=subprocess.CREATE_NO_WINDOW) if WINDOWS else {}


# ---- looks: nice to have, so a Windows that refuses is no reason to stop ----
def feel_at_home() -> None:
    """Before the first window: sharp text at every scaling, and an own place on the taskbar."""
    if WINDOWS:
        with suppress(Exception):
            ctypes.WinDLL("shcore").SetProcessDpiAwareness(1)       # otherwise Windows stretches the app into a blur
        with suppress(Exception):
            ctypes.WinDLL("shell32").SetCurrentProcessExplicitAppUserModelID(ctypes.c_wchar_p("SEOpenOS.App"))


def dark_title_bar(window) -> None:
    if WINDOWS:
        with suppress(Exception):
            window.winfo_id()               # makes sure that the window exists
            on = ctypes.c_int(1)
            handle = ctypes.c_void_p(int(window.wm_frame(), 16))
            ctypes.WinDLL("dwmapi").DwmSetWindowAttribute(handle, 20, ctypes.byref(on), 4)


def tell(text: str) -> None:
    """A message without tkinter, for when the window itself cannot open."""
    if WINDOWS and sys.stderr is None:
        ctypes.WinDLL("user32").MessageBoxW(None, text, "SE OpenOS", 0x10)
    elif sys.stderr:
        print(text, file=sys.stderr)


def open_folder(path: Path) -> None:
    if WINDOWS:
        os.startfile(path)
    else:
        subprocess.Popen(["xdg-open", str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
