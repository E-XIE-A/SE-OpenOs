"""A virtual disk that misbehaves on command: a small NBD server that QEMU uses as the guest's disk.

One connection, one request at a time. It keeps a log of writes and flushes, so that a power cut can
be placed anywhere afterwards. It listens on 127.0.0.1 only.
"""
from __future__ import annotations
import socket
import struct
import threading
import time

READ, WRITE, DISCONNECT, FLUSH = 0, 1, 2, 3
NAMES = {READ: "read", WRITE: "write", FLUSH: "flush"}
EIO, ENOSPC = 5, 28
_OPTION = 0x49484156454F5054
_REPLY = 0x3E889045565A9


class FaultDisk:
    """plan(kind, number, offset, length) decides about each request; number counts from 0 for each kind.
    It returns None, ("error", errno), ("delay", seconds), ("short", bytes, errno) or ("vanish",)."""

    def __init__(self, data: bytes, plan=None):
        self.base = bytes(data)
        self.data = bytearray(data)
        self.plan = plan
        self.log: list[tuple] = []
        self.faults: list[str] = []                     # what really happened
        self.count = {"read": 0, "write": 0, "flush": 0}
        self.gone = False
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.address = f"nbd:127.0.0.1:{self.listener.getsockname()[1]}"
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.gone = True
        self.listener.close()

    def _serve(self) -> None:
        while not self.gone:
            try:
                sock, _ = self.listener.accept()
            except OSError:
                return
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            with sock, sock.makefile("rb") as stream:
                try:
                    if self._greet(sock, stream):
                        self._requests(sock, stream)
                except (OSError, EOFError, struct.error):
                    pass                                # QEMU was killed; that is part of the test

    @staticmethod
    def _take(stream, n: int) -> bytes:
        data = stream.read(n)
        if len(data) != n:
            raise EOFError
        return data

    def _greet(self, sock, stream) -> bool:
        flags = 1 | 4                                   # has flags, can flush
        sock.sendall(struct.pack(">8sQH", b"NBDMAGIC", _OPTION, 3))
        client = struct.unpack(">I", self._take(stream, 4))[0]
        while True:
            _, option, length = struct.unpack(">QII", self._take(stream, 16))
            self._take(stream, length)

            def reply(kind, body=b""):
                sock.sendall(struct.pack(">QIII", _REPLY, option, kind, len(body)) + body)
            if option == 1:                             # old way to choose the export
                sock.sendall(struct.pack(">QH", len(self.data), flags) + (b"" if client & 2 else bytes(124)))
                return True
            if option in (6, 7):                        # info, go
                reply(3, struct.pack(">HQH", 0, len(self.data), flags))
                reply(1)
                if option == 7:
                    return True
            elif option == 2:
                reply(1)
                return False
            else:
                reply(0x80000001)                       # not supported

    def _requests(self, sock, stream) -> None:
        while True:
            magic, _, kind, handle, offset, length = struct.unpack(">IHHQQI", self._take(stream, 28))
            if magic != 0x25609513 or kind == DISCONNECT:
                return
            body = self._take(stream, length) if kind == WRITE else b""
            error = 0
            if kind not in NAMES or offset + length > len(self.data):
                error, fault = 22, None
            else:
                name = NAMES[kind]
                number, self.count[name] = self.count[name], self.count[name] + 1
                fault = self.plan and self.plan(name, number, offset, length)
            if fault:
                self.faults.append(f"{fault[0]} at {name} {number}" + (f" ({fault[1]})" if len(fault) > 1 else ""))
                if fault[0] == "vanish":
                    self.gone = True
                    self.listener.close()
                    return
                if fault[0] == "delay":
                    time.sleep(fault[1])
                elif fault[0] == "error":
                    error, body = fault[1], b""
                elif fault[0] == "short":
                    body, error = body[:fault[1]], fault[2]
            if kind == WRITE and body:
                self.data[offset:offset + len(body)] = body
                self.log.append(("write", offset, body))
            if kind == FLUSH and not error:
                self.log.append(("flush",))
            answer = struct.pack(">IIQ", 0x67446698, error, handle)
            sock.sendall(answer + (bytes(self.data[offset:offset + length]) if kind == READ and not error else b""))
