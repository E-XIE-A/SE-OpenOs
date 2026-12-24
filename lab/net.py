"""The other end of kernel/user/lab_net.c, and cables that lose, repeat, swap and damage what passes.

Everything stays on 127.0.0.1. The seed decides what is asked for and how bad a cable is, but not the exact
moment of each packet, so a case that failed once may need a few more runs before it fails again.
"""
from __future__ import annotations
import random
import select
import socket
import struct
import sys
import threading
import time
from collections import Counter

from . import content, machine
from .machine import MODERN

HEAD = struct.Struct("<IIQII")                          # "LAB1", what to do, key, bytes from the caller, bytes back
MAGIC = 0x3142414C
FINISH, SLOW, MUTE, BREAK, EARLY = 1, 2, 4, 8, 16       # as in lab_net.c
CARD = ("-device", "virtio-net-device,netdev=net0", *MODERN)
ANSWERS = (7777, 7778, 7779)                            # ports that lab.c answers on


def free_ports(count: int, kind=socket.SOCK_DGRAM) -> list[int]:
    held = [socket.socket(socket.AF_INET, kind) for _ in range(count)]
    try:
        for s in held:
            s.bind(("127.0.0.1", 0))
        return [s.getsockname()[1] for s in held]
    finally:
        for s in held:
            s.close()


class Wrong(Exception):
    """Something arrived that was never sent. No network and no fault is an excuse for that."""


class Partner:
    """Answers the calls of "lab_net talk" on one port, TCP and UDP, and calls "lab_net answer"."""

    def __init__(self, seed: int):
        self.random = random.Random(f"partner {seed}")
        self.lock = threading.Lock()
        self.wrong: list[str] = []                      # broken promises, for the report
        self.count: Counter = Counter()
        self.running = True
        for _ in range(50):
            self.server = socket.create_server(("127.0.0.1", 0), backlog=64)
            self.port = self.server.getsockname()[1]
            self.datagrams = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            try:
                self.datagrams.bind(("127.0.0.1", self.port))
                break
            except OSError:                             # that number is taken for UDP
                self.server.close()
                self.datagrams.close()
        self.start(self._serve)
        self.start(self._echo)

    def start(self, work, *args) -> threading.Thread:
        thread = threading.Thread(target=work, args=args, daemon=True)
        thread.start()
        return thread

    def close(self) -> list[str]:
        self.running = False
        for s in (self.server, self.datagrams):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()
        return self.wrong

    def dice(self) -> random.Random:
        with self.lock:
            return random.Random(self.random.getrandbits(64))

    def talk(self, work, *args) -> bool:
        """One connection. True if it came to its end."""
        try:
            work(*args)
            self.count["whole"] += 1
            return True
        except Wrong as error:
            self.wrong.append(str(error))
        except OSError:                                 # broken off: lab.c knows whether that may happen
            self.count["broken"] += 1
        return False

    # ---- the guest calls ----
    def _serve(self) -> None:
        while self.running:
            try:
                conn, _ = self.server.accept()
            except OSError:
                return
            self.count["calls"] += 1
            self.start(self.talk, self.answer, conn, self.dice())

    def _echo(self) -> None:
        while self.running:
            try:
                data, who = self.datagrams.recvfrom(2000)
                if self.running:
                    self.count["datagrams"] += 1
                    self.datagrams.sendto(bytes(255 - b for b in data), who)
            except OSError:
                if not self.running:
                    return

    def answer(self, conn: socket.socket, rng: random.Random) -> None:
        with conn:
            conn.settimeout(100)
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            magic, op, key, up, down = HEAD.unpack(exactly(conn, HEAD.size))
            if magic != MAGIC or op > 31 or up > 400000 or down > 400000:
                raise Wrong(f"the guest asked for nonsense: {magic:x} {op} {up} {down}")
            quit_at = rng.randrange(up + 1) if op & (BREAK | EARLY) else None
            silent_at = rng.randrange(up + 1) if op & MUTE else None
            sender = self.start(quietly, send, conn, content.pattern(key + 1 & content.MASK, down), rng, op & SLOW)
            want, got = content.pattern(key, up), 0
            while got < up:
                if quit_at is not None and got >= quit_at:
                    if op & BREAK:                      # a reset, whatever is still on its way
                        conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("hh" if sys.platform == "win32" else "ii", 1, 0))
                    return
                if silent_at is not None and got >= silent_at:
                    silent_at = None
                    time.sleep(rng.uniform(0.5, 3))
                chunk = conn.recv(min(up - got, rng.choice((700, 3000, 65536))))
                if not chunk:
                    raise OSError("the guest hung up")
                if chunk != want[got:got + len(chunk)]:
                    raise Wrong(f"the guest sent wrong data at byte {got} of {up}, key {key:x}")
                got += len(chunk)
                if op & SLOW and up < 100000:
                    time.sleep(0.005)
            if op & FINISH and (more := conn.recv(1)):
                raise Wrong(f"the guest sent {more!r} after its end, key {key:x}")
            sender.join(100)
            conn.sendall(struct.pack("<I", up) + b"DONE")
            if not op & FINISH and not op & (BREAK | EARLY):        # our end first, then theirs
                conn.shutdown(socket.SHUT_WR)
                if more := conn.recv(1):
                    raise Wrong(f"the guest sent {more!r} too much, key {key:x}")

    # ---- we call the guest ----
    def visit(self, port: int, most: int = 60000) -> bool:
        return self.talk(self._visit, port, self.dice(), most)

    def _visit(self, port: int, rng: random.Random, most: int) -> None:
        up, down = (rng.randrange(rng.choice((3000, 3000, most))) for _ in range(2))
        key, op = rng.getrandbits(64), rng.choice((0, FINISH, FINISH, FINISH | SLOW, MUTE, BREAK, EARLY))
        with socket.create_connection(("127.0.0.1", port), 30) as conn:
            conn.settimeout(60)
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

            def ask() -> None:
                conn.sendall(HEAD.pack(MAGIC, op, key, up, down))
                send(conn, content.pattern(key, up), rng, False)
                if op & FINISH:
                    conn.shutdown(socket.SHUT_WR)
            self.start(quietly, ask)
            want, got = content.pattern(key + 1 & content.MASK, down) + struct.pack("<I", up) + b"DONE", 0
            while chunk := conn.recv(65536):
                if chunk != want[got:got + len(chunk)]:
                    raise Wrong(f"the guest answered wrong data at byte {got} of {len(want)}, key {key:x}")
                got += len(chunk)
            if got < len(want) and not op & (BREAK | EARLY):
                raise OSError("the guest hung up")


def exactly(conn: socket.socket, n: int) -> bytes:
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise OSError("ended early")
        data += chunk
    return data


def send(conn: socket.socket, data: bytes, rng: random.Random, slow: bool) -> None:
    at = 0
    while at < len(data):
        n = rng.choice((1, 100, 1460, 5000, 60000)) if rng.random() < 0.5 else rng.randrange(1, 60000)
        conn.sendall(data[at:at + n])
        at += n
        if slow or rng.random() < 0.1:
            time.sleep(rng.uniform(0, 0.02))


def quietly(work, *args) -> None:
    try:
        work(*args)
    except OSError:                                     # the reading side has seen it too
        pass


class Visitors:
    """Some people on the host who keep calling the guest."""

    def __init__(self, partner: Partner, ports, how_many: int, most: int = 60000):
        self.partner, self.running, self.tried, self.served = partner, True, 0, 0
        self.threads = [partner.start(self._visitor, ports, most) for _ in range(how_many)]

    def _visitor(self, ports, most: int) -> None:
        rng = self.partner.dice()
        while self.running:
            self.tried += 1
            if self.partner.visit(rng.choice(ports), most):
                self.served += 1
            time.sleep(rng.uniform(0, 0.2))

    def stop(self) -> None:
        self.running = False
        for t in self.threads:
            t.join(70)


def forwards(ports=ANSWERS) -> tuple[str, list[int]]:
    """(options for "-netdev user", the ports of this computer that lead to the guest's)."""
    ours = free_ports(len(ports), socket.SOCK_STREAM)
    return "".join(f",hostfwd=tcp:127.0.0.1:{a}-:{b}" for a, b in zip(ours, ports)), ours


def straight() -> tuple[list[str], list[int]]:
    """QEMU's user network, as it is."""
    more, ours = forwards()
    return ["-netdev", "user,id=net0" + more, *CARD], ours


# ---- bad cables ----
class Cable(threading.Thread):
    """guest - this cable - QEMU's user network, all in one QEMU. rates: the share of packets that are lost, repeated,
    late (so that others overtake them) and damaged. dark: (from, to) in seconds, when nothing at all passes."""

    def __init__(self, seed: int, rates=(0.0, 0.0, 0.0, 0.0), dark=()):
        super().__init__(daemon=True)
        guest, near, far, network = free_ports(4)
        more, self.ports = forwards()
        self.options = ["-netdev", f"socket,id=net0,udp=127.0.0.1:{near},localaddr=127.0.0.1:{guest}", *CARD,
                        "-netdev", "user,id=u" + more, "-netdev", "hubport,id=h0,hubid=0,netdev=u",
                        "-netdev", f"socket,id=s,udp=127.0.0.1:{far},localaddr=127.0.0.1:{network}", "-netdev", "hubport,id=h1,hubid=0,netdev=s"]
        self.random, self.rates, self.dark = random.Random(f"cable {seed}"), rates, dark
        self.ends = []
        for own, peer in ((near, guest), (far, network)):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 21)
            s.bind(("127.0.0.1", own))
            self.ends.append((s, ("127.0.0.1", peer)))
        self.count: Counter = Counter()
        self.running, self.since = True, time.monotonic()
        self.start()

    def is_dark(self) -> bool:
        now = time.monotonic() - self.since
        return any(a <= now < b for a, b in self.dark)

    def run(self) -> None:
        later: list[tuple[float, int, bytes]] = []
        socks = [s for s, _ in self.ends]
        while self.running:
            now = time.monotonic()
            for item in [x for x in later if x[0] <= now]:
                later.remove(item)
                self.pass_on(item[1], item[2])
            for s in select.select(socks, [], [], 0.002 if later else 0.05)[0]:
                try:
                    frame = s.recv(4096)
                except OSError:
                    continue
                to = 1 - socks.index(s)
                lose, repeat, late, damage = (self.random.random() < rate for rate in self.rates)
                if self.is_dark() or lose:
                    self.count["lost"] += 1
                    continue
                if damage and self.protected(frame):    # one bit: every checksum notices that
                    at = self.random.randrange(len(frame))
                    frame = frame[:at] + bytes([frame[at] ^ 1 << self.random.randrange(8)]) + frame[at + 1:]
                    self.count["damaged"] += 1
                if repeat:
                    self.count["repeated"] += 1
                    self.pass_on(to, frame)
                if late:
                    self.count["late"] += 1
                    later.append((now + self.random.uniform(0.001, 0.06), to, frame))
                else:
                    self.count["passed"] += 1
                    self.pass_on(to, frame)

    @staticmethod
    def protected(frame: bytes) -> bool:
        """Is there a checksum over all of it? Not for ARP, and not for a datagram that says that it has none."""
        return frame[12:14] == b"\x08\0" and (frame[23] in (1, 6) or (frame[23] == 17 and frame[40:42] != b"\0\0"))

    def pass_on(self, end: int, frame: bytes) -> None:
        s, peer = self.ends[end]
        try:
            s.sendto(frame, peer)
        except OSError:
            pass

    def close(self) -> None:
        self.running = False
        self.join(2)
        for s, _ in self.ends:
            s.close()
