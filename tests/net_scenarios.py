"""Network scenarios for run_kernel_qemu.py. Everything stays on this computer: servers and forwarded
ports are on 127.0.0.1 only, and no scenario needs the internet.

Three kinds of network:
  Slirp   QEMU's user network, as in --interactive. The guest reaches our servers through 10.0.2.2.
  Lossy   the same, but every packet passes a relay that drops, repeats, delays and damages some.
  Wire    a network cable to a small, partly hostile network written here: DHCP, ARP, DNS, ping, TCP.
"""
from __future__ import annotations
import http.client
import http.server
import random
import select
import socket
import struct
import subprocess
import sys
import threading
import time

LEGACY = ["-global", "virtio-mmio.force-legacy=false"]
CARD = ["-device", "virtio-net-device,netdev=net0"] + LEGACY
# QEMU for Windows does not tell the guest that a port of this computer is closed, so the call ends without an answer.
# That a closed port is reported at once is tested on every system by 'nettest refused', inside the guest.
CLOSED = "10.0.2.2: (connection refused|no answer)" if sys.platform == "win32" else "10.0.2.2: connection refused"
USER_NETWORK = ["-netdev", "user,id=net0"] + CARD       # no port of this computer leads to the guest


def pattern(seed: int, n: int) -> bytes:
    """The same bytes as fill() in kernel/user/nettest.c."""
    out = bytearray(n)
    for i in range(n):
        seed = (seed * 1103515245 + 12345) & 0xffffffff
        out[i] = seed >> 16 & 0xff
    return bytes(out)


BIG = pattern(1, 3_000_000)
PAGE = pattern(9, 100_000)


# ---- servers on 127.0.0.1 ----
class Servers:
    """get/put/many over TCP, echo over UDP, and web pages."""

    def __init__(self):
        self.threads: list[threading.Thread] = []
        self.sockets: list[socket.socket] = []
        self.seen = 0
        self.values = dict(GET=self.tcp(self.get), PUT=self.tcp(self.put), MANY=self.tcp(self.many), UDP=self.udp(), WEB=self.web(),
                           ODD=self.tcp(self.odd), QUIET=self.tcp(self.quiet), CLOSED=self.closed())

    def tcp(self, handle) -> int:
        server = socket.create_server(("127.0.0.1", 0), backlog=64)
        self.sockets.append(server)

        def client(conn):
            with conn:
                conn.settimeout(60)
                try:
                    handle(conn)
                except OSError:
                    pass

        def loop():
            while True:
                try:
                    conn, _ = server.accept()
                except OSError:
                    return
                self.seen += 1
                threading.Thread(target=client, args=(conn,), daemon=True).start()
        threading.Thread(target=loop, daemon=True).start()
        return server.getsockname()[1]

    @staticmethod
    def get(conn):
        conn.sendall(BIG)

    @staticmethod
    def put(conn):
        data = bytearray()
        while chunk := conn.recv(65536):
            data += chunk
        right = len(data) in (len(BIG), 200000) and data == BIG[:len(data)]
        conn.sendall(b"%s %d bytes\n" % (b"OK" if right else b"WRONG", len(data)))

    @staticmethod
    def quiet(conn):
        while conn.recv(1000):
            pass

    @staticmethod
    def many(conn):
        while len(data := conn.recv(8)) == 8:
            conn.sendall(bytes(255 - b for b in data))

    @staticmethod
    def odd(conn):
        """Web answers that are wrong in different ways; the path chooses."""
        request = conn.recv(1000)
        kind = request.split(b" ")[1].split(b"?")[0]
        answer = {b"/short": b"HTTP/1.0 200 OK\r\nContent-Length: 100\r\n\r\nonly this", b"/noise": pattern(3, 5000), b"/empty": b"",
                  b"/endless": b"HTTP/1.0 200 OK\r\n" + b"X-A: b\r\n" * 5000, b"/long": b"HTTP/1.0 200 OK\r\nContent-Length: 4\r\n\r\nfourMORE",
                  b"/chunks": b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nabcd\r\n0\r\n\r\n",
                  b"/plain": b"HTTP/1.0 200 OK\n\nno length, bare line ends\n",
                  b"/length": b"HTTP/1.0 200 OK\r\nContent-Length: 99999999999999999999999999\r\n\r\n"}[kind]
        for i in range(0, len(answer), 700):
            conn.sendall(answer[i:i + 700])
        conn.shutdown(socket.SHUT_WR)
        while conn.recv(1000):
            pass

    def udp(self) -> int:
        server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        server.bind(("127.0.0.1", 0))
        self.sockets.append(server)

        def loop():
            while True:
                try:
                    data, who = server.recvfrom(2000)
                    if not who:
                        return
                    server.sendto(bytes(255 - b for b in data), who)
                except OSError:
                    return
        threading.Thread(target=loop, daemon=True).start()
        return server.getsockname()[1]

    def web(self) -> int:
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                body = {"/hello": b"hello from the host\n", "/page": PAGE}.get(self.path)
                self.send_response(200 if body else 404)
                body = body or b"nothing here\n"
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.web_server = server
        return server.server_address[1]

    def closed(self) -> int:                                # nobody listens here
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            return probe.getsockname()[1]

    def close(self):
        self.web_server.shutdown()          # only closing its socket would leave its thread running at full speed
        self.web_server.server_close()
        for s in self.sockets:
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()


def free_port(kind=socket.SOCK_STREAM) -> int:
    with socket.socket(socket.AF_INET, kind) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


# ---- networks. Each has args for QEMU, values for {NAMES} in typed lines, and close() -> problems ----
class Slirp:
    def __init__(self, qemu, forward=0, restrict=False):
        self.servers = Servers()
        self.port = free_port() if forward else 0
        net = "user,id=net0" + (f",hostfwd=tcp:127.0.0.1:{self.port}-:{forward}" if forward else "")
        self.args = ["-netdev", net] + CARD
        self.values = dict(self.servers.values)

    def close(self) -> list[str]:
        self.servers.close()
        return []


class Relay(threading.Thread):
    """Two network cables with a bad connection between them."""

    def __init__(self, a, b, seed, drop=0.0, repeat=0.0, delay=0.0, damage=0.0):
        super().__init__(daemon=True)
        self.ends = []
        for own, peer in (a, b):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 21)
            s.bind(("127.0.0.1", own))
            self.ends.append((s, ("127.0.0.1", peer)))
        self.random, self.rates = random.Random(seed), (drop, repeat, delay, damage)
        self.count = dict(passed=0, dropped=0, repeated=0, delayed=0, damaged=0)
        self.running = True

    def run(self):
        later: list[tuple[float, int, bytes]] = []
        socks = [s for s, _ in self.ends]
        while self.running:
            for item in [x for x in later if x[0] <= time.monotonic()]:
                later.remove(item)
                self.send(item[1], item[2])
            for s in select.select(socks, [], [], 0.002 if later else 0.05)[0]:
                try:
                    frame = s.recv(4096)
                except OSError:
                    continue
                to = 1 - socks.index(s)
                drop, repeat, delay, damage = self.rates
                if frame[12:14] != b"\x08\x00" or frame[23] == 17:        # ARP and DHCP pass, so that the test starts at once
                    self.send(to, frame)
                    continue
                if self.random.random() < drop:
                    self.count["dropped"] += 1
                    continue
                if self.random.random() < damage:
                    at = self.random.randrange(14, len(frame))
                    frame = frame[:at] + bytes([frame[at] ^ 1 << self.random.randrange(8)]) + frame[at + 1:]
                    self.count["damaged"] += 1
                if self.random.random() < repeat:
                    self.count["repeated"] += 1
                    self.send(to, frame)
                if self.random.random() < delay:
                    self.count["delayed"] += 1
                    later.append((time.monotonic() + self.random.uniform(0.001, 0.03), to, frame))
                else:
                    self.count["passed"] += 1
                    self.send(to, frame)

    def send(self, end, frame):
        s, peer = self.ends[end]
        try:
            s.sendto(frame, peer)
        except OSError:
            pass


class Lossy:
    """guest - relay - a second QEMU without a guest, which only lends us its user network."""

    def __init__(self, qemu, forward=0, seed=1, **rates):
        self.servers = Servers()
        self.port = free_port() if forward else 0
        guest, ours1, ours2, helper = (free_port(socket.SOCK_DGRAM) for _ in range(4))
        self.relay = Relay((ours1, guest), (ours2, helper), seed, **rates)
        self.relay.start()
        fwd = f",hostfwd=tcp:127.0.0.1:{self.port}-:{forward}" if forward else ""
        self.helper = subprocess.Popen(
            [qemu, "-M", "none", "-nodefaults", "-display", "none", "-monitor", "none", "-serial", "none",
             "-netdev", f"user,id=u{fwd}", "-netdev", "hubport,id=h0,hubid=0,netdev=u",
             "-netdev", f"socket,id=s,udp=127.0.0.1:{ours2},localaddr=127.0.0.1:{helper}", "-netdev", "hubport,id=h1,hubid=0,netdev=s"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.args = ["-netdev", f"socket,id=net0,udp=127.0.0.1:{ours1},localaddr=127.0.0.1:{guest}"] + CARD
        self.values = dict(self.servers.values)

    def close(self) -> list[str]:
        self.helper.kill()
        self.helper.wait()
        self.relay.running = False
        self.relay.join(2)
        self.servers.close()
        for s, _ in self.relay.ends:
            s.close()
        count = self.relay.count
        wanted = [k for k, rate in zip(("dropped", "repeated", "delayed", "damaged"), self.relay.rates) if rate]
        return [f"the bad link did nothing: {count}"] if any(count[k] < 3 for k in wanted) else []


# ---- a small network of our own ----
def checksum(data: bytes) -> int:
    if len(data) % 2:
        data += b"\0"
    total = sum(struct.unpack(f">{len(data) // 2}H", data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return ~total & 0xffff


def ip(text: str) -> bytes:
    return socket.inet_aton(text)


def packet(src: bytes, dst: bytes, protocol: int, body: bytes, fragment=0, ttl=64, head=b"") -> bytes:
    """An IPv4 packet; head replaces the first bytes of a right header, to make a wrong one."""
    if protocol in (6, 17):
        at = 16 if protocol == 6 else 6
        full = checksum(src + dst + struct.pack(">BBH", 0, protocol, len(body)) + body[:at] + b"\0\0" + body[at + 2:])
        body = body[:at] + struct.pack(">H", full or 0xffff) + body[at + 2:]
    h = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(body), 7, fragment, ttl, protocol, 0, src, dst)
    h = h[:10] + struct.pack(">H", checksum(h)) + h[12:]
    return (head + h[len(head):] if head else h) + body


def udp(sport, dport, data) -> bytes:
    return struct.pack(">HHHH", sport, dport, 8 + len(data), 0) + data


def tcp(sport, dport, seq, ack, flags, data=b"", window=65535, options=b"") -> bytes:
    return struct.pack(">HHIIBBHHH", sport, dport, seq & 0xffffffff, ack & 0xffffffff, (20 + len(options)) // 4 << 4, flags, window, 0, 0) + options + data


FIN, SYN, RST, PSH, ACK = 1, 2, 4, 8, 16
ROUTER_MAC, ROUTER = b"\x02\0\0\0\0\x01", ip("192.168.77.1")
GUEST = ip("192.168.77.20")
FAR = ip("93.184.216.34")                                   # "outside": reached through the router; nothing leaves this program


class Wire(threading.Thread):
    def __init__(self, qemu, dhcp="good"):
        super().__init__(daemon=True)
        guest, ours = free_port(socket.SOCK_DGRAM), free_port(socket.SOCK_DGRAM)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 21)
        self.sock.bind(("127.0.0.1", ours))
        self.sock.settimeout(0.05)
        self.peer = ("127.0.0.1", guest)
        self.args = ["-netdev", f"socket,id=net0,udp=127.0.0.1:{ours},localaddr=127.0.0.1:{guest}"] + CARD
        self.values: dict[str, int] = {}
        self.dhcp, self.port = dhcp, 0
        self.guest_mac = b""
        self.running = True
        self.problems: list[str] = []
        self.arp_asked: dict[bytes, int] = {}
        self.log: list[tuple[str, object]] = []
        self.inbox: list[tuple[bytes, bytes]] = []          # TCP segments for the test's own connections
        self.arrived = threading.Condition()
        self.names: list[str] = []
        self.start()

    def close(self) -> list[str]:
        self.running = False
        self.join(2)
        self.sock.close()
        return self.problems

    def frame(self, body: bytes, kind=0x0800, src=ROUTER_MAC, dst=None):
        frame = (dst or self.guest_mac or b"\xff" * 6) + src + struct.pack(">H", kind) + body
        self.raw(frame + bytes(max(0, 60 - len(frame))))

    def raw(self, frame: bytes):
        try:
            self.sock.sendto(frame, self.peer)
        except OSError:
            pass

    def run(self):
        while self.running:
            try:
                frame = self.sock.recv(4096)
            except TimeoutError:
                continue
            except OSError:
                return
            try:
                self.take(frame)
            except Exception as error:                      # a packet we cannot read is the guest's mistake
                self.problems.append(f"the guest sent something odd: {error!r}: {frame[:60].hex()}")

    def take(self, frame: bytes):
        dst, src, kind, body = frame[:6], frame[6:12], frame[12:14], frame[14:]
        self.guest_mac = src
        if kind == b"\x08\x06":
            sender, target = body[14:18], body[24:28]
            if body[6:8] == b"\0\x01" and target != GUEST:
                self.arp_asked[target] = self.arp_asked.get(target, 0) + 1
                if target == ROUTER or target[3] == 30:
                    self.frame(b"\0\x01\x08\0\x06\x04\0\x02" + ROUTER_MAC + target + src + sender, 0x0806)
            elif body[6:8] == b"\0\x02":
                self.log.append(("arp", target))
            return
        if kind != b"\x08\0" or body[0] != 0x45 or checksum(body[:20]):
            raise ValueError("bad IP header")
        size, protocol, a, b = struct.unpack(">H", body[2:4])[0], body[9], body[12:16], body[16:20]
        data = body[20:size]
        if len(data) != size - 20 or size > 1500:
            raise ValueError("bad length")
        if protocol in (6, 17) and checksum(a + b + struct.pack(">BBH", 0, protocol, len(data)) + data):
            raise ValueError("bad checksum")
        if protocol == 1 and checksum(data):
            raise ValueError("bad ICMP checksum")
        if protocol == 1 and data[0] == 8 and b != ip("192.168.77.30"):
            wrong = bytearray(b"\0\0\0\0" + data[4:])       # first an answer to a question nobody asked
            wrong[5] ^= 1
            for reply in (bytes(wrong), b"\0\0\0\0" + data[4:]):
                self.frame(packet(b, a, 1, reply[:2] + struct.pack(">H", checksum(reply)) + reply[4:]))
        elif protocol == 1:
            self.log.append(("icmp", data))
        elif protocol == 17:
            sport, dport = struct.unpack(">HH", data[:4])
            if dport == 67:
                self.serve_dhcp(data[8:])
            elif dport == 53 and b == ROUTER:
                self.serve_dns(sport, data[8:])
            elif dport == 7:
                self.frame(packet(b, a, 17, udp(7, sport, bytes(255 - x for x in data[8:]))))
        elif protocol == 6:
            with self.arrived:
                self.inbox.append((b, data))
                self.arrived.notify_all()

    def serve_dhcp(self, m: bytes):
        options, at = {}, 240
        while m[at] != 255:
            options[m[at]] = m[at + 2:at + 2 + m[at + 1]]
            at += 2 + m[at + 1]
        kind = options[53][0]
        self.log.append(("dhcp", kind))
        if self.dhcp == "silent":
            return
        if kind == 3 and (options.get(54) != ROUTER or options.get(50) != GUEST):
            raise ValueError("DHCP request does not repeat the offer")

        def answer(kind, addr=GUEST, xid=m[4:8], mac=m[28:44], mask=ip("255.255.255.0"), extra=b"", end=b"\xff"):
            o = bytes([53, 1, kind, 54, 4]) + ROUTER + b"\x01\x04" + mask + b"\x03\x04" + ROUTER + b"\x06\x04" + ROUTER + b"\x33\x04\0\0\x0e\x10" + extra + end
            body = b"\x02\x01\x06\0" + xid + bytes(8) + addr + ROUTER + bytes(4) + mac + bytes(192) + b"\x63\x82\x53\x63" + o
            self.frame(packet(ROUTER, b"\xff" * 4, 17, udp(67, 68, body)), dst=b"\xff" * 6)
        reply = 2 if kind == 1 else 5
        if self.dhcp == "hostile":                          # none of these may be believed
            answer(reply, xid=b"evil")
            answer(reply, mac=bytes(16))
            answer(reply, addr=ip("127.0.0.1"))
            answer(reply, addr=ip("224.0.0.5"))
            answer(reply, addr=ip("192.168.77.255"))
            answer(reply, addr=bytes(4))
            answer(reply, mask=bytes(4))
            answer(reply, mask=ip("255.0.255.0"))
            answer(reply, addr=ip("10.9.9.9"), extra=b"\x01\xf0")
            answer(reply, addr=ip("10.9.9.9"), end=b"")
            answer(reply, addr=ip("10.9.9.9"), extra=b"\x01\x01\x01")
        answer(reply)

    def serve_dns(self, sport: int, m: bytes):
        at, labels = 12, []
        while m[at]:
            labels.append(m[at + 1:at + 1 + m[at]].decode())
            at += 1 + m[at]
        name, question = ".".join(labels), m[12:at + 5]
        self.names.append(name)

        def answer(flags=0x8180, records=b"", count=0, ident=m[:2], q=question, src=ROUTER, port=53, to=sport):
            self.frame(packet(src, GUEST, 17, udp(port, to, ident + struct.pack(">HHHHH", flags, 1, count, 0, 0) + q + records)))

        def record(owner, kind, data, cls=1):
            return owner + struct.pack(">HHIH", kind, cls, 60, len(data)) + data
        me, evil = b"\xc0\x0c", ip("6.6.6.6")
        if name in ("good.test", "slow.test"):
            forged = record(me, 1, evil)                    # forged answers, each wrong in one place
            answer(records=forged, count=1, ident=bytes([m[0] ^ 1, m[1]]))
            answer(records=forged, count=1, src=ip("192.168.77.30"))
            answer(records=forged, count=1, port=54)
            answer(records=forged, count=1, q=question.replace(b"test", b"tesu"))
            answer(flags=0x0100, records=forged, count=1)
            answer(records=record(b"\x05other\0", 1, evil), count=2)
            answer(records=b"\xc0\xff" + forged[2:], count=1)
            answer(records=b"\xc0" + bytes([len(question) + 12]) + forged[2:], count=1)      # a pointer to itself
            answer(records=forged[:-2], count=1)
            answer(records=b"", count=65535)
            if name == "slow.test" and self.names.count(name) < 3:
                answer(flags=0x8182)                        # "server failure", twice
                return
            answer(records=record(me, 1, evil, cls=3) + record(me, 16, b"\x03txt") + record(me, 1, FAR), count=3)
        elif name == "alias.test":                          # two links, in the wrong order
            answer(records=record(b"\x01b\xc0" + bytes([12 + 6]), 1, FAR) + record(me, 5, b"\x01b\xc0" + bytes([12 + 6])), count=2)
        elif name == "circle.test":
            answer(records=record(me, 5, b"\x01x\0") + record(b"\x01x\0", 5, me), count=2)
        elif name == "none.test":
            answer(flags=0x8183)

    # ---- a TCP partner made of loose segments ----
    def segment(self, to, match, timeout=5.0):
        """The next segment sent to that address for which match(sport, dport, seq, ack, flags, data) is true."""
        end = time.monotonic() + timeout
        with self.arrived:
            while True:
                for i, (dst, d) in enumerate(self.inbox):
                    sport, dport, seq, ack, offset, flags = struct.unpack(">HHIIBB", d[:14])
                    fields = (sport, dport, seq, ack, flags, d[(offset >> 4) * 4:])
                    if dst == to and match(*fields):
                        del self.inbox[i]
                        return fields
                if not self.arrived.wait(max(0, end - time.monotonic())) and time.monotonic() >= end:
                    return None

    def fetch(self, src: bytes, sport: int, dport: int, request: bytes, timeout=10.0, isn=None) -> bytes | None:
        """A complete, polite client: asks and reads until the end."""
        isn = random.getrandbits(32) if isn is None else isn
        reply, start = None, time.monotonic()
        while not reply:
            if time.monotonic() - start > timeout:
                return None
            self.frame(packet(src, GUEST, 6, tcp(sport, dport, isn, 0, SYN, options=b"\x02\x04\x05\xb4")))
            reply = self.segment(src, lambda s, d, q, a, f, x: d == sport and f & (SYN | ACK) == SYN | ACK, 0.5)
        want, own, out = reply[2] + 1, isn + 1 + len(request), b""
        self.frame(packet(src, GUEST, 6, tcp(sport, dport, isn + 1, want, ACK | PSH, request)))
        while time.monotonic() - start < timeout:
            got = self.segment(src, lambda s, d, q, a, f, x: d == sport and (x or f & (FIN | RST)), 1.0)
            if not got:
                self.frame(packet(src, GUEST, 6, tcp(sport, dport, isn + 1, want, ACK | PSH, request)))
                continue
            if got[4] & RST:
                return None
            if got[2] == want & 0xffffffff:
                out += got[5]
                want += len(got[5]) + (got[4] & FIN)
            self.frame(packet(src, GUEST, 6, tcp(sport, dport, own, want, ACK | (got[4] & FIN))))
            if got[4] & FIN and got[2] + len(got[5]) + 1 & 0xffffffff == want & 0xffffffff:
                return out
        return None


# ---- what the scenarios do from outside while the guest runs ----
def until(condition, seconds=10.0) -> bool:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.02)
    return False


def visit(port, path, method="GET", timeout=20):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    try:
        conn.request(method, path)
        answer = conn.getresponse()
        return answer.status, answer.read()
    finally:
        conn.close()


def visit_patiently(port, path, method="GET"):
    for _ in range(100):
        try:
            return visit(port, path, method)
        except (ConnectionError, http.client.HTTPException, TimeoutError):
            time.sleep(0.1)
    return None, b""


def guest_serves(net) -> list[str]:
    """Visits the guest's web server from this computer."""
    bad = []
    status, body = visit_patiently(net.port, "/")
    if status != 200 or b"<h1>SE OpenOS</h1>" not in body:
        bad.append(f"front page: {status} {body[:50]!r}")
    for path, method, want in (("/none", "GET", 404), ("/..", "GET", 404), ("/%2e%2e/x", "GET", 404), ("/a//b", "GET", 404), ("/", "POST", 405),
                               ("/", "HEAD", 200), ("/" + "a" * 300, "GET", 414)):
        status, body = visit(net.port, path, method)
        if status != want or (method == "HEAD" and body):
            bad.append(f"{method} {path[:20]}: {status}, not {want}")
    return bad


def guest_serves_files(files):
    def check(net) -> list[str]:
        bad = [] if visit_patiently(net.port, "/")[0] == 200 else ["the server does not answer"]
        for name, content in files:
            status, body = visit(net.port, name.removeprefix("/www"))
            if status != 200 or body != content:
                bad.append(f"{name}: {status}, {len(body)} of {len(content)} bytes, equal: {body == content}")
        return bad
    return check


def crowd(net) -> list[str]:
    """Sixty visitors, twelve at a time, while three others say nothing and one sends a letter now and then for ever."""
    visit_patiently(net.port, "/")
    rude = [socket.create_connection(("127.0.0.1", net.port), timeout=20) for _ in range(4)]
    told = [b""] * 4
    results: list[int | None] = []
    work = list(range(60))

    def waste_time(i):
        rude[i].settimeout(0.5)
        end = time.monotonic() + 40
        try:
            while time.monotonic() < end and not told[i]:
                if i == 3:
                    rude[i].sendall(b"x")
                try:
                    told[i] = rude[i].recv(100)
                except TimeoutError:
                    pass
        except OSError:
            pass

    def visitor():
        while work:
            work.pop()
            try:
                results.append(visit(net.port, "/")[0])
            except (OSError, http.client.HTTPException):
                results.append(None)
    threads = [threading.Thread(target=waste_time, args=(i,)) for i in range(4)] + [threading.Thread(target=visitor) for _ in range(12)]
    for t in threads:
        t.start()
    for t in threads:
        t.join(50)
    for s in rude:
        s.close()
    problems = [f"visitor {i + 1} never finished and was not sent away: {answer!r}" for i, answer in enumerate(told) if b" 408 " not in answer]
    good = results.count(200)
    return problems + ([] if good == 60 else [f"only {good} of 60 visitors were served: {results}"])


def noise(net) -> list[str]:
    """Malformed frames of every kind. The guest must stay alive and answer ordinary requests afterwards."""
    rng = random.Random(5)
    if not until(lambda: net.guest_mac and ("dhcp", 3) in net.log):
        return ["the guest never asked for an address"]
    me = ip("192.168.77.30")
    ping = b"\x08\0\0\0\0\x01\0\x01" + bytes(20)
    ping = ping[:2] + struct.pack(">H", checksum(ping)) + ping[4:]
    good = [packet(me, GUEST, 1, ping), packet(me, GUEST, 17, udp(53, 50000, bytes(30))), packet(me, GUEST, 6, tcp(1000, 8080, 1, 0, SYN, options=b"\x02\x04\x05\xb4")),
            packet(ROUTER, GUEST, 17, udp(67, 68, bytes(300)))]
    for n in range(3000):
        body = bytearray(rng.choice(good))
        for _ in range(rng.choice((0, 1, 1, 2, 5))):
            body[rng.randrange(len(body))] = rng.getrandbits(8)
        if rng.random() < 0.5:                              # a right IP checksum gets it past the first gate
            body[10:12] = b"\0\0"
            body[10:12] = struct.pack(">H", checksum(bytes(body[:20])))
        if rng.random() < 0.2:
            body = body[:rng.randrange(len(body))]
        if rng.random() < 0.05:
            body += rng.randbytes(rng.randrange(1, 2000))
        net.frame(bytes(body), rng.choice((0x0800, 0x0800, 0x0800, 0x0806, 0x86dd, 5)))
        if n % 10 == 0:
            net.raw(rng.randbytes(rng.randrange(1, 1600)))
        if n % 40 == 0:
            time.sleep(0.005)
    # Packets that look right but must be ignored.
    time.sleep(1)
    for _ in range(200):                                    # empties every buffer that the guest gave to its network device
        net.raw(bytes(1500))
    net.log.clear()
    # Eight bytes longer than its frame, with a checksum that is right if the missing bytes are zeros.
    ping_long = b"\x08\0\0\0\0\x07\0\x07" + bytes(range(92))
    ping_long = ping_long[:2] + struct.pack(">H", checksum(ping_long)) + ping_long[4:]
    net.frame(packet(me, GUEST, 1, ping_long + bytes(8))[:-8])
    for body in (packet(me, GUEST, 1, ping, fragment=0x2000), packet(me, GUEST, 1, ping, fragment=5), packet(me, ip("192.168.77.21"), 1, ping),
                 packet(me, ip("192.168.77.255"), 1, ping), packet(ip("127.0.0.1"), GUEST, 1, ping), packet(GUEST, GUEST, 1, ping), packet(me, ip("127.0.0.1"), 1, ping),
                 packet(ip("224.0.0.1"), GUEST, 1, ping), packet(me, GUEST, 1, ping[:4] + b"\x09" + ping[5:])):
        net.frame(body)
    net.frame(b"\0\x01\x08\0\x06\x04\0\x01" + ROUTER_MAC + me + bytes(6) + ip("192.168.77.21"), 0x0806)
    time.sleep(1.2)                                         # also a new second for the guest's limit on answers
    if any(kind != "dhcp" for kind, _ in net.log):
        return [f"the guest answered a packet it should ignore: {net.log[:3]}"]
    net.frame(packet(me, GUEST, 1, ping))
    if not until(lambda: any(kind == "icmp" and data[0] == 0 and data[4:] == ping[4:] for kind, data in net.log), 5):
        return ["no answer to a good ping afterwards"]
    # Limits on answers to strangers.
    net.log.clear()
    for _ in range(1000):
        net.frame(packet(me, GUEST, 1, ping))
    time.sleep(0.5)
    answers = sum(kind == "icmp" for kind, _ in net.log)
    return [] if 100 <= answers <= 600 else [f"{answers} answers to 1000 pings"]


def flood(net) -> list[str]:
    """Calls from thousands of false addresses, while a real visitor wants a page."""
    if not until(lambda: net.fetch(ip("192.168.77.30"), 40000 + random.randrange(9999), 8080, b"GET / HTTP/1.0\r\n\r\n", 3), 15):
        return ["the server does not answer before the flood"]
    stop, sent = threading.Event(), [0]

    def attack():
        rng = random.Random(6)
        while not stop.is_set():
            for _ in range(20):
                source = bytes([rng.randrange(1, 100), rng.getrandbits(8), rng.getrandbits(8), rng.randrange(1, 255)])
                net.frame(packet(source, GUEST, 6, tcp(rng.randrange(1, 65536), 8080, rng.getrandbits(32), 0, SYN)))
                sent[0] += 1
            time.sleep(0.01)
    attacker = threading.Thread(target=attack, daemon=True)
    attacker.start()
    until(lambda: sent[0] > 1000)
    served = 0
    for i in range(10):
        page = net.fetch(ip("192.168.77.30"), 20000 + i, 8080, b"GET / HTTP/1.0\r\n\r\n", 5)
        served += page is not None and b"<h1>SE OpenOS</h1>" in page
    stop.set()
    attacker.join()
    return [] if served >= 9 and sent[0] > 1000 else [f"{served} of 10 visitors served during a flood of {sent[0]} calls"]


def strangers(net) -> list[str]:
    """Segments from someone who cannot see the connection must not end it or add data to it."""
    me, port = ip("192.168.77.30"), 31000
    if not until(lambda: net.fetch(me, 40000 + random.randrange(9999), 8080, b"GET / HTTP/1.0\r\n\r\n", 3), 15):
        return ["the server does not answer"]
    net.frame(packet(me, GUEST, 6, tcp(port, 8080, 1000, 0, SYN)))
    reply = net.segment(me, lambda s, d, q, a, f, x: d == port and f == SYN | ACK)
    if not reply or reply[3] != 1001:
        return [f"no proper answer to a call: {reply}"]
    theirs = reply[2] + 1
    net.frame(packet(me, GUEST, 6, tcp(port, 8080, 1001, theirs, ACK, b"GET / HTTP")))
    bad = []
    net.segment(me, lambda s, d, q, a, f, x: d == port and a == 1011, 3)
    for what, seq, ack, flags, data in (("a reset near the right place", 1500, theirs, RST, b""), ("a second call", 1500, 0, SYN, b""), ("data confirming what was never sent", 1011, theirs + 9999, ACK, b"/9.9\r\n\r\n")):
        net.frame(packet(me, GUEST, 6, tcp(port, 8080, seq, ack, flags, data)))
        answer = net.segment(me, lambda s, d, q, a, f, x: d == port, 3)
        if not answer or answer[4] != ACK or answer[3] != 1011:
            bad.append(f"{what}: {answer}")
    net.frame(packet(me, GUEST, 6, tcp(port, 8080, 1011 + 40000, theirs, RST)))     # outside the window: silence
    if net.segment(me, lambda s, d, q, a, f, x: d == port, 0.5):
        bad.append("a reset outside the window was answered")
    net.frame(packet(me, GUEST, 6, tcp(port, 8080, 1011, theirs, ACK, b"/1.0\r\n\r\n")))
    if not net.segment(me, lambda s, d, q, a, f, x: d == port and b"200 OK" in x, 5):
        bad.append("the connection did not survive")
    net.frame(packet(me, GUEST, 6, tcp(31001, 9, 5, 0, SYN)))
    answer = net.segment(me, lambda s, d, q, a, f, x: d == 31001, 3)
    if not answer or answer[4] != RST | ACK or answer[3] != 6:
        bad.append(f"a closed port: {answer}")
    return bad


def reused(net) -> list[str]:
    """The same own port again, right after the connection ended."""
    me = ip("192.168.77.30")
    until(lambda: net.fetch(me, 40000 + random.randrange(9999), 8080, b"GET / HTTP/1.0\r\n\r\n", 3), 15)
    for i in range(5):
        if not net.fetch(me, 32000, 8080, b"GET / HTTP/1.0\r\n\r\n", 8, 0xffff0000 + i * 100000):      # as real systems do: a later number
            return [f"visit {i + 1} from the same port failed"]
    return []


def later(seconds):
    def wait(net):
        time.sleep(seconds)
        return []
    return wait


def scenarios(scenario, suite, forbid, formatted) -> list[dict]:
    def slirp(**k):
        return lambda qemu: Slirp(qemu, **k)

    def lossy(**k):
        return lambda qemu: Lossy(qemu, **k)

    def wire(**k):
        return lambda qemu: Wire(qemu, **k)
    here, ready = "10.0.2.2", r"\[ok\] network: \w\w:"
    files = [("/www/index.html", b"<p>from the disk</p>"), ("/www/big.bin", PAGE), ("/www/note.txt", b"a note\n"), ("/secret", b"not for visitors")]

    def www(path):
        formatted(3)(path)
        import sefs
        image = sefs.Image.load(path)
        image.mkdir("/www")
        for name, content in files:
            image.write(name, content)
        image.save(path)
    serve = ["run serve 8080 &"]
    return [
        scenario("selftest-net", "test=all", net=slirp(), want=suite + [ready], forbid=forbid),
        scenario("selftest-net-disk-1cpu", "test=all", "128M", 1, net=slirp(), disk=formatted(3), want=suite + [ready, r"\[ok\] disk"], forbid=forbid),
        scenario("net-fetch", net=slirp(), forbid=forbid,
                 send=[f"run fetch http://{here}:{{WEB}}/hello", "net", f"run ping {here} 2", f"run fetch http://{here}:{{WEB}}/none", f"run fetch http://{here}:{{CLOSED}}/",
                       f"run fetch https://{here}/", "run fetch ftp://x/", "run fetch", "run ping 10.0.2.99 1", "run sh", f"fetch http://{here}:{{WEB}}/page | wc", "exit", "run netstat", "off"],
                 want=[ready, r"\nhello from the host\nFinished with status 0", r"address  10\.0\.2\.15\nmask     255\.255\.255\.0\ngateway  10\.0\.2\.2\nnames    10\.0\.2\.3\nlease    \d+ seconds left",
                       r"(10\.0\.2\.2: answer after \d+\.\d ms\n){2}2 of 2 answered", "nothing here\n\nfetch: the server answered 404", CLOSED, "https needs encryption, which this system does not have",
                       r"(usage: fetch http(?s:.*)){2}", r"10\.0\.2\.99: no answer\n0 of 1 answered", r"\| wc\n\d+ \d+ 100000\n", r"address 10\.0\.2\.15", "Shutting down"]),
        scenario("net-odd-answers", net=slirp(), forbid=forbid,
                 send=[f"run fetch http://{here}:{{ODD}}/{kind}" for kind in ("short", "noise", "empty", "endless", "long", "chunks", "plain", "length")]
                 + ["run sh", f"fetch http://{here}:{{ODD}}/noise?" + "x" * 220, "exit 0", "off"],         # as long as a typed line can be
                 want=["only thisfetch: 10.0.2.2: the file is incomplete", "this is not an HTTP answer|endless header", "ends inside its header", "endless header", r"/long\nfourFinished with status 0",
                       "encoding we do not know", r"no length, bare line ends\nFinished with status 0", "impossible length",
                       r"x{220}\nfetch: 10\.0\.2\.2: the answer ends inside its header"]),
        scenario("net-large", net=slirp(), forbid=forbid, send=[f"run nettest get {here} {{GET}} {len(BIG)}", f"run nettest put {here} {{PUT}} {len(BIG)}", "off"],
                 want=[f"got {len(BIG)} bytes, all right", f"partner says: OK {len(BIG)} bytes"]),
        scenario("net-many", net=slirp(), forbid=forbid, send=[f"run nettest many {here} {{MANY}} 300", f"run nettest udp-out {here} {{UDP}} 100", "mem", "off"],
                 want=["many: all answers right", "udp: all answers right"]),
        scenario("net-kill", net=slirp(), forbid=forbid + [r":\d+  (open|calling|listening)\n"],
                 send=["mem", f"run nettest get {here} {{QUIET}} 5", "\x03", f"run fetch http://{here}:{{QUIET}}/", "\x03", "run ping 10.0.2.99 1000", "\x03", "run serve 80", "\x03", later(1), "mem", "ps", "net", "off"],
                 want=[r"(?s)free (\d+) KiB(.*Killed){4}.*free \1 KiB", r"PID.*\nopenos> net"]),
        scenario("net-serve", net=slirp(forward=8080), forbid=forbid + ["no room"], send=serve + [guest_serves, "run serve 8080", "off"], want=["serve: port 8080, plain HTTP", r"serve: visitor 1 from 10\.0\.2\.2", "that port is already in use"]),
        scenario("net-serve-files", net=slirp(forward=8080), disk=www, forbid=forbid, send=serve + [guest_serves_files(files[:3]), "off"], want=["serve: port 8080"]),
        scenario("net-crowd", net=slirp(forward=8080), forbid=forbid, send=["mem"] + serve + [crowd, "kill 1", later(1), "net", "mem", "off"],
                 want=[r"(?s)free (\d+) KiB.*free \1 KiB"], patience=60),
        scenario("net-lossy", net=lossy(drop=0.04, repeat=0.04, delay=0.05, damage=0.02), forbid=forbid, patience=80, limit=200,
                 send=[f"run nettest put {here} {{PUT}} 200000", f"run fetch http://{here}:{{WEB}}/hello", "run sh", f"fetch http://{here}:{{WEB}}/page | wc", f"nettest many {here} {{MANY}} 20", "exit", "net", "off"],
                 want=["partner says: OK 200000 bytes", r"\nhello from the host\nFinished with status 0", r"\| wc\n\d+ \d+ 100000\n", "many: all answers right", r"refused as bad [1-9]\d*, dropped \d+, sent again [1-9]"]),
        scenario("net-lossy-serve", net=lossy(forward=8080, seed=2, drop=0.05, repeat=0.05, delay=0.06, damage=0.05), disk=www, forbid=forbid, patience=80, limit=200,
                 send=serve + [guest_serves_files(files[:3]), "net", "off"], want=["serve: visitor 4", r"sent again [1-9]"]),
        scenario("net-none", send=["net", "run ping 10.0.2.2 1", "run ping 127.0.0.1 1", "run fetch http://10.0.2.2/", "run fetch http://host.test/", "off"],
                 want=[r"\[--\] no network device", "No network device", r"10\.0\.2\.2: no network", r"127\.0\.0\.1: answer after", "fetch: 10.0.2.2: no network", "host.test: no network"], forbid=forbid),
        scenario("net-wire", net=wire(dhcp="hostile"), forbid=forbid + ["6.6.6.6", "10.9.9.9"],
                 send=["run ping good.test 1", "run ping alias.test 1", "run ping none.test 1", "run ping circle.test 1", "run ping 192.168.77.99 1", "run nettest udp-out good.test 7 20", "run ping slow.test 1", "run ping bad..name", "net", "off"],
                 want=[r"(?s)(93\.184\.216\.34: answer after.*){3}", "ping: none.test: no such name", "ping: circle.test: no answer", r"192\.168\.77\.99: no answer", "udp: all answers right", r"bad\.\.name: not a usable", r"address  192\.168\.77\.20", r"gateway  192\.168\.77\.1"]),
        scenario("net-no-dhcp", net=wire(dhcp="silent"), send=["net", "run nettest get 10.1.1.1 80 1", "run ping 127.0.0.1 1", "off"], want=["Still asking for an address", "no network", "1 of 1 answered"], forbid=forbid, patience=40),
        scenario("net-noise", net=wire(), send=[noise, "run ping good.test 1", "net", "off"], want=[r"93\.184\.216\.34: answer after", r"refused as bad [1-9]\d\d"], forbid=forbid),
        scenario("net-syn-flood", net=wire(), send=["mem"] + serve + [flood, "kill 1", later(1), "mem", "mem", "off"],     # the console collects ended programs at a prompt
                 want=[r"(?s)free (\d+) KiB.*free \1 KiB"], forbid=forbid, patience=60),
        scenario("net-strangers", net=wire(), send=serve + [strangers, reused, "off"], want=["serve: visitor"], forbid=forbid, patience=60),
        scenario("net-old-interface", extra=["-netdev", "user,id=net0", "-device", "virtio-net-device,netdev=net0"], send=["net", "off"], want=["old interface, ignored", "no network device"], forbid=forbid),
    ]
