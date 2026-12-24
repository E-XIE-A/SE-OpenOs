"""A small network made of loose packets: a router that gives out addresses, neighbours that hold strict but
awkward TCP conversations with the guest, and strangers who send noise.

QEMU's own network behaves well and forgives a lot. Here every packet from the guest is held against the rules,
and what it gets back is cut, mixed, repeated and squeezed in every way that the rules allow. The seed decides
all of it, except the exact moment of each packet.
"""
from __future__ import annotations
import queue
import random
import socket
import struct
import threading
import time
from collections import Counter

from . import content
from .net import BREAK, CARD, EARLY, FINISH, HEAD, MAGIC, MUTE, SLOW, Wrong, free_ports

FIN, SYN, RST, PSH, ACK = 1, 2, 4, 8, 16
NET, ROUTER, FIRST = bytes([10, 0, 2]), bytes([10, 0, 2, 2]), bytes([10, 0, 2, 15])       # as in QEMU's user network
ANY, EVERYBODY = bytes(4), b"\xff" * 4
WORD = 1 << 32


def checksum(data: bytes) -> int:
    data += b"\0" * (len(data) % 2)
    total = sum(struct.unpack(f">{len(data) // 2}H", data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return ~total & 0xFFFF


def packet(src: bytes, dst: bytes, protocol: int, body: bytes) -> bytes:
    if protocol in (6, 17):
        at = 16 if protocol == 6 else 6
        full = checksum(src + dst + struct.pack(">BBH", 0, protocol, len(body)) + body[:at] + b"\0\0" + body[at + 2:])
        body = body[:at] + struct.pack(">H", full or 0xFFFF) + body[at + 2:]
    head = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(body), 7, 0, 64, protocol, 0, src, dst)
    return head[:10] + struct.pack(">H", checksum(head)) + head[12:] + body


def udp(sport: int, dport: int, data: bytes) -> bytes:
    return struct.pack(">HHHH", sport, dport, 8 + len(data), 0) + data


def tcp(sport: int, dport: int, seq: int, ack: int, flags: int, data: bytes = b"", window: int = 65535, options: bytes = b"") -> bytes:
    return struct.pack(">HHIIBBHHH", sport, dport, seq % WORD, ack % WORD, (20 + len(options)) // 4 << 4, flags, window, 0, 0) + options + data


def mac_of(addr: bytes) -> bytes:                       # everybody outside is reached through the router
    return b"\x02\0\0\0\0" + (addr[3:] if addr[:3] == NET else ROUTER[3:])


class Town(threading.Thread):
    def __init__(self, seed: int, lease: int = 3600, port: int = 7000):
        super().__init__(daemon=True)
        guest, ours = free_ports(2)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 21)
        self.sock.bind(("127.0.0.1", ours))
        self.sock.settimeout(0.05)
        self.to_guest = ("127.0.0.1", guest)
        self.options = ["-netdev", f"socket,id=net0,udp=127.0.0.1:{ours},localaddr=127.0.0.1:{guest}", *CARD]
        self.random, self.lock = random.Random(f"town {seed}"), threading.Lock()
        self.port = port                                # where our own people answer calls
        self.offer, self.lease, self.manner = FIRST, lease, "good"      # what the router says about addresses: good, silent, no, other
        self.guest, self.guest_mac, self.given_at, self.left_at, self.old = None, b"", 0.0, 0.0, set()
        self.count: Counter = Counter()
        self.wrong: list[str] = []
        self.notes: list[str] = []                      # conversations that ended oddly, for the log
        self.people: dict[tuple, "Neighbour"] = {}
        self.vanish, self.gone = 0.0, set()             # the share of neighbours whose machine is switched off in the middle
        self.began = time.monotonic()
        self.running, self.strict = True, False         # strict: nothing happens to the guest that could end a conversation
        self.start()

    def dice(self) -> random.Random:
        with self.lock:
            return random.Random(self.random.getrandbits(64))

    def complain(self, text: str) -> None:
        self.count["wrong"] += 1
        if len(self.wrong) < 5:
            self.wrong.append(text)

    def close(self) -> list[str]:
        self.running = False
        for p in list(self.people.values()):
            p.inbox.put(None)
        self.join(2)
        self.sock.close()
        return self.wrong

    # ---- what goes to the guest ----
    def frame(self, body: bytes, kind: int = 0x0800, src: bytes = mac_of(ROUTER), dst: bytes | None = None) -> None:
        data = (dst or self.guest_mac or b"\xff" * 6) + src + struct.pack(">H", kind) + body
        try:
            self.sock.sendto(data + bytes(max(0, 60 - len(data))), self.to_guest)
        except OSError:
            pass

    def ip(self, src: bytes, protocol: int, body: bytes, dst: bytes | None = None) -> None:
        if to := dst or self.guest:
            self.frame(packet(src, to, protocol, body), src=mac_of(src))

    # ---- what comes from it ----
    def run(self) -> None:
        while self.running:
            try:
                frame = self.sock.recv(4096)
            except OSError:                             # nothing for a moment; on Windows also: QEMU is not there yet
                continue
            try:
                self.take(frame)
            except Wrong as error:
                self.complain(str(error))
            except (struct.error, IndexError, KeyError) as error:
                self.complain(f"the guest sent something that cannot be read ({error!r}): {frame[:60].hex()}")

    def take(self, frame: bytes) -> None:
        dst, src, kind, body = frame[:6], frame[6:12], frame[12:14], frame[14:]
        self.guest_mac = src
        self.count["frames"] += 1
        if kind == b"\x08\x06":
            sender, target = body[14:18], body[24:28]
            if body[6:8] == b"\0\x01" and target != sender and target[:3] == NET and target not in (self.guest, self.offer):
                self.frame(b"\0\x01\x08\0\x06\x04\0\x02" + mac_of(target) + target + src + sender, 0x0806, mac_of(target))
            self.known(sender)
            return
        if kind != b"\x08\0" or body[0] != 0x45 or checksum(body[:20]):
            raise Wrong(f"the guest sent a bad IP header: {frame[:40].hex()}")
        size, protocol, a, b = struct.unpack(">H", body[2:4])[0], body[9], body[12:16], body[16:20]
        data = body[20:size]
        if len(data) != size - 20 or size > 1500:
            raise Wrong(f"the guest sent an IP packet with a wrong length: {size}")
        if protocol in (6, 17) and checksum(a + b + struct.pack(">BBH", 0, protocol, len(data)) + data):
            raise Wrong(f"the guest sent a wrong checksum: {body[:60].hex()}")
        if not (protocol == 17 and data[2:4] == b"\0\x43"):
            self.known(a)
            if dst != mac_of(b):
                raise Wrong(f"the guest sent a packet for {list(b)} to the wrong neighbour")
        if protocol == 1 and data[0] == 8:
            answer = b"\0\0\0\0" + data[4:]
            self.ip(b, 1, answer[:2] + struct.pack(">H", checksum(answer)) + answer[4:], a)
        elif protocol == 17:
            sport, dport = struct.unpack(">HH", data[:4])
            if dport == 67:
                self.give_address(data[8:])
            elif b == ROUTER and dport == self.port:
                self.count["datagrams"] += 1
                self.ip(b, 17, udp(dport, sport, bytes(255 - x for x in data[8:])), a)
        elif protocol == 6:
            sport, dport, seq, ack, offset, flags = struct.unpack(">HHIIBB", data[:14])
            who = self.people.get((b, dport, sport))
            if who:
                who.inbox.put(data)
            elif (b, dport, sport) in self.gone:
                return                                  # nobody answers any more, not even with a refusal
            elif flags & SYN and not flags & ACK and dport == self.port:
                self.count["calls"] += 1
                Neighbour(self, b, dport, sport, data).start()
            elif not flags & RST and b[:3] == NET and b[3] < 200:       # nobody is there (any more); a stranger's false address says nothing
                self.ip(b, 6, tcp(dport, sport, ack if flags & ACK else 0, seq + len(data) - (offset >> 4) * 4 + (flags & SYN) // 2 + (flags & FIN), RST | ACK), a)

    def known(self, addr: bytes) -> None:
        """Is that the address that the guest has now? For a moment after a change the old one may still be on its way."""
        if addr not in (self.guest, ANY) and not (addr in self.old and time.monotonic() - self.left_at < 5):         # a busy PC reads them late
            raise Wrong(f"the guest used the address {list(addr)}, but it has {list(self.guest or b'none')}")

    def leave(self) -> None:
        """The guest has no right to its address any more."""
        if self.guest:
            self.old.add(self.guest)
            self.left_at, self.guest = time.monotonic(), None

    def give_address(self, m: bytes) -> None:
        options, at = {}, 240
        while m[at] != 255:
            if m[at]:
                options[m[at]] = m[at + 2:at + 2 + m[at + 1]]
                at += m[at + 1] + 1
            at += 1
        kind, renewing = options[53][0], m[12:16] != ANY
        self.count[{1: "discover", 3: "renew" if renewing else "request"}.get(kind, "odd DHCP message")] += 1
        if kind not in (1, 3) or (kind == 3 and not renewing and (options.get(54) != ROUTER or not options.get(50))):
            raise Wrong(f"the guest sent a wrong DHCP message of kind {kind}")
        if self.manner == "silent":
            return
        asked_for = m[12:16] if renewing else options.get(50)
        refuse = kind == 3 and (self.manner == "no" or (asked_for != self.offer and not (renewing and self.manner == "other")))
        said = bytes([53, 1, 6 if refuse else 2 if kind == 1 else 5, 54, 4]) + ROUTER
        if not refuse:
            said += b"\x01\x04\xff\xff\xff\0\x03\x04" + ROUTER + b"\x06\x04" + ROUTER + b"\x33\x04" + struct.pack(">I", self.lease)
        addr = ANY if refuse else self.offer
        body = b"\x02\x01\x06\0" + m[4:8] + bytes(8) + addr + ROUTER + bytes(4) + m[28:44] + bytes(192) + b"\x63\x82\x53\x63" + said + b"\xff"
        if refuse:
            self.manner = "good"                        # it may ask for a new one
        if refuse or (kind == 3 and self.offer != self.guest):
            self.leave()
        if kind == 3 and not refuse:
            self.guest, self.given_at = self.offer, time.monotonic()
        self.frame(packet(ROUTER, EVERYBODY, 17, udp(67, 68, body)), dst=b"\xff" * 6)

    # ---- strangers ----
    def noise(self, seconds: float, per_second: int) -> None:
        """Malformed, forged and pointless packets. None of them may change anything for anybody else."""
        rng, end = self.dice(), time.monotonic() + seconds
        while self.running and time.monotonic() < end:
            for _ in range(max(1, per_second // 100)):
                self.one_noise(rng)
            time.sleep(0.01)

    def one_noise(self, rng: random.Random) -> None:
        self.count["noise"] += 1
        me = rng.choice((NET + bytes([rng.randrange(200, 250)]), bytes([rng.randrange(11, 127), rng.getrandbits(8), rng.getrandbits(8), rng.randrange(1, 255)])))
        to, dice = self.guest or FIRST, rng.random()
        if dice < 0.3:                                  # calls that nobody means, some to ports where somebody answers
            port = rng.choice((7777, 7778, 7779, rng.randrange(65536)))
            self.frame(packet(me, to, 6, tcp(rng.randrange(1, 65536), port, rng.getrandbits(32), rng.getrandbits(32), rng.choice((SYN, SYN, SYN, rng.getrandbits(8))))))
            return
        body = rng.choice((packet(me, to, 1, b"\x08\0\xf7\xff\0\0\0\0"), packet(me, to, 17, udp(rng.choice((53, 67, 7)), rng.choice((68, rng.randrange(65536))), rng.randbytes(rng.randrange(400)))),
                           packet(me, to, 6, tcp(rng.randrange(65536), 7777, rng.getrandbits(32), 0, SYN, options=rng.choice((b"\x02\x04\x05\xb4", b"\x02\0\0\0", b"\x02\xff\x01\x01", b"\x01\x02\x04\x05"))))))
        if dice < 0.8:                                  # something in it changes
            body = bytearray(body)
            for _ in range(rng.choice((1, 1, 2, 6))):
                body[rng.randrange(len(body))] = rng.getrandbits(8)
            if rng.random() < 0.6:
                body[10:12] = b"\0\0"
                body[10:12] = struct.pack(">H", checksum(bytes(body[:20])))
            if rng.random() < 0.2:
                del body[rng.randrange(len(body)):]
            # Nobody believes a neighbour that is not one, but our own people must not be impersonated: IP has no protection against that.
            if bytes(body[12:15]) == NET and len(body) > 15 and body[15] < 200:
                body[15] = 201
            self.frame(bytes(body), rng.choice((0x0800, 0x0800, 0x86DD, 5)))
        else:
            self.frame(rng.randbytes(rng.randrange(1, 1500)), rng.choice((0x0800, 0x86DD, rng.randrange(1501, 65536))) if rng.random() < 0.9 else 0x8100)

    def call(self, port: int, most: int = 30000) -> "Neighbour":
        """Somebody new calls the guest."""
        rng = self.dice()
        while True:
            key = (NET + bytes([rng.randrange(100, 200)]), rng.randrange(1024, 65536), port)
            if key not in self.people:
                break
        n = Neighbour(self, *key, most=most)
        n.start()
        return n


class Crowd:
    """Neighbours who keep calling: how_many at a time."""

    def __init__(self, town: Town, ports, how_many: int):
        self.town, self.ports, self.how_many, self.running = town, ports, how_many, True
        self.people: list[Neighbour] = []
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self) -> None:
        rng = self.town.dice()
        while self.running and self.town.running:
            self.people = [n for n in self.people if n.is_alive()]
            if len(self.people) < self.how_many and self.town.guest:
                self.people.append(self.town.call(rng.choice(self.ports)))
            time.sleep(0.05)

    def stop(self, patience: float = 20) -> None:
        self.running = False
        self.thread.join(2)
        end = time.monotonic() + patience
        for n in self.people:
            n.join(max(0.0, end - time.monotonic()))


# ---- one conversation ----
class Neighbour(threading.Thread):
    """One TCP connection, as client or as server, speaking the language of lab_net.c.

    Positions are counted from the first byte of data in each direction. "out" is all we have to say so far, "end" is
    where our FIN stands. What the guest may send is bounded by "edge", the furthest that we have ever allowed."""

    def __init__(self, town: Town, addr: bytes, port: int, guest_port: int, syn: bytes | None = None, most: int = 30000):
        super().__init__(daemon=True)
        self.town, self.addr, self.port, self.guest_port, self.guest = town, addr, port, guest_port, town.guest
        self.random = rng = town.dice()
        self.inbox: queue.Queue = queue.Queue()
        self.caller, self.outcome, self.reset = syn is None, "", False
        self.iss = rng.choice((rng.getrandbits(32), WORD - rng.randrange(1, 40000)))        # half of them pass zero on the way
        self.irs, self.their_mss, self.mss = None, 536, rng.choice((None, 536, 900, 1460, 1460))
        self.out, self.end, self.acked, self.said = bytearray(), None, 0, 0     # acked: confirmed by the guest; said: furthest we ever sent
        self.limit = 0                                  # furthest that the guest allows us to send
        self.got, self.fin_at, self.their_end, self.pieces = 0, None, None, {}      # their FIN: where it stands, and the same once all before it is here
        self.buffer = rng.choice((600, 3000, 16000, 65000))
        self.edge = self.buffer                         # furthest that we allow the guest to send
        self.loss = rng.choice((0, 0, 0.03, 0.15))
        self.rude = rng.random() < 0.5                  # strangers interfere with this connection
        self.generous = rng.random() < 0.5
        self.vanish_at = rng.randrange(rng.choice((1, 3000, 40000))) if rng.random() < town.vanish else None
        self.closed_until = 0.0
        self.owe_ack, self.last_ack, self.last_edge, self.last_news, self.last_question = False, -1, 0, time.monotonic(), 0.0
        self.head, self.want, self.op, self.next_call = b"", b"", 0, 0.0
        if self.caller:
            self.op, up, down = rng.choice((0, FINISH, FINISH, FINISH | SLOW, MUTE, BREAK, EARLY)), rng.randrange(rng.choice((100, 3000, most))), rng.randrange(rng.choice((100, 3000, most)))
            key = rng.getrandbits(64)
            self.out += HEAD.pack(MAGIC, self.op, key, up, down) + content.pattern(key, up)
            self.want = content.pattern(key + 1 & content.MASK, down) + struct.pack("<I", up) + b"DONE"
            self.end = len(self.out) if self.op & FINISH else None
        else:
            self.inbox.put(syn)
        town.people[(addr, port, guest_port)] = self

    def __str__(self) -> str:
        return f"port {self.port} of {self.addr[3]} {'to' if self.caller else 'from'} {self.guest_port}, what to do {self.op}, loss {self.loss}, {len(self.out)} bytes out (end {self.end}, sent {self.said}, confirmed {self.acked}, allowed {self.limit}), " \
               f"{len(self.want)} bytes in (got {self.got}, end {self.their_end}, allowed {self.edge})"

    # ---- segments ----
    def send(self, seq: int, flags: int, data: bytes = b"", ack: int | None = None, window: int | None = None) -> None:
        if self.random.random() < self.loss:
            return
        options = b"" if not flags & SYN or self.mss is None else struct.pack(">BBH", 2, 4, self.mss)
        if window is None:
            window = max(0, min(65535, self.edge - self.got))
        ack = self.got if ack is None else ack
        self.town.ip(self.addr, 6, tcp(self.port, self.guest_port, self.iss + (0 if flags & SYN else 1) + seq,
                                       0 if self.irs is None else self.irs + 1 + ack + (self.their_end is not None and ack == self.their_end), flags, data, window, options), self.guest)

    def acknowledge(self) -> None:
        self.owe_ack = False
        self.send(self.said if self.last_ack >= 0 and self.random.random() < 0.8 else self.acked, ACK)

    def take(self, d: bytes) -> None:
        _, _, seq, ack, offset, flags, window = struct.unpack(">HHIIBBH", d[:16])
        options, data = d[20:(offset >> 4) * 4], d[(offset >> 4) * 4:]
        if flags & SYN:
            if self.caller and (not flags & ACK or ack != (self.iss + 1) % WORD):
                if self.irs is None:
                    raise Wrong("the guest answered a call with a wrong number")
                return                                  # the conversation is over for the guest, and it believed a stranger's new call
            if self.irs is not None and seq != self.irs:
                if not self.caller:
                    raise Wrong("the guest began the same connection twice")
                self.acknowledge()                      # two calls, one answered from memory and one with a cookie: the first counts
                return
            self.their_mss = struct.unpack(">H", options[2:4])[0] if options[:2] == b"\x02\x04" else 536
            self.irs, self.limit = seq, max(self.limit, window)
            if self.caller:
                self.owe_ack = True
            else:
                self.send(0, SYN | ACK)
            return
        if self.irs is None:
            if flags & RST and flags & ACK and ack == (self.iss + 1) % WORD:
                self.outcome = "refused"
                return
            raise Wrong("the guest sent data before the connection began")
        at = (seq - self.irs - 1 - self.got + WORD // 2) % WORD - WORD // 2 + self.got
        confirmed = (ack - self.iss - 1 - self.acked + WORD // 2) % WORD - WORD // 2 + self.acked
        if flags & RST:
            if at == self.got + (self.their_end is not None):
                self.reset = True
            elif self.got <= at <= self.edge:           # could be a forgery: only the exact position counts, so ask
                self.acknowledge()
            return
        if not flags & ACK:
            raise Wrong(f"the guest sent a segment without ACK, flags {flags:02x}")
        if confirmed > self.said:
            raise Wrong(f"the guest confirmed {confirmed} bytes, but only {self.said} were sent")
        if confirmed < self.last_ack:
            raise Wrong(f"the guest took back a confirmation: {self.last_ack}, then {confirmed}")
        if confirmed + window < self.last_edge and self.end is None:
            raise Wrong(f"the guest took back room that it had promised: {self.last_edge}, then {confirmed + window}")
        self.last_ack, self.last_edge = confirmed, max(self.last_edge, confirmed + window)
        if confirmed > self.acked:
            self.acked, self.last_news = confirmed, time.monotonic()
        self.limit = max(self.limit, confirmed + window)
        if len(data) > max(self.mss or 536, 536):
            raise Wrong(f"the guest sent {len(data)} bytes in one segment, but {self.mss} is the most")
        if data and at + len(data) > self.edge and not (len(data) == 1 and at <= self.edge):       # one byte asks whether there is room again
            raise Wrong(f"the guest sent up to {at + len(data)}, but only {self.edge} was allowed")
        if data and self.want and at >= len(self.head) and data != self.want[at:at + len(data)]:
            raise Wrong(f"the guest sent wrong data at byte {at} of {len(self.want)}")
        if at + len(data) > self.edge:                  # the byte that asks: some take it, some do not
            if self.generous:
                self.edge = at + len(data)
            else:
                data, flags, self.owe_ack = data[:max(0, self.edge - at)], flags & ~FIN, True
        if data and at + len(data) > self.got:
            self.pieces[at] = max(data, self.pieces.get(at, b""), key=len)
        if data or flags & FIN:
            self.owe_ack = True
        if flags & FIN:
            if self.fin_at not in (None, at + len(data)):
                raise Wrong(f"the guest ended twice, at {self.fin_at} and {at + len(data)}")
            self.fin_at = at + len(data)
            self.pieces.setdefault(self.fin_at, b"")
        self.swallow()

    def swallow(self) -> None:
        news = True
        while news:
            news = False
            for at in sorted(self.pieces):
                data = self.pieces[at]
                if at <= self.got:
                    del self.pieces[at]
                    news = True
                    if fresh := data[self.got - at:]:
                        self.feed(fresh)
                        self.got += len(fresh)
                        self.last_news = time.monotonic()
                    break
        if self.fin_at is not None and self.got == self.fin_at and self.their_end is None:
            self.their_end, self.last_news = self.fin_at, time.monotonic()
            self.finished()
        if time.monotonic() >= self.closed_until:
            self.edge = max(self.edge, self.got + self.buffer)

    # ---- the language of lab_net.c ----
    def feed(self, data: bytes) -> None:
        if not self.caller and len(self.head) < HEAD.size:
            n = HEAD.size - len(self.head)
            self.head, data = self.head + data[:n], data[n:]
            if len(self.head) == HEAD.size:
                magic, self.op, key, self.up, down = HEAD.unpack(self.head)
                if magic != MAGIC or self.op > 31:
                    raise Wrong(f"the guest asked for nonsense: {self.head.hex()}")
                self.want = self.head + content.pattern(key, self.up)
                self.out += content.pattern(key + 1 & content.MASK, down)
                self.quit_at = self.random.randrange(HEAD.size, len(self.want) + 1) if self.op & (BREAK | EARLY) else None
        at = self.got if self.caller else max(self.got, HEAD.size)
        if data != self.want[at:at + len(data)]:
            raise Wrong(f"the guest sent wrong data near byte {at} of {len(self.want)}")
        if not self.caller and len(self.head) == HEAD.size:
            total = at + len(data)
            if self.quit_at is not None and total >= self.quit_at and self.end is None and not self.reset:
                if self.op & BREAK:
                    self.outcome = "broken as asked"
                self.end = len(self.out) if self.op & EARLY else None
            elif total == len(self.want) and not self.op & FINISH and self.end is None:
                self.finish_out()

    def finish_out(self) -> None:
        self.out += struct.pack("<I", self.up) + b"DONE"
        self.end = len(self.out)

    def finished(self) -> None:                         # their FIN has arrived, after everything else
        if self.caller:
            if self.got < len(self.want) and not self.op & (BREAK | EARLY):
                self.outcome = "broken"
            if self.end is None:
                self.end = len(self.out) if self.acked >= len(self.out) or not self.op & (BREAK | EARLY) else self.said
                del self.out[self.end:]
        elif self.got == len(self.want) and self.want and self.op & FINISH and self.end is None:
            self.finish_out()
        elif self.end is None:
            self.outcome = "broken"

    # ---- what we do in between ----
    def act(self) -> None:
        rng, now = self.random, time.monotonic()
        if self.irs is None:
            if self.caller and now >= self.next_call:
                self.send(0, SYN, window=min(65535, self.buffer))
                self.next_call = now + 0.5
            return
        if self.op & MUTE and not self.caller and self.got > len(self.want) // 2 and not self.closed_until:
            self.closed_until = now + rng.uniform(0.3, 2)       # stop reading: the guest's window closes
        last = min(len(self.out), self.limit)
        for _ in range(rng.choice((1, 1, 2, 5))):
            if self.acked >= last:
                break
            # The first bytes go first until the guest has confirmed something. While it answers calls with cookies
            # (net_tcp.c) it keeps nothing, and refuses whatever does not start where the call started.
            a = self.acked if self.last_ack < 0 or rng.random() < 0.5 else rng.randrange(self.acked, last)
            b = min(last, a + rng.choice((1, 7, 100, self.their_mss, self.their_mss, self.their_mss)))
            fin = self.end is not None and b == self.end and rng.random() < 0.7
            self.said = max(self.said, b + fin)
            self.send(a, ACK | PSH | (FIN if fin else 0), bytes(self.out[a:b]))
            self.owe_ack = False
        if self.end is not None and self.acked == self.end and (self.said == self.end or rng.random() < 0.2):      # only the FIN is missing
            self.said = self.end + 1
            self.send(self.end, ACK | FIN)
        if self.rude and self.last_ack >= 0 and rng.random() < 0.1:         # before that, the guest has nothing to compare them with
            self.interfere(rng)
        if self.owe_ack and rng.random() < 0.7:
            self.acknowledge()
            if rng.random() < 0.1:                      # the same answer several times looks like a lost packet
                for _ in range(3):
                    self.acknowledge()
        if now - self.last_news > 3 and now - self.last_question > 1:       # is the guest still there? It must answer, or refuse
            self.last_question = now
            self.send(self.acked - 1, ACK)
        if self.closed_until and now >= self.closed_until and self.edge < self.got + self.buffer:
            self.edge = self.got + self.buffer
            self.acknowledge()

    def interfere(self, rng: random.Random) -> None:
        """Segments for this connection from somebody who cannot see it, or that are nonsense. They must change nothing."""
        # Not where the next byte is expected, which nobody outside can know: that would be a real part of the connection.
        inside = self.said + 1 + rng.randrange(1, 5000)
        beyond = self.limit + 70000 + rng.getrandbits(28)
        seq, ack, flags, data, window, junk = self.said, self.got, ACK, b"", 1, b"!" * rng.randrange(1, 1400)
        kind = rng.randrange(7)
        if kind == 0:
            seq, flags = rng.choice((inside, beyond, self.acked - rng.randrange(1, 70000))), RST
        elif kind == 1 and self.their_end is None:      # after the end, a new call would be welcome
            seq, flags = rng.choice((inside, beyond)), SYN | rng.choice((0, ACK))
        elif kind == 2:                                 # confirms what the guest never sent
            ack, data = self.got + 100000 + rng.getrandbits(28), junk
        elif kind == 3:
            seq, data = beyond, junk
        elif kind == 4:                                 # no ACK: means nothing
            flags, data = rng.choice((0, PSH, FIN, 0x20)), junk
        elif kind == 5:                                 # old data once more
            seq = rng.randrange(self.acked + 1)
            data = bytes(self.out[seq:min(self.acked, seq + self.their_mss)])
        else:                                           # an old confirmation, with a window that is long out of date
            ack = self.got - rng.randrange(70, 30000)
            window = rng.randrange(min(3000, self.edge - ack))
        raw = tcp(self.port, self.guest_port, self.iss + 1 + seq, self.irs + 1 + ack, flags, data, window)
        self.town.ip(self.addr, 6, raw, self.guest)
        self.town.count["interference"] += 1

    def run(self) -> None:
        start = self.last_news
        try:
            while self.town.running and not self.outcome:
                try:
                    segment = self.inbox.get(timeout=self.random.uniform(0.001, 0.015))
                    while segment and not self.outcome:
                        if self.random.random() >= self.loss:
                            self.take(segment)
                        segment = self.inbox.get_nowait()
                except queue.Empty:
                    pass
                asked, complete = self.op & (BREAK | EARLY), self.want and self.got == len(self.want)
                if self.outcome:
                    pass
                elif self.vanish_at is not None and self.got + self.said >= self.vanish_at:
                    self.town.gone.add((self.addr, self.port, self.guest_port))
                    self.outcome = "vanished"
                elif self.reset:
                    self.outcome = "whole" if asked or (complete and self.their_end is not None) else "broken"
                elif self.guest != self.town.guest:
                    self.outcome = "moved"
                elif self.their_end is not None and self.end is not None and self.acked > self.end:
                    self.outcome = "whole" if asked or complete else "broken"
                elif time.monotonic() - self.last_news > 45 or time.monotonic() - start > 150:
                    self.outcome = "stuck"
                else:
                    self.act()
            if self.outcome in ("broken", "stuck"):
                self.town.notes.append(f"{time.monotonic() - self.town.began:.1f} s: {self.outcome} after {time.monotonic() - start:.1f} s: {self}\n")
                if self.town.strict:
                    raise Wrong(f"a conversation was {self.outcome} for no reason: {self}")
            if self.outcome == "broken as asked" or self.outcome == "stuck":
                self.loss = 0
                self.send(self.said, RST | ACK)
                self.outcome = self.outcome if self.outcome == "stuck" else "whole"
            elif self.outcome == "whole":               # stay for a moment: the guest may ask again
                self.loss = 0
                self.linger()
        except Wrong as error:
            self.outcome = "wrong"
            self.town.complain(f"{error} (port {self.port} of {self.addr[3]}, {'our call' if self.caller else 'its call'})")
        except Exception as error:                      # a mistake in here must not look like silence
            self.outcome = "wrong"
            self.town.complain(f"the laboratory itself failed: {type(error).__name__}: {error}")
        self.town.count[self.outcome or "cut short"] += 1
        self.town.people.pop((self.addr, self.port, self.guest_port), None)

    def linger(self) -> None:
        self.acknowledge()
        quiet = time.monotonic() + 1.0
        while self.town.running and time.monotonic() < quiet:
            try:
                segment = self.inbox.get(timeout=0.1)
            except queue.Empty:
                continue
            if segment and not segment[13] & RST:
                self.acknowledge()
