#!/usr/bin/env python3
"""Sign programs for SE OpenOS. The file format is described in kernel/perm_sign.c.

  sign.py keygen  [KEYFILE]                     make a new private key (default: keys/developer.key)
  sign.py public  [KEYFILE]                     print its public key, for: make PERM_TRUSTED_KEY=...
  sign.py sign    IN OUT --name NAME [options]  sign a program (see sign.py sign --help)
  sign.py verify  FILE --public HEX             check a signature
  sign.py show    FILE                          print the manifest; does NOT check the signature
  sign.py strip   IN OUT                        remove the signature

THIS IS A SLOW REFERENCE VERSION of Ed25519 in plain Python. It gives correct signatures, but it
takes longer for some secret numbers than for others. Somebody who can measure that precisely
could work out the key. Sign only on your own computer, never on a shared one or as a service.
A private key file is readable only by you and must never be committed or sent to anybody.
"""
from __future__ import annotations
import argparse
import hashlib
import os
import secrets
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_KEY = ROOT / "keys" / "developer.key"
KEY_HEADER = "SE OpenOS PRIVATE signing key. Never commit or share this file."
MAGIC, SIZE, SIGNATURE_AT = b"SEOSIGN1", 512, 448
LABEL = b"SE OpenOS signed program v1".ljust(32, b"\0")
HEAD = struct.Struct("<8sIIQIIII32sQ8s8x")
PATH = struct.Struct("<64sI4x")
BITS = {"files-read": 1, "files-write": 2, "spawn": 4, "console": 8, "screen": 16, "network": 32, "inspect": 64, "system": 128}
UNLIMITED = 0xFFFFFFFF


class SignError(Exception):
    pass


# ---- Ed25519 (RFC 8032) ----
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, -1, P) % P
I = pow(2, (P - 1) // 4, P)


def _recover_x(y: int, sign: int):
    if y >= P:
        return None
    x2 = (y * y - 1) * pow(D * y * y + 1, -1, P) % P
    x = pow(x2, (P + 3) // 8, P)
    if (x * x - x2) % P:
        x = x * I % P
    if (x * x - x2) % P or (not x and sign):
        return None
    return P - x if x & 1 != sign else x


def _add(p, q):
    a, b = (p[1] - p[0]) * (q[1] - q[0]) % P, (p[1] + p[0]) * (q[1] + q[0]) % P
    c, d = 2 * p[3] * q[3] * D % P, 2 * p[2] * q[2] % P
    e, f, g, h = b - a, d - c, d + c, b + a
    return e * f % P, g * h % P, f * g % P, e * h % P


def _multiply(n: int, p):
    r = (0, 1, 1, 0)
    while n:
        if n & 1:
            r = _add(r, p)
        p = _add(p, p)
        n >>= 1
    return r


_BY = 4 * pow(5, -1, P) % P
_BX = _recover_x(_BY, 0)
BASE = (_BX, _BY, 1, _BX * _BY % P)


def _encode(p) -> bytes:
    z = pow(p[2], -1, P)
    return (p[1] * z % P | (p[0] * z % P & 1) << 255).to_bytes(32, "little")


def _decode(raw: bytes):
    n = int.from_bytes(raw, "little")
    y, sign = n & (1 << 255) - 1, n >> 255
    x = _recover_x(y, sign)
    return None if x is None else (x, y, 1, x * y % P)


def _hash(*parts: bytes) -> int:
    return int.from_bytes(hashlib.sha512(b"".join(parts)).digest(), "little")


def _expand(seed: bytes):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little") & (1 << 254) - 8 | 1 << 254
    return a, h[32:]


def public_key(seed: bytes) -> bytes:
    return _encode(_multiply(_expand(seed)[0], BASE))


def ed25519_sign(seed: bytes, message: bytes) -> bytes:
    a, prefix = _expand(seed)
    key = _encode(_multiply(a, BASE))
    r = _hash(prefix, message) % L
    first = _encode(_multiply(r, BASE))
    return first + ((r + _hash(first, key, message) * a) % L).to_bytes(32, "little")


def ed25519_verify(key: bytes, message: bytes, signature: bytes) -> bool:
    """As strict as the kernel: S below the order, one encoding per point, no small-order keys."""
    if len(signature) != 64 or len(key) != 32:
        return False
    a, s = _decode(key), int.from_bytes(signature[32:], "little")
    if a is None or s >= L:
        return False
    x, y, z, _ = _multiply(8, a)
    if not x % P and not (y - z) % P:
        return False
    h = _hash(signature[:32], key, message) % L
    minus_a = (P - a[0], a[1], 1, P - a[3])
    return _encode(_add(_multiply(s, BASE), _multiply(h, minus_a))) == signature[:32]


# ---- manifest and file ----
def text(value: str, size: int, what: str) -> bytes:
    raw = value.encode("utf-8", "replace")
    if not 0 < len(raw) < size or not all(33 <= c < 127 for c in raw):
        raise SignError(f"{what} must be 1 to {size - 1} plain characters without spaces: {value!r}")
    return raw.ljust(size, b"\0")


def path_ok(path: str) -> bool:
    parts = path[1:].split("/") if path != "/" else []
    return path.startswith("/") and all(p and p not in (".", "..") and len(p) < 32 for p in parts)


def footer(program: bytes, key: bytes, name: str, bits: int, paths=(), open_files=0, disk_kib=0, version=1) -> bytes:
    """The 448 bytes before the signature. paths: (path, rights) with rights 1 = read, 2 = write, 3 = both."""
    if len(paths) > 4:
        raise SignError("at most 4 paths")
    for number in (open_files, disk_kib):
        if not 0 <= number <= UNLIMITED:
            raise SignError("a limit is out of range")
    if not 0 <= version < 1 << 64:
        raise SignError("the version is out of range")
    out = HEAD.pack(MAGIC, 1, SIZE, len(program), bits, len(paths), open_files, disk_kib, text(name, 32, "the name"), version,
                    hashlib.sha256(key).digest()[:8])
    for path, rights in paths:
        if not path_ok(path):
            raise SignError(f"bad path {path!r}")
        if not rights or rights & ~3 or rights & ~bits:
            raise SignError(f"{path}: ask for files-read or files-write too")
        out += PATH.pack(text(path, 64, "a path"), rights)
    return out.ljust(SIGNATURE_AT, b"\0")


def split(data: bytes):
    """(program, footer) or (data, None)."""
    if len(data) >= SIZE and data[-SIZE:][:8] == MAGIC:
        return data[:-SIZE], data[-SIZE:]
    return data, None


def signed_message(data_before_signature: bytes) -> bytes:
    return LABEL + hashlib.sha256(data_before_signature).digest()


def sign(program: bytes, seed: bytes, name: str, bits: int, **more) -> bytes:
    if program[:4] != b"\x7fELF":
        raise SignError("the input is not a program (ELF file)")
    if split(program)[1]:
        raise SignError("the input is already signed; use 'strip' first")
    data = program + footer(program, public_key(seed), name, bits, **more)
    return data + ed25519_sign(seed, signed_message(data))


def verify(data: bytes, key: bytes) -> bool:
    program, foot = split(data)
    if not foot or foot[80:88] != hashlib.sha256(key).digest()[:8] or struct.unpack_from("<Q", foot, 16)[0] != len(program):
        return False
    return ed25519_verify(key, signed_message(data[:-64]), data[-64:])


def describe(data: bytes) -> str:
    program, foot = split(data)
    if not foot:
        return "not signed"
    _, form, _, size, bits, count, files, disk, name, version, key_id = HEAD.unpack_from(foot)
    lines = [f"name {name.rstrip(bytes(1)).decode('ascii', 'replace')!r}, version {version}, {size} bytes, key id {key_id.hex()}, format {form}",
             "permissions: " + (" ".join(n for n, b in BITS.items() if bits & b) or "none"),
             f"open files: {files}, disk space: " + ("no limit" if disk == UNLIMITED else f"{disk} KiB")]
    for i in range(min(count, 4)):
        path, rights = PATH.unpack_from(foot, 96 + 72 * i)
        lines.append(f"path {'r' * (rights & 1)}{'w' * (rights >> 1 & 1)}:{path.rstrip(bytes(1)).decode('ascii', 'replace')}")
    return "\n".join(lines)


# ---- key files ----
def write_key(path: Path) -> bytes:
    """Refuses to replace a key, and to put one where git would pick it up."""
    path = path.absolute()
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    try:
        inside = subprocess.run(["git", "-C", str(path.parent), "rev-parse", "--is-inside-work-tree"], capture_output=True)
        if inside.returncode == 0 and subprocess.run(["git", "-C", str(path.parent), "check-ignore", "-q", str(path)]).returncode != 0:
            raise SignError(f"{path} is inside a git repository and not ignored: it could be committed by accident")
    except FileNotFoundError:
        pass                                            # no git, so nothing can be committed
    seed = secrets.token_bytes(32)
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w", encoding="ascii") as f:
        f.write(f"{KEY_HEADER}\n{seed.hex()}\n")
    return seed


def read_key(path: Path) -> bytes:
    lines = path.read_text(encoding="ascii", errors="replace").split("\n")
    try:
        seed = bytes.fromhex(lines[1]) if lines[0] == KEY_HEADER else b""
    except (IndexError, ValueError):
        seed = b""
    if len(seed) != 32:
        raise SignError(f"{path} is not a signing key")
    return seed


def parse_bits(value: str) -> int:
    bits = 0
    for name in filter(None, value.split(",")):
        if name not in BITS:
            raise SignError(f"unknown permission {name!r}; choose from {', '.join(BITS)}")
        bits |= BITS[name]
    return bits


def parse_path(value: str):
    rights, _, path = value.partition(":")
    if rights not in ("r", "w", "rw"):
        raise SignError(f"write paths as r:/dir, w:/dir or rw:/dir, not {value!r}")
    return path, ("r" in rights) + 2 * ("w" in rights)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("keygen", "public"):
        sub.add_parser(name).add_argument("keyfile", nargs="?", type=Path, default=DEFAULT_KEY)
    p = sub.add_parser("sign")
    p.add_argument("input", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--name", required=True, help="shown in the process list")
    p.add_argument("--key", type=Path, default=DEFAULT_KEY)
    p.add_argument("--allow", default="console", help="comma-separated: " + ", ".join(BITS) + " (default: console)")
    p.add_argument("--path", action="append", default=[], help="r:/dir, w:/dir or rw:/dir; up to 4 times")
    p.add_argument("--open-files", type=int, help="open at one time, by it and the programs it starts (default: 8 with --path, otherwise 0)")
    p.add_argument("--disk-kib", type=int, default=0, help="how much fuller it may make the disk (default: 0); -1 = no limit")
    p.add_argument("--version", type=int, default=1)
    p = sub.add_parser("verify")
    p.add_argument("input", type=Path)
    p.add_argument("--public", required=True)
    sub.add_parser("show").add_argument("input", type=Path)
    p = sub.add_parser("strip")
    p.add_argument("input", type=Path)
    p.add_argument("output", type=Path)
    o = parser.parse_args(argv)
    try:
        if o.command == "keygen":
            seed = write_key(o.keyfile)
            print(f"Private key: {o.keyfile}  (keep it secret, keep a backup)\nPublic key:  {public_key(seed).hex()}")
        elif o.command == "public":
            print(public_key(read_key(o.keyfile)).hex())
        elif o.command == "sign":
            data = sign(o.input.read_bytes(), read_key(o.key), o.name, parse_bits(o.allow), paths=[parse_path(p) for p in o.path],
                        open_files=(8 if o.path else 0) if o.open_files is None else o.open_files, disk_kib=UNLIMITED if o.disk_kib == -1 else o.disk_kib, version=o.version)
            o.output.write_bytes(data)
            print(describe(data))
        elif o.command == "verify":
            try:
                key = bytes.fromhex(o.public)
            except ValueError:
                key = b""
            if len(key) != 32:
                raise SignError("a public key has 64 hexadecimal digits")
            data = o.input.read_bytes()
            good = verify(data, key)
            print("GOOD signature\n" + describe(data) if good else "BAD: not signed by this key, or changed")
            return 0 if good else 1
        elif o.command == "show":
            print(describe(o.input.read_bytes()) + "\n(signature not checked)")
        else:
            o.output.write_bytes(split(o.input.read_bytes())[0])
        return 0
    except (SignError, OSError) as error:
        print(f"sign: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
