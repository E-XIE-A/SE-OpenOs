#!/usr/bin/env python3
"""Double-click test for the Windows launchers. Runs the real .bat files on real Windows.

Types into each one the way a person would, then checks what it printed and its screenshot.
"""
from __future__ import annotations
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from screen_qemu import type_into  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "TEST-RESULTS" / "WINDOWS"


class Launcher:
    def __init__(self, name: str) -> None:
        self.name, self.text = name, ""
        self.process = subprocess.Popen(["cmd", "/c", str(ROOT / "windows" / name)], cwd="C:\\",
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        while chunk := self.process.stdout.read1(4096):
            self.text += chunk.decode("utf-8", "replace").replace("\r", "")

    def wait_for(self, words: str, seconds: float, start: int = 0) -> None:
        end = time.monotonic() + seconds
        while words not in self.text[start:]:
            if time.monotonic() > end:
                raise AssertionError(f"{self.name}: never printed {words!r}. Output:\n{self.text[-3000:]}")
            time.sleep(0.2)

    def type(self, line: str, expect: str, seconds: float = 30) -> None:
        start = len(self.text)
        type_into(self.process.stdin, line.encode() + b"\r")
        self.wait_for(expect, seconds, start)

    def close(self) -> None:
        self.wait_for("Press any key", 60)
        self.process.stdin.write(b"\r\n")
        self.process.stdin.close()
        self.process.wait(30)
        (OUT / f"{self.name}.txt").write_text(self.text, encoding="utf-8")
        print("PASS:", self.name, flush=True)

    def stop(self) -> None:
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(self.process.pid)], capture_output=True)


def session(name: str, picture: bool) -> None:
    run = Launcher(name)
    try:
        run.wait_for("openos> ", 90)
        run.type("version", "generic QEMU kernel")
        run.type("write /windows.txt saved on windows", "openos> ")
        run.type("run hello Windows", "argument: Windows")
        run.wait_for("status 0", 20)
        if picture:
            from PIL import ImageGrab
            time.sleep(3)
            shot = ImageGrab.grab()
            shot.save(OUT / "desktop-on-windows.png")
            colours = shot.convert("RGB").getcolors(1 << 24)
            print(f"screenshot {shot.size}, {len(colours)} colours", flush=True)
        run.type("off", "Shutting down")
        run.close()
    finally:
        run.stop()


def main() -> int:
    if sys.platform != "win32":
        print("This test needs Windows.")
        return 2
    OUT.mkdir(parents=True, exist_ok=True)
    disk = ROOT / "disk.img"
    disk.unlink(missing_ok=True)
    session("Run-Kernel.bat", False)
    assert disk.stat().st_size == 16 << 20, "the disk image was not made"
    session("Run-Desktop.bat", True)
    tool = subprocess.run([sys.executable, str(ROOT / "tools" / "sefs.py"), "check", str(disk)], capture_output=True, text=True)
    print(tool.stdout.strip(), tool.stderr.strip())
    assert tool.returncode == 0, "the disk is damaged after shutting down"
    saved = OUT / "windows.txt"
    subprocess.run([sys.executable, str(ROOT / "tools" / "sefs.py"), "get", str(disk), "/windows.txt", str(saved)], check=True)
    assert saved.read_text().strip() == "saved on windows"
    print("PASS: a file written in SE OpenOS was read back on Windows")

    tests = Launcher("Run-Kernel-Tests.bat")
    try:
        tests.wait_for("KERNEL TESTS", 1500)
        tests.close()
        print(tests.text[-6000:])
        assert "ALL KERNEL TESTS PASSED" in tests.text
    finally:
        tests.stop()
        source = ROOT / "TEST-RESULTS"
        for folder in source.glob("ALPHA-*/kernel"):
            if folder.stat().st_mtime > disk.stat().st_ctime:
                shutil.copytree(folder, OUT / "kernel", dirs_exist_ok=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
