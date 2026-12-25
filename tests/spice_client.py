"""A finger on the UTM app's screen, as QEMU sees it.

UTM talks to QEMU in SPICE. This is a very small SPICE client, standard library only, that sends what the
app sends (Platform/iOS/Display/VMDisplayMetalViewController+Touch.m in https://github.com/utmapp/UTM,
version 5.0.9). It has the app's three ways of using a finger, called what its settings call them.
"""
from __future__ import annotations
import hashlib
import os
import select
import socket
import struct
import threading
import time

MAIN, INPUTS = 1, 3
SERVER, CLIENT = 1, 2                       # mouse modes: relative steps, absolute places
LEFT = 1
WHEEL_UP, WHEEL_DOWN = 4, 5


def _public_key(der: bytes) -> tuple[int, int]:
    """Modulus and exponent of the RSA key in the server's answer: the two integers in the inner sequence."""
    at = der.index(b"\x03\x81")             # the bit string
    at = der.index(b"\x02\x81", at)
    size = der[at + 2]
    modulus = int.from_bytes(der[at + 3:at + 3 + size], "big")
    at += 3 + size
    assert der[at] == 2
    return modulus, int.from_bytes(der[at + 2:at + 2 + der[at + 1]], "big")


def _ticket(der: bytes) -> bytes:
    """An empty password, encrypted (RSA-OAEP with SHA-1) as every SPICE client has to, even when none is asked for."""
    n, e = _public_key(der)
    size = 128

    def mask(seed, length):
        return b"".join(hashlib.sha1(seed + struct.pack(">I", i)).digest() for i in range(length // 20 + 1))[:length]
    block = hashlib.sha1(b"").digest() + bytes(size - 2 * 20 - 2 - 1) + b"\x01" + b"\0"
    seed = os.urandom(20)
    hidden = bytes(a ^ b for a, b in zip(block, mask(seed, len(block))))
    seed = bytes(a ^ b for a, b in zip(seed, mask(hidden, 20)))
    return pow(int.from_bytes(b"\0" + seed + hidden, "big"), e, n).to_bytes(size, "big")


class Channel:
    def __init__(self, path: str, kind: int, session: int = 0):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(path)
        self.s.settimeout(10)
        self.s.sendall(struct.pack("<4sIIIIBBIII", b"REDQ", 2, 2, 18, session, kind, 0, 0, 0, 18))
        magic, _, _, size = struct.unpack("<4sIII", self.get(16))
        answer = self.get(size)
        assert magic == b"REDQ" and answer[:4] == bytes(4), answer[:4]
        self.s.sendall(_ticket(answer[4:166]))
        assert self.get(4) == bytes(4), "the server refused the connection"
        self.serial, self.window, self.unanswered = 0, 0, 0
        self.lock = threading.Lock()

    def get(self, n: int) -> bytes:
        data = b""
        while len(data) < n:
            more = self.s.recv(n - len(data))
            if not more:
                raise ConnectionError("SPICE connection closed")
            data += more
        return data

    def send(self, kind: int, data: bytes) -> None:
        with self.lock:
            self.serial += 1
            self.s.sendall(struct.pack("<QHII", self.serial, kind, len(data), 0) + data)

    def receive(self) -> tuple[int, bytes]:
        _, kind, size, _ = struct.unpack("<QHII", self.get(18))
        data = self.get(size)
        if kind == 3:                       # how often to confirm
            generation, self.window = struct.unpack("<II", data[:8])
            self.unanswered = 0
            self.send(1, struct.pack("<I", generation))
        elif self.window:
            self.unanswered += 1
            if self.unanswered >= self.window:
                self.unanswered = 0
                self.send(2, b"")
        if kind == 4:
            self.send(3, data[:12])         # ping
        return kind, data


class Finger:
    """style: "Drag cursor" (the app's default), "Touch mode" or "Touch mode (drag to scroll)". monitor(name, args) asks QEMU."""

    def __init__(self, path: str, style: str, monitor):
        self.style, self.monitor = style, monitor
        self.main = Channel(path, MAIN)
        kind, data = self.main.receive()
        while kind != 103:
            kind, data = self.main.receive()
        session, _, _, self.mode = struct.unpack("<4I", data[:16])
        self.main.send(104, b"")
        self.inputs = Channel(path, INPUTS, session)
        self.running = True
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        self.down = 0

    def _read(self):
        while self.running:
            try:
                for ready in select.select([self.main.s, self.inputs.s], [], [], 0.2)[0]:
                    channel = self.main if ready is self.main.s else self.inputs
                    kind, data = channel.receive()
                    if channel is self.main and kind == 105:
                        self.mode = struct.unpack("<HH", data[:4])[1]
            except (OSError, ValueError):
                return

    def close(self):
        self.running = False
        self.reader.join(2)
        self.main.s.close()
        self.inputs.s.close()

    def _choose(self, tablet: bool) -> bool:
        """What UTM does at the first touch: picks the other kind of device, if the machine has one. The touch itself is lost then."""
        if self.mode == (CLIENT if tablet else SERVER):
            return False
        mice = [m["index"] for m in self.monitor("query-mice", {}) if m["absolute"] == tablet]
        if mice:
            self.monitor("human-monitor-command", {"command-line": f"mouse_set {mice[0]}"})
            time.sleep(0.1)
            self.main.send(105, struct.pack("<H", CLIENT if tablet else SERVER))
            time.sleep(0.3)
        return True

    def _place(self, x, y):
        self.inputs.send(112, struct.pack("<IIHB", x, y, self.down, 0))

    def _button(self, button, down):
        if button == LEFT:
            self.down = LEFT if down else 0
        self.inputs.send(113 if down else 114, struct.pack("<BH", button, self.down))

    def tap(self, x: int, y: int) -> None:
        """In the default style the place does not matter: it clicks where the pointer is."""
        tablet = self.style != "Drag cursor"
        if self._choose(tablet):
            return
        if tablet:
            self._place(x, y)
            time.sleep(0.02)
        self._button(LEFT, True)
        time.sleep(0.05)
        self._button(LEFT, False)
        time.sleep(0.1)

    def drag(self, x0: int, y0: int, x1: int, y1: int, steps: int = 12) -> None:
        tablet = self.style != "Drag cursor"
        if self._choose(tablet):
            return
        scroll = self.style.endswith("(drag to scroll)")
        if tablet:
            self._place(x0, y0)
        if tablet and not scroll:
            self._button(LEFT, True)
        was_x, was_y, rest = x0, y0, 0
        for i in range(1, steps + 1):
            time.sleep(0.02)
            x, y = x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps
            if scroll:                      # about one step of a wheel for every 20 points
                rest += y - was_y
                while abs(rest) >= 20:
                    button = WHEEL_UP if rest > 0 else WHEEL_DOWN
                    self._button(button, True)
                    self._button(button, False)
                    rest -= 20 if rest > 0 else -20
            elif tablet:
                self._place(x, y)
            else:
                self.inputs.send(111, struct.pack("<iiH", x - was_x, y - was_y, self.down))
            was_x, was_y = x, y
        if tablet and not scroll:
            self._button(LEFT, False)
        time.sleep(0.1)
