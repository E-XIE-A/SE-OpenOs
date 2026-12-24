"""Signing and crypto tests on the host: tools/sign.py, and the kernel's own code built with memory checks (needs gcc)."""
import hashlib
from math import isqrt
import os
from pathlib import Path
import random
import re
import secrets
import shutil
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sign  # noqa: E402

FUZZ = os.environ.get("PERM_FUZZ", "10000")
ALL = sum(sign.BITS.values())
# RFC 8032, section 7.1, tests 1 to 3: secret key, public key, message, signature.
RFC8032 = [
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
    ("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7", "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"),
]


@pytest.fixture(scope="module")
def harness(tmp_path_factory):
    gcc = shutil.which("gcc")
    if not gcc or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc on Linux")
    program = tmp_path_factory.mktemp("perm") / "fuzz"
    sources = [ROOT / "tests" / "fuzz_perm.c"] + [ROOT / "kernel" / f"{n}.c" for n in ("perm_sha", "perm_chacha", "perm_sign", "fs")]
    subprocess.run([gcc, "-O1", "-g", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-include", "string.h",
                    "-I", str(ROOT / "kernel"), *map(str, sources), "-o", str(program)], check=True, timeout=300)

    def call(*args):
        result = subprocess.run([str(program), *map(str, args)], capture_output=True, text=True, timeout=600)
        assert result.returncode == 0, result.stdout + result.stderr
        return result.stdout.split("\n")[:-1]
    return call


# ---- tables and vectors ----
def numbers(source, name):
    body = re.search(rf"\b{name}\b[^=;]*= *\{{(.*?)\}};", source, re.S)[1]
    return [int(n, 16) for n in re.findall(r"0x([0-9a-f]+)", body)]


def cube_root(n):
    x = 1 << (n.bit_length() // 3 + 1)
    while (y := (2 * x + n // (x * x)) // 3) < x:
        x = y
    return x


def test_constant_tables_follow_from_their_definition():
    primes = [n for n in range(2, 410) if all(n % k for k in range(2, isqrt(n) + 1))]
    sha = (ROOT / "kernel" / "perm_sha.c").read_text()
    assert numbers(sha, "k256") == [cube_root(p << 96) % 2**32 for p in primes[:64]]
    assert numbers(sha, "start256") == [isqrt(p << 64) % 2**32 for p in primes[:8]]
    assert numbers(sha, "k512") == [cube_root(p << 192) % 2**64 for p in primes[:80]]
    assert numbers(sha, "start512") == [isqrt(p << 128) % 2**64 for p in primes[:8]]
    curve = (ROOT / "kernel" / "perm_ed25519.c").read_text()
    p = 2**255 - 19

    def field(name):
        return sum(v << 51 * i for i, v in enumerate(numbers(curve, name)))
    d, x, y = field("curve_d"), field("base_x"), field("base_y")
    assert d * 121666 % p == p - 121665 and field("root_of_minus_1") ** 2 % p == p - 1
    assert y * 5 % p == 4 and (y * y - x * x - 1 - d * x * x * y * y) % p == 0 and x % 2 == 0
    order = re.search(r"order\[4\] = \{(.*?)\}", curve)[1].replace("ul", "").split(",")
    assert sum(int(v, 0) << 64 * i for i, v in enumerate(order)) == 2**252 + 27742317777372353535851937790883648493


def test_hashes_agree_with_python(harness, tmp_path):
    source = random.Random(3)
    for size in [*range(0, 3), *range(54, 66), *range(110, 131), *range(238, 242), 1000, 70001]:
        data = source.randbytes(size)
        (tmp_path / "m").write_bytes(data)
        assert harness("hash", tmp_path / "m") == [hashlib.sha256(data).hexdigest(), hashlib.sha512(data).hexdigest()] * 2, size


def test_chacha20_matches_rfc_8439(harness):
    key, nonce = bytes(range(32)).hex(), "000000090000004a00000000"
    assert harness("chacha", key, 1, nonce) == [
        "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4ed2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e"]
    zero = "76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7da41597c5157488d7724e03fb8d84a376a43b8f41518a11cc387b669b2ee6586"
    assert harness("chacha", "00" * 32, 0, "00" * 12) == [zero]      # appendix A.1, test 1


def test_ed25519_matches_rfc_8032(harness, tmp_path):
    for seed, key, message, signature in RFC8032:
        seed, message = bytes.fromhex(seed), bytes.fromhex(message)
        assert sign.public_key(seed).hex() == key
        assert sign.ed25519_sign(seed, message).hex() == signature
        assert sign.ed25519_verify(bytes.fromhex(key), message, bytes.fromhex(signature))
        (tmp_path / "m").write_bytes(message)
        assert harness("ed25519", key, signature, tmp_path / "m") == ["yes"]


def low_order_keys():
    """All encodings of points of order 1, 2, 4 and 8, including the wrong ones that some code accepts."""
    p, found = sign.P, set()
    for y in range(2, 60):                              # a point times the group order leaves only its small part
        x = sign._recover_x(y, 0)
        if x is not None:
            small = sign._multiply(sign.L, (x, y, 1, x * y % p))
            for k in range(8):
                found.add(sign._encode(sign._multiply(k, small)))
    assert len(found) == 8
    for raw in list(found):
        n = int.from_bytes(raw, "little")
        found.add((n ^ 1 << 255).to_bytes(32, "little"))
        if n % (1 << 255) < 19:
            found.add((n + p).to_bytes(32, "little"))
    return sorted(found)


def test_kernel_and_reference_agree_on_good_and_bad_signatures(harness, tmp_path):
    r = random.Random(4)
    cases = []
    for i in range(150):
        seed, message = r.randbytes(32), r.randbytes(32)
        key, s = sign.public_key(seed), sign.ed25519_sign(seed, message)
        cases.append((key, s, message, True))
        parts = [bytearray(key), bytearray(s), bytearray(message)]
        which = i % 3
        parts[which][r.randrange(len(parts[which]))] ^= 1 << r.randrange(8)
        cases.append((*map(bytes, parts), False))
        second = int.from_bytes(s[32:], "little") + sign.L
        if second < 1 << 256:
            cases.append((key, s[:32] + second.to_bytes(32, "little"), message, False))
        cases.append((key, s[:32] + bytes(32), message, False))
    for key in low_order_keys():
        for first in (key, sign._encode((0, 1, 1, 0))):
            for message in (bytes(32), r.randbytes(32), r.randbytes(32)):
                cases.append((key, first + bytes(32), message, False))
    for y in (sign.P, sign.P + 1, 2**255 - 1, 2):       # not reduced, or not on the curve
        cases.append((y.to_bytes(32, "little"), bytes(64), bytes(32), False))
    (tmp_path / "batch").write_bytes(b"".join(k + s + m for k, s, m, _ in cases))
    kernel = [c == "1" for c in harness("batch", tmp_path / "batch")[0]]
    assert kernel == [good for *_, good in cases]
    assert kernel == [sign.ed25519_verify(k, m, s) for k, s, m, _ in cases]


def test_points_are_decoded_strictly(harness, tmp_path):
    """RFC 8032, 5.1.3. Tested directly, because nobody can make a signature that fits one of the wrong
    encodings: a signature test would pass even if the kernel accepted them."""
    r = random.Random(7)
    numbers = [*range(40), *range(sign.P - 40, 1 << 255), *(r.randrange(sign.P) for _ in range(300))]

    def right(y, negative):
        x2 = (y * y - 1) * pow(sign.D * y * y + 1, -1, sign.P) % sign.P
        square = pow(x2, (sign.P - 1) // 2, sign.P) in (0, 1)
        return y < sign.P and square and not (x2 == 0 and negative)     # reduced, on the curve, no negative zero
    cases = [((y | s << 255).to_bytes(32, "little"), right(y, s)) for y in numbers for s in (0, 1)]
    (tmp_path / "points").write_bytes(b"".join(raw for raw, _ in cases))
    assert harness("points", tmp_path / "points") == ["".join("01"[good] for _, good in cases)]
    assert [sign._decode(raw) is not None for raw, _ in cases] == [good for _, good in cases]
    assert sum(good for _, good in cases) > 300 and any(right(y - sign.P, 0) for y in numbers if y >= sign.P)


def test_reference_agrees_with_openssl():
    """An independent, reviewed implementation, if this computer has one."""
    ed25519 = pytest.importorskip("cryptography.hazmat.primitives.asymmetric.ed25519")
    r = random.Random(5)
    for size in range(40):
        seed, message = r.randbytes(32), r.randbytes(size * 7)
        theirs = ed25519.Ed25519PrivateKey.from_private_bytes(seed)
        assert theirs.sign(message) == sign.ed25519_sign(seed, message)
        theirs.public_key().verify(sign.ed25519_sign(seed, message), message)


# ---- files ----
PROGRAM = b"\x7fELF" + bytes(i * 7 % 256 for i in range(700))


@pytest.fixture(scope="module")
def keys():
    seed = secrets.token_bytes(32)
    return seed, sign.public_key(seed)


def test_kernel_reads_what_the_tool_writes(harness, keys, tmp_path):
    seed, public = keys
    out = tmp_path / "f"

    def kernel(data, key=public):
        out.write_bytes(data)
        return harness("verify", out, key.hex())[0]
    paths = [("/", 1), ("/home/user", 3), ("/log", 2), ("/" + "/".join(["d" * 30] * 2), 1)]
    data = sign.sign(PROGRAM, seed, "my-program", ALL, paths=paths, open_files=7, disk_kib=sign.UNLIMITED, version=2**63 + 5)
    assert sign.verify(data, public)
    assert kernel(data) == f"signed my-program {ALL} 7 {sign.UNLIMITED} {2**63 + 5} " + " ".join(f"{r}:{p}" for p, r in paths)
    assert kernel(sign.sign(PROGRAM, seed, "x", 0)) == "signed x 0 0 0 1"
    assert kernel(PROGRAM).startswith("unsigned") and kernel(b"").startswith("unsigned") and kernel(data[:-1]).startswith("unsigned")
    other = sign.public_key(secrets.token_bytes(32))
    assert kernel(data, other).startswith("unknown-key") and not sign.verify(data, other)
    # A forged key id does not help.
    foot = len(data) - sign.SIZE
    forged = data[:foot + 80] + hashlib.sha256(other).digest()[:8] + data[foot + 88:]
    assert kernel(forged, other).startswith("bad-signature") and kernel(forged).startswith("unknown-key")
    # A signature belongs to one program and one manifest.
    second = sign.sign(PROGRAM + b"!", seed, "my-program", ALL, paths=paths)
    for mixed in (PROGRAM + second[-512:], PROGRAM + b"!" + data[-512:], data[:-64] + second[-64:], second[:-64] + data[-64:]):
        assert not kernel(mixed).startswith("signed") and not sign.verify(mixed, public)


def test_wrong_manifests_are_refused_even_with_a_good_signature(harness, keys, tmp_path):
    """The parser does not rely on the signer: these are all signed with the trusted key."""
    seed, public = keys
    good = PROGRAM + sign.footer(PROGRAM, public, "name", 3, paths=[("/a", 3), ("/b", 1)], open_files=1)
    at = len(PROGRAM)
    changes = {
        "version": (8, struct.pack("<I", 2)), "footer size": (12, struct.pack("<I", 513)), "program size": (16, struct.pack("<Q", at - 1)),
        "huge size": (16, struct.pack("<Q", 2**64 - 1)), "unknown permission": (24, struct.pack("<I", 256 + 3)), "five paths": (28, struct.pack("<I", 5)),
        "4 billion paths": (28, struct.pack("<I", 2**32 - 1)), "hidden second path": (28, struct.pack("<I", 1)), "missing third path": (28, struct.pack("<I", 3)),
        "no name": (40, bytes(32)), "endless name": (40, b"n" * 32), "text after the name": (40, b"na\0e"), "space in the name": (40, b"n me"),
        "zeros 1": (88, b"\1"), "zeros 2": (384, b"\1"), "zeros 3": (447, b"\1"), "relative path": (96, b"a/"), "dot-dot": (96, b"/a/.."),
        "slash at the end": (96, b"/a/"), "double slash": (96, b"//a"), "endless path": (96, b"/a" * 32), "text after the path": (96, b"/\0a"),
        "no rights": (160, bytes(4)), "unknown right": (160, struct.pack("<I", 7)), "path zeros": (164, b"\1"), "right without permission": (24, struct.pack("<I", 1)),
        "long name in a path": (96, b"/" + b"x" * 32),
    }

    def kernel(before):
        (tmp_path / "f").write_bytes(before + sign.ed25519_sign(seed, sign.signed_message(before)))
        return harness("verify", tmp_path / "f", public.hex())[0]
    assert kernel(good).startswith("signed name 3")
    for what, (offset, value) in changes.items():
        changed = bytearray(good)
        changed[at + offset:at + offset + len(value)] = value
        assert kernel(bytes(changed)) == "bad-footer - 0 0 0 0", what
    full = PROGRAM + sign.footer(PROGRAM, public, "name", 1, paths=[(p, 1) for p in ("/a", "/b", "/c", "/d")])
    assert kernel(full).startswith("signed name 1")
    for count in (5, 2**31, 2**32 - 1):                 # more than fit, with every place filled
        assert kernel(full[:at + 28] + struct.pack("<I", count) + full[at + 32:]) == "bad-footer - 0 0 0 0", count
    assert kernel(sign.footer(b"", public, "name", 0)) == "bad-footer - 0 0 0 0"        # no program at all


def test_fuzzed_files(harness, keys, tmp_path):
    seed, public = keys
    (tmp_path / "f").write_bytes(sign.sign(PROGRAM, seed, "name", ALL, paths=[("/a", 3), ("/b/c", 1)], open_files=1))
    output = harness("fuzz", tmp_path / "f", public.hex(), FUZZ)
    assert "no memory errors" in output[0]
    print(output[0])


# ---- the tool ----
def tool(*args, code=0):
    result = subprocess.run([sys.executable, str(ROOT / "tools" / "sign.py"), *map(str, args)], capture_output=True, text=True, timeout=60)
    assert result.returncode == code, result.stdout + result.stderr
    return result.stdout + result.stderr


def test_tool_from_key_to_signed_file(tmp_path):
    key, program, out = tmp_path / "k" / "dev.key", tmp_path / "p", tmp_path / "s"
    program.write_bytes(PROGRAM)
    public = re.search(r"Public key: +([0-9a-f]{64})", tool("keygen", key))[1]
    if os.name == "posix":
        assert key.stat().st_mode & 0o777 == 0o600
    before = key.read_bytes()
    assert "File exists" in tool("keygen", key, code=1) and key.read_bytes() == before
    assert before.split()[-1].decode() not in tool("public", key) and tool("public", key).strip() == public
    tool("sign", program, out, "--key", key, "--name", "demo", "--allow", "console,files-read", "--path", "r:/data", "--open-files", 3)
    assert "GOOD" in tool("verify", out, "--public", public) and "path r:/data" in tool("show", out)
    assert "BAD" in tool("verify", program, "--public", public, code=1)
    assert "already signed" in tool("sign", out, tmp_path / "t", "--key", key, "--name", "demo", code=1)
    tool("strip", out, tmp_path / "t")
    assert (tmp_path / "t").read_bytes() == PROGRAM
    for bad in (["--allow", "root"], ["--path", "/data"], ["--path", "r:data"], ["--path", "r:/a/../b"], ["--path", "w:/a"], ["--open-files", -1],
                ["--version", -1], ["--path", "r:/" + "x" * 70]):
        extra = [] if "--allow" in bad else ["--allow", "files-read"]
        tool("sign", program, tmp_path / "no", "--key", key, "--name", "demo", *extra, *bad, code=1)
    tool("sign", program, tmp_path / "no", "--key", key, "--name", "two words", code=1)
    tool("sign", program, tmp_path / "no", "--key", program, "--name", "demo", code=1)
    assert not (tmp_path / "no").exists()


@pytest.mark.skipif(not shutil.which("git"), reason="needs git")
def test_keys_cannot_end_up_in_git(tmp_path):
    subprocess.run(["git", "init", "-q", str(tmp_path)], check=True)
    assert "could be committed" in tool("keygen", tmp_path / "my.key", code=1) and not (tmp_path / "my.key").exists()
    (tmp_path / ".gitignore").write_text((ROOT / ".gitignore").read_text())
    tool("keygen", tmp_path / "keys" / "anything")
    tool("keygen", tmp_path / "my.key")
    status = subprocess.run(["git", "-C", str(tmp_path), "status", "--short"], capture_output=True, text=True).stdout
    assert status.split() == ["??", ".gitignore"]


def test_no_private_key_and_no_trusted_key_in_the_project():
    listed = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z"], capture_output=True)
    names = [ROOT / n for n in listed.stdout.decode().split("\0") if n] if listed.returncode == 0 else []
    names = names or [p for p in ROOT.rglob("*") if "keys" not in p.parts and p.suffix != ".key"]
    key_file = re.compile(re.escape(sign.KEY_HEADER.encode()) + rb"\s+[0-9a-f]{64}")
    assert [str(p) for p in names if p.is_file() and key_file.search(p.read_bytes())] == []
    assert re.search(r"(?m)^PERM_TRUSTED_KEY \?=$", (ROOT / "kernel" / "perm.mk").read_text())


PROGRAMS = sorted([*(p for folder in ("bin", "apps") for p in (ROOT / "kernel" / folder).iterdir()),
                   *(p / p.name for p in (ROOT / "kernel" / "addons").iterdir())])


def test_the_kernel_knows_the_programs_that_are_next_to_it():
    """kernel.elf and the programs for the disk must come from one build, or the programs do not start."""
    kernel = (ROOT / "kernel" / "kernel.elf").read_bytes()
    assert len(PROGRAMS) >= 20 and [p.name for p in PROGRAMS if hashlib.sha256(p.read_bytes()).digest() not in kernel] == []


def test_few_programs_hold_the_network_and_files_or_the_system():
    """A program with both can send files away. Another one in this list should be a decision, not an accident."""
    lines = re.findall(r'(?m)^P\((\w+),\s+([^"]+?),\s+"([^"]*)",\s+(.+?)\)', (ROOT / "kernel" / "perm_programs.h").read_text())
    assert len(lines) > 40

    def holding(*words):
        return {name for name, holds, *_ in lines if set(words) & set(re.findall(r"\w+", holds))}
    # lab_rights tries every permission for the virtual laboratory; kernel/lab.c starts it with random ones.
    everything = {"launcher", "files", "terminal", "sh", "apptest", "probe", "permtest", "lab_rights"}
    assert holding("PERM_ALL", "HAND_ON") == everything
    assert holding("NETWORK", "PERM_NETWORK") & holding("R", "W", "PERM_FILES", "PERM_FILES_READ") == {"serve"}
    assert [line[2:] for line in lines if line[0] == "serve"] == [("/www", "R")]
    assert holding("PERM_ALL", "PERM_SYSTEM") == {"launcher", "monitor", "probe", "permtest", "lab_rights"}


@pytest.mark.skipif(not shutil.which("clang"), reason="needs clang")
def test_a_program_without_a_line_of_permissions_does_not_build(tmp_path):
    shutil.copy(ROOT / "kernel" / "perm.c", tmp_path)       # so that it finds the list made here first
    (tmp_path / "newtool").write_bytes(b"a new program")
    (tmp_path / "Big").write_bytes(b"a name that cannot be in the table")

    def build(*more):
        made = subprocess.run([sys.executable, str(ROOT / "tools" / "known_programs.py"), str(tmp_path / "perm_known.h"), *map(str, PROGRAMS), *map(str, more)],
                              capture_output=True, text=True)
        assert not more or more[0].name != "Big" or "needs a name of its own" in made.stderr
        return made.returncode or subprocess.run(["clang", "--target=aarch64-none-elf", "-std=gnu11", "-ffreestanding", "-fsyntax-only", "-mgeneral-regs-only",
                                                  '-DOPENOS_VERSION="x"', "-I", str(ROOT / "kernel"), str(tmp_path / "perm.c")], capture_output=True, text=True).stderr
    assert build() == ""
    assert "undeclared identifier 'line_newtool'" in build(tmp_path / "newtool")
    assert build(tmp_path / "Big") == 1 and build(PROGRAMS[0]) == 1         # and no program twice


@pytest.mark.skipif(not shutil.which("clang") or not shutil.which("make") or not sys.platform.startswith("linux"), reason="needs clang and make on Linux")
def test_a_wrong_trusted_key_stops_the_build(tmp_path):
    shutil.copy(ROOT / "VERSION", tmp_path)
    shutil.copytree(ROOT / "kernel", tmp_path / "kernel", ignore=shutil.ignore_patterns("*.o", "*.elf", "*.stamp"))
    for key, good in (("ab" * 31, False), ("ab" * 33, False), ("", True), ("ab" * 32, True)):
        result = subprocess.run(["make", "-C", str(tmp_path / "kernel"), "perm_exec.o", f"PERM_TRUSTED_KEY={key}"], capture_output=True, text=True)
        assert (result.returncode == 0) == good, result.stderr
        assert good or "PERM_TRUSTED_KEY must be 64 hexadecimal digits" in result.stderr
