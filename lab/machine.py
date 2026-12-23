"""One virtual machine: start it, talk to it, disturb it, and find out how it ended."""
from __future__ import annotations
import json
import os
import re
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import run_kernel_qemu as boots  # noqa: E402
import screen_qemu  # noqa: E402

SCREEN, KEYBOARD = screen_qemu.DEVICES[:2], screen_qemu.DEVICES[2:4]
MODERN = ["-global", "virtio-mmio.force-legacy=false"]
CRASH = r"KERNEL PANIC|KERNEL FAULT"
SILENCE = 60                                    # seconds without any output that count as a hang
CAN_FREEZE = hasattr(signal, "SIGSTOP")


class Trouble(Exception):
    """The machine did not do what the case needs. The text says what."""


class Qmp:
    """QEMU's control channel."""

    def __init__(self, folder: Path):
        if sys.platform == "win32":
            self.address, self.family = ("127.0.0.1", screen_qemu.free_port()), socket.AF_INET
            where = f"tcp:127.0.0.1:{self.address[1]}"
        else:
            self.address, self.family = str(folder / "qmp"), socket.AF_UNIX
            where = f"unix:{self.address}"
        self.options = ["-qmp", f"{where},server=on,wait=off"]
        self.sock = None

    def connect(self) -> None:
        for _ in range(400):
            self.sock = socket.socket(self.family, socket.SOCK_STREAM)
            self.sock.settimeout(30)
            try:
                self.sock.connect(self.address)
                break
            except OSError:
                self.sock.close()
                time.sleep(0.05)
        else:
            raise Trouble("QEMU's control channel did not open")
        self.file = self.sock.makefile("rw", encoding="utf-8")
        self.file.readline()
        self.run("qmp_capabilities")

    def run(self, command: str, **arguments):
        self.file.write(json.dumps({"execute": command, "arguments": arguments}) + "\n")
        self.file.flush()
        while line := self.file.readline():
            reply = json.loads(line)
            if "error" in reply:
                raise Trouble(f"{command}: {reply['error']['desc']}")
            if "return" in reply:
                return reply["return"]
        raise Trouble(f"QEMU closed during {command}")

    def close(self) -> None:
        if self.sock:
            self.sock.close()


class Machine:
    """with Machine(...) as m: ... The machine is always gone afterwards."""

    def __init__(self, qemu: str, elf: Path, args: str = "", ram: int = 128, cpus: int = 1, cpu: str = "cortex-a76",
                 screen: bool = False, keyboard: bool = False, disk=None, exact: bool = False):
        self.folder = tempfile.TemporaryDirectory()
        self.qmp = Qmp(Path(self.folder.name))
        extra = [*(SCREEN if screen else ()), *(KEYBOARD if keyboard else ()), *(MODERN if screen or keyboard or disk else ())]
        if disk:                                # report errors to the guest; by default QEMU stops the machine when space runs out
            extra += ["-global", "virtio-blk-device.werror=report", "-global", "virtio-blk-device.rerror=report"]
        if exact:                               # time follows the number of instructions, not the host's clock
            extra += ["-icount", "shift=1"]
        self.command = boots.command(qemu, cpu, f"{ram}M", cpus, args, elf, "virt", [*extra, *self.qmp.options], disk)
        self.out = bytearray()
        self.heard = self.started = time.monotonic()
        self.seen = 0
        self.changed = threading.Condition()
        self.stopped_by_us = False

    def __enter__(self):
        self.process = subprocess.Popen(self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        return self

    def __exit__(self, *_):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()
        self.reader.join(5)
        self.qmp.close()
        self.process.stdin.close()
        self.process.stdout.close()
        self.folder.cleanup()

    def _read(self) -> None:
        while chunk := self.process.stdout.read1(4096):
            with self.changed:
                self.out.extend(chunk)
                self.heard = time.monotonic()
                self.changed.notify_all()
        with self.changed:
            self.changed.notify_all()

    def text(self) -> str:
        return self.out.decode("utf-8", "replace").replace("\r", "")

    def wait(self, pattern: str, seconds: float = 120) -> re.Match:
        """Wait for new output that matches. Each wait looks only at what came after the last one."""
        limit, expression = time.monotonic() + seconds, re.compile(pattern)
        while True:
            ended = self.process.poll() is not None
            if ended:
                self.reader.join(5)
            text = self.text()
            if hit := expression.search(text, self.seen):
                self.seen = hit.end()
                return hit
            if re.search(CRASH, text):
                raise Trouble("crash: " + re.search(rf".*(?:{CRASH}).*", text)[0])
            if ended:
                raise Trouble(f"the machine ended before it showed {pattern!r}")
            self._check_alive(limit, f"never showed {pattern!r}")
            with self.changed:
                self.changed.wait(0.1)

    def _check_alive(self, limit: float, otherwise: str) -> None:
        now = time.monotonic()
        if now - self.heard > SILENCE:
            raise Trouble(f"hang: no output for {SILENCE} seconds{self.where()}")
        if now > limit:
            raise Trouble(f"hang: {otherwise} in time{self.where()}")

    def where(self) -> str:
        """What the processor is doing, for the report of a hang."""
        try:
            if not self.qmp.sock:
                self.qmp.connect()
            registers = self.qmp.run("human-monitor-command", **{"command-line": "info registers"})
            return f" (PC {re.search(r'PC=([0-9a-f]+)', registers)[1]})"
        except (Trouble, OSError, ValueError, TypeError):
            return ""

    def send(self, line: str) -> None:
        self.process.stdin.write(line.encode() + b"\r")
        self.process.stdin.flush()

    def press(self, text: str) -> None:
        for char in text:
            self.qmp.run("send-key", **{"keys": [{"type": "qcode", "data": k} for k in screen_qemu.key_names(char)], "hold-time": 15})
            time.sleep(0.04)

    def picture(self) -> screen_qemu.Picture:
        path = Path(self.folder.name) / "screen.ppm"
        self.qmp.run("screendump", filename=str(path))
        return screen_qemu.Picture(path)

    def cpu_seconds(self) -> float | None:
        """Processor time QEMU has used so far (Linux only)."""
        try:
            fields = Path(f"/proc/{self.process.pid}/stat").read_text().rsplit(")", 1)[1].split()
            return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
        except (OSError, IndexError, AttributeError):
            return None

    def kill(self) -> None:
        """The power goes off."""
        self.process.kill()
        self.process.wait()
        self.reader.join(5)

    def finish(self, seconds: float = 300) -> str:
        """Wait until the machine switches itself off, and return everything it printed."""
        limit = time.monotonic() + seconds
        while self.process.poll() is None:
            self._check_alive(limit, "did not switch itself off")
            time.sleep(0.05)
        self.reader.join(5)
        text = self.text()
        if crash := re.search(rf".*(?:{CRASH}).*", text):
            raise Trouble("crash: " + crash[0])
        if self.process.returncode:
            raise Trouble(f"QEMU ended with status {self.process.returncode}: {text[-300:].strip()}")
        return text
