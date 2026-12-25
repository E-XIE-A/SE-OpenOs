"""Starts and stops SE OpenOS in QEMU and collects what it prints."""
from __future__ import annotations
import codecs
import os
import re
import threading
import time
from pathlib import Path

from app import disks, host

WINDOW, PHONE, TEXT = "window", "phone", "text"
PHONE_SCREEN = "screen=375x667"            # an iPhone SE, in points
MEMORY_MB = (128, 256, 512, 1024, 2048)
KEEP = 400_000                              # characters of output kept in memory
LINE_MAX = 200
KILL_PROGRAM, INTERRUPT = b"\x1c", b"\x03"


class MachineError(Exception):
    """The message is a full sentence for the user."""


# Nothing can reach SE OpenOS from outside, because no port is forwarded. Its programs can reach what this
# computer can reach, which includes the computer itself.
NETWORK = ["-netdev", "user,id=net0", "-device", "virtio-net-device,netdev=net0"]


def command(qemu: str, mode: str, memory_mb: int, disk: str | None, kernel: str = "run/kernel.elf", network: bool = True) -> list:
    if mode not in (WINDOW, PHONE, TEXT) or memory_mb not in MEMORY_MB:
        raise MachineError("That setting does not exist.")
    cmd = [qemu, "-M", "virt", "-cpu", "cortex-a76", "-smp", "4", "-m", f"{memory_mb}M", "-monitor", "none", "-serial", "stdio",
           "-nic", "none", "-no-reboot", "-name", "SE OpenOS", "-kernel", kernel, "-global", "virtio-mmio.force-legacy=false",
           "-device", "virtio-rng-device"]          # good random numbers
    if network:
        cmd += NETWORK
    if mode == PHONE:
        cmd += ["-append", PHONE_SCREEN]
    if mode in (WINDOW, PHONE):
        cmd += ["-device", "ramfb", "-device", "virtio-keyboard-device", "-device", "virtio-tablet-device"]     # no -display: QEMU opens its usual window
    else:
        cmd += ["-display", "none"]
    if disk:
        cmd += ["-drive", f"if=none,id=disk,format=raw,file={disk}", "-device", "virtio-blk-device,drive=disk"]
    return cmd


class Output:
    """Turns the serial port into plain text lines. Handles the backspaces the line editor sends."""

    def __init__(self):
        self.decoder = codecs.getincrementaldecoder("utf-8")("replace")
        self.text, self.dropped = "", 0
        self.prompted = False               # remembered, because a long log loses its beginning

    def feed(self, data: bytes) -> None:
        for part in re.split(r"([\b\x00-\x07\x0b-\x1f\x7f])", self.decoder.decode(data)):
            if part == "\b":
                if self.text and self.text[-1] != "\n":
                    self.text = self.text[:-1]
            elif part and (part >= " " or part[0] in "\n\t") and part != "\x7f":
                self.text += part
        self.prompted = self.prompted or "openos> " in self.text
        if len(self.text) > KEEP:
            cut = len(self.text) - KEEP * 3 // 4
            cut = self.text.find("\n", cut) + 1 or cut          # at the end of a line, if there is one
            self.dropped += cut
            self.text = self.text[cut:]


class Machine:
    def __init__(self, home: Path):
        self.home, self.logs = home, home / "logs"
        self.process = None
        self.held = None                    # the disk, while QEMU has it
        self.stopping = False
        self.output = Output()
        self.guard = threading.Lock()       # for output
        self.typing = threading.Lock()
        self.started = 0.0
        self.mode, self.memory_mb, self.disk, self.network = TEXT, 0, None, True

    @property
    def running(self) -> bool:
        if self.process is not None and self.process.poll() is None:
            return True
        self._release()                     # so the disk is free for anyone who has seen that it stopped
        return False

    def _hold(self, disk: Path | None):
        """QEMU locks its disk itself, but not on Windows. There this app keeps the lock for as long as QEMU runs."""
        if not disk or not host.WINDOWS:
            return None
        file = open(disk, "rb")
        try:
            host.lock(file)
        except OSError:
            file.close()
            raise MachineError(f"{disk.stem} is in use by another program.") from None
        return file

    def _release(self) -> None:
        held, self.held = self.held, None
        if held:
            held.close()

    @property
    def text(self) -> str:
        with self.guard:
            return self.output.text

    @property
    def ready(self) -> bool:
        """It has shown its prompt, so it can be typed to."""
        with self.guard:
            return self.output.prompted

    def start(self, qemu: str, kernel: bytes, mode: str = WINDOW, memory_mb: int = 512, disk: Path | None = None,
              network: bool = True) -> None:
        """`kernel` must have passed checks.read_kernel. `disk` must be in the disks folder of this home."""
        if self.running:
            raise MachineError("SE OpenOS is already running.")
        try:
            # QEMU on Windows cannot open every path. Run it here with short relative names instead.
            kernel_path = self.home / "run" / "kernel.elf"
            disks.write_file(kernel_path, [kernel], len(kernel), overwrite=True)
            name = disk.relative_to(self.home).as_posix() if disk else None
            cmd = command(qemu, mode, memory_mb, name, network=network)
            self.output = Output()
            log = self._open_log()
            self.held = self._hold(disk)
            self.process = host.spawn(cmd, self.home)
        except disks.DiskError as error:
            raise MachineError(str(error)) from error
        except OSError as error:
            self._release()
            raise MachineError(f"QEMU could not be started: {disks.explain(error)}") from error
        self.stopping, self.started = False, time.monotonic()
        self.mode, self.memory_mb, self.disk, self.network = mode, memory_mb, disk.stem if disk else None, network
        self.reader = threading.Thread(target=self._read, args=(self.process, self.output, log), daemon=True)
        self.reader.start()

    def _open_log(self):
        """The log file is a convenience: a full disk must not stop SE OpenOS from starting."""
        try:
            self.logs.mkdir(parents=True, exist_ok=True)
            last = self.logs / "last-run.log"
            if last.exists():
                os.replace(last, self.logs / "previous-run.log")
            return open(last, "wb", buffering=0)
        except OSError:
            return None

    def _read(self, process, output, log) -> None:
        while chunk := process.stdout.read1(65536):
            with self.guard:
                output.feed(chunk)
            if log:
                try:
                    log.write(chunk)
                except OSError:
                    log.close()
                    log = None
        if log:
            log.close()
        process.wait()
        self._release()

    # ---- typing ----
    def _type(self, data: bytes) -> None:
        """QEMU on Windows drops a piped carriage return, and characters that arrive too fast."""
        process = self.process
        if not self.running:
            return
        try:
            with self.typing:
                if not host.WINDOWS:
                    process.stdin.write(data)
                    process.stdin.flush()
                    return
                data = data.replace(b"\r", b"\n")
                for i in range(0, len(data), 4):
                    process.stdin.write(data[i:i + 4])
                    process.stdin.flush()
                    time.sleep(0.04)
        except (OSError, ValueError):
            pass                            # it stopped while we were typing

    def send_line(self, line: str) -> None:
        if len(line) > LINE_MAX or not all(" " <= c <= "~" for c in line):
            raise MachineError(f"SE OpenOS understands plain English letters, digits and signs, up to {LINE_MAX} in a line.")
        self._type(line.encode("ascii") + b"\r")

    def interrupt(self) -> None:
        self._type(INTERRUPT)

    # ---- stopping ----
    def stop(self, patience: float = 10) -> bool:
        """Shut down the way a person would, then by force. True when it shut down by itself."""
        process = self.process
        if not self.running:
            return True
        self.stopping = True
        if self.ready:
            self._type(KILL_PROGRAM)        # back to the openos prompt
            time.sleep(0.3)
            self._type(b"\b" * 64 + b"off\r")       # rub out a half-typed line: it must not run
            try:
                process.wait(patience)
            except Exception:
                pass
        clean = process.poll() is not None
        self.kill()
        return clean

    def kill(self) -> None:
        """Leaves nothing running. The disk survives this: every change to it is journalled."""
        process = self.process
        if process is None:
            return
        if process.poll() is None:
            process.kill()
        process.wait()
        self.reader.join(5)
        for pipe in (process.stdin, process.stdout):
            try:
                pipe.close()
            except (OSError, ValueError):
                pass

    def ending(self) -> tuple[str, bool]:
        """(how the last run ended, was it a problem). Call when it is no longer running."""
        code, text = self.process.returncode, self.text
        if "KERNEL PANIC" in text:
            return "SE OpenOS crashed. The log shows why. Your disk is safe; you can start it again.", True
        if "Shutting down" in text[-400:]:
            return "SE OpenOS shut down.", False
        if self.stopping:
            return "SE OpenOS did not answer, so it was switched off. Your disk is safe.", False
        if code and not self.ready:
            lines = [line for line in text.splitlines() if line.strip()]
            if self.network and any("network backend" in line or "-netdev" in line for line in lines):
                return "This QEMU cannot give SE OpenOS a network. Switch Network off and start again.", True
            return "QEMU stopped before SE OpenOS started. " + (f"It said: {lines[-1][-200:]}" if lines else "The log is empty."), True
        if code:
            return f"QEMU stopped by itself (code {code}). Your disk is safe; you can start it again.", True
        return "The SE OpenOS window was closed. Your disk is safe.", False
