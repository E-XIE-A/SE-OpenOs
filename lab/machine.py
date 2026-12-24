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
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import app_scenarios  # noqa: E402,F401
import run_kernel_qemu as boots  # noqa: E402
import screen_qemu  # noqa: E402

MODERN = ["-global", "virtio-mmio.force-legacy=false"]


@dataclass(frozen=True)
class Device:
    """Something that can be plugged in. A new one needs a line in DEVICES, and every kind of case that mixes
    devices uses it from then on."""
    name: str
    options: tuple[str, ...]            # for QEMU
    ready: str                          # what the kernel prints once it works
    needs: str = ""                     # a file in kernel/: without it, this kernel does not know the device, and it is never used


DEVICES = (                             # the first three are mixed in every combination, the others by the seed
    Device("screen", ("-device", "ramfb"), r"\[ok\] screen"),
    Device("keyboard", ("-device", "virtio-keyboard-device"), r"\[ok\] keyboard"),
    Device("disk", (), r"\[ok\] disk"),
    Device("pointer", ("-device", "virtio-tablet-device"), r"\[ok\] pointer: tablet"),         # used only with a screen
    # Alpha 3.5. No packet leaves this computer.
    Device("network", ("-netdev", "user,id=net0,restrict=on", "-device", "virtio-net-device,netdev=net0"), r"\[ok\] network", "net_dev.c"),
    Device("random", ("-device", "virtio-rng-device"), r"\[ok\] random numbers", "perm_random.c"),
)
DESKTOP = ("screen", "keyboard", "pointer")


def known_devices() -> tuple[Device, ...]:
    return tuple(d for d in DEVICES if not d.needs or (ROOT / "kernel" / d.needs).is_file())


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

    def connect(self, seconds: float = 30) -> None:
        for _ in range(int(seconds * 20)):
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
            try:
                self.file.close()
            except (OSError, AttributeError):           # QEMU has gone, with something still unsent
                pass
            self.sock.close()


class Machine:
    """with Machine(...) as m: ... The machine is always gone afterwards."""

    def __init__(self, qemu: str, elf: Path, args: str = "", ram: int = 128, cpus: int = 1, cpu: str = "cortex-a76",
                 devices=(), disk=None, exact: bool = False, net=()):
        self.folder = tempfile.TemporaryDirectory()
        self.qmp = Qmp(Path(self.folder.name))
        extra = [option for d in DEVICES if d.name in devices for option in d.options]
        if extra or disk:
            extra += MODERN
        extra += net                            # a network of one's own (net.py), in place of the device "network"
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
            self._check_crash(text, ended)
            if ended:
                raise Trouble(f"the machine ended before it showed {pattern!r}")
            self.check_alive(limit, f"never showed {pattern!r}")
            with self.changed:
                self.changed.wait(0.1)

    @staticmethod
    def _check_crash(text: str, ended: bool = False) -> None:
        """While the machine runs, only a complete line counts: the rest of it may still be on its way."""
        if crash := re.search(rf".*(?:{CRASH}).*" + ("" if ended else "\n"), text):
            raise Trouble("crash: " + crash[0].strip())

    def check_alive(self, limit: float = float("inf"), otherwise: str = "") -> None:
        now = time.monotonic()
        if now - self.heard > SILENCE:
            raise Trouble(f"hang: no output for {SILENCE} seconds{self.where()}")
        if now > limit:
            raise Trouble(f"hang: {otherwise} in time{self.where()}")

    def where(self) -> str:
        """What the processor is doing, for the report of a hang."""
        try:
            if not self.qmp.sock:
                self.qmp.connect(1)
            registers = self.qmp.run("human-monitor-command", **{"command-line": "info registers"})
            return f" (PC {re.search(r'PC=([0-9a-f]+)', registers)[1]})"
        except (Trouble, OSError, ValueError, TypeError):
            return ""

    def send(self, line: str) -> None:
        screen_qemu.type_into(self.process.stdin, line.encode() + b"\r")

    def interrupt(self) -> None:                # Ctrl+C at the console
        self.process.stdin.write(b"\x03")
        self.process.stdin.flush()

    def press(self, text: str) -> None:
        for char in text:
            self.qmp.run("send-key", **{"keys": [{"type": "qcode", "data": k} for k in screen_qemu.key_names(char)], "hold-time": 15})
            time.sleep(0.04)

    def follow(self, steps, seconds: float = 25) -> None:
        """Steps as in tests/screen_qemu.py: what is on the screen, key presses, pointer moves."""
        for kind, value in steps:
            if kind == "do":
                value(self.qmp)
            elif kind == "keys":
                self.press(value)
            elif kind == "wait":
                self.wait(value)
            elif kind == "pause":
                time.sleep(value)
            elif kind == "see":                         # drawing takes a moment, and longer on a busy host
                patience = time.monotonic() + seconds
                while problem := value(self.picture(), boots.VERSION):
                    self._check_crash(self.text())
                    if time.monotonic() > patience or self.process.poll() is not None:
                        raise Trouble(f"screen: {problem}")
                    time.sleep(0.1)
            else:
                raise ValueError(kind)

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
            self.check_alive(limit, "did not switch itself off")
            time.sleep(0.05)
        self.reader.join(5)
        text = self.text()
        self._check_crash(text, True)
        if self.process.returncode:
            raise Trouble(f"QEMU ended with status {self.process.returncode}: {text[-300:].strip()}")
        return text
