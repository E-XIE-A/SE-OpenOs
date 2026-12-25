"""The programs and the library in kernel/user, built for Linux with memory checks (needs gcc)."""
import datetime
import posixpath
import random
import re
import shlex
import shutil
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import tool_build  # noqa: E402
from tool_build import Disk  # noqa: E402

E_FAULT, E_NOMEM, E_IO, E_NOSPC, E_PIPE = -2, -5, -12, -13, -14
DAYS, MONTHS = "Mon Tue Wed Thu Fri Sat Sun".split(), "Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec".split()


@pytest.fixture(scope="session")
def programs(tmp_path_factory):
    if not shutil.which("gcc") or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc on Linux")
    return tool_build.Programs(tmp_path_factory.mktemp("programs"))


def text(result):
    return result[0], result[1].decode()


# ---- the library ----
def test_library_against_the_c_library(programs):
    for seed in range(1, 5):
        assert text(programs.run("tool_fuzz", f"{seed} 4000", timeout=300)) == (0, "fuzz: passed\n")


def test_library_when_memory_runs_out(programs):
    for n in range(0, 60, 5):                           # after one failed map a smaller one is tried; after two there is no memory
        for count in (1, 2):
            assert text(programs.run("tool_fuzz", "7 300", FAIL=f"{n}:{E_NOMEM}:{count}")) == (0, "fuzz: passed\n")


def test_heap_notices_every_kind_of_damage(programs):
    assert text(programs.run("tooltest")) == (0, "tooltest: library passed\n")
    assert text(programs.run("tooltest", "all-memory")) == (0, "tooltest: memory passed\n")
    for how, message in {"over": "past the end", "header": "header is damaged", "next-header": "header is damaged", "twice": "freed twice", "wild": "not a pointer",
                         "inside": "header is damaged", "null-page": "not a pointer", "after": "freed memory was changed"}.items():
        status, out = text(programs.run("tooltest", how))
        assert status == 90 and message in out, (how, out)


def test_every_game_can_be_won(programs):
    status, out = text(programs.run("tool_games", timeout=300))
    assert (status, out[-14:]) == (0, "games: passed\n"), out[-300:]


# ---- files ----
FILES = {"/a": "one\ntwo\n", "/b": b"\x00\xff\n", "/d": None, "/d/x": "zz", "/d/e": None, "/d/e/y": "deep\n", "/empty": "", "/big": bytes(range(256)) * 200, "/with blank": "w"}


@pytest.fixture
def disk(tmp_path):
    return Disk(tmp_path / "disk.img", FILES)


def test_ls(programs, disk):
    assert text(programs.run("ls", "", image=disk.path)) == (0, "a\nb\nbig\nd/\nempty\nwith blank\n")
    assert text(programs.run("ls", "-l /d", image=disk.path)) == (0, "     dir  e/\n       2  x\n")
    assert text(programs.run("ls", '/a /d/e "/with blank"', image=disk.path)) == (0, "/a\n/d/e:\ny\n/with blank\n")
    assert text(programs.run("ls", "/none /d/e", image=disk.path)) == (1, "ls: /none: not found\n/d/e:\ny\n")
    for bad in ("relative", "/d/", "/d/../a", "//", "/" + "n" * 40):
        assert programs.run("ls", bad, image=disk.path)[0] == 1
    assert programs.run("ls", "/", image="/none")[0] == 1               # no disk at all


def test_ls_of_a_large_directory(programs, tmp_path):
    names = [f"f{i * 7919 % 1000:03}" for i in range(110)]
    disk = Disk(tmp_path / "many.img", {f"/{n}": "" for n in names})
    assert programs.run("ls", image=disk.path)[1].decode().split() == sorted(names)


def test_cat_and_wc(programs, disk):
    assert programs.run("cat", "/a /b /big", image=disk.path)[1] == b"one\ntwo\n\x00\xff\n" + FILES["/big"]
    assert programs.run("cat", "", FILES["/big"])[1] == FILES["/big"]
    assert text(programs.run("cat", "/a /none /d", image=disk.path)) == (
        2, "one\ntwo\ncat: /none: not found\ncat: /d: bad path (they start with /), or the wrong kind of file\n")
    assert text(programs.run("wc", "", "a b\tc\n\n x")) == (0, "2 4 9\n")
    assert text(programs.run("wc", "/a /empty /none", image=disk.path)) == (2, "2 2 8 /a\n0 0 0 /empty\nwc: /none: not found\n2 2 8 total\n")
    assert text(programs.run("echo", "a  'b  c' \"d\\\"\" \\'")) == (0, "a  b  c d\" '\n")
    assert text(programs.run("echo", "it's")) == (0, "it's\n")


def test_cp(programs, disk):
    before = disk.tree()
    assert text(programs.run("cp", "/big /copy", image=disk.path)) == (0, "")
    assert text(programs.run("cp", "/a /empty", image=disk.path)) == (0, "")
    assert text(programs.run("cp", '/a "/with blank" /d', image=disk.path)) == (0, "")
    assert text(programs.run("cp", "-r /d /d2", image=disk.path)) == (0, "")
    assert text(programs.run("cp", "-r /d /d2", image=disk.path)) == (0, "")            # now into it
    after = disk.tree()
    d = {k[2:]: v for k, v in after.items() if k.startswith("/d/")}
    assert set(d) == {"/x", "/e", "/e/y", "/a", "/with blank"}
    assert after == before | {"/copy": FILES["/big"], "/empty": b"one\ntwo\n", "/d2": None, "/d2/d": None} | {
        f"{p}{k}": v for p in ("/d", "/d2", "/d2/d") for k, v in d.items()}


@pytest.mark.parametrize("arg, message", [
    ("/a /a", "same file"), ("/a /", "same file"), ("/none /x", "not found"), ("/d /x", "use -r"), ("-r /d /d/e", "into itself"), ("-r /d /d", "into itself"),
    ("-r / /d", "into itself"), ("/a /b /empty", "not a directory"), ("/a", "usage"), ("", "usage"), ("-x /a /b", "usage"), ("/a /none/x", "not found"),
    ('/a "/unclosed', "usage"), ("/a /" + "n" * 32, "bad path"), ("/d/x /d/e/y/z", "bad path|not found"), ("-r /d /a", "already exists")])
def test_cp_refuses(programs, disk, arg, message):
    before = disk.tree()
    status, out = text(programs.run("cp", arg, image=disk.path))
    assert status in (1, 2) and re.search(message, out), out
    assert disk.tree() == before


def test_cp_to_a_full_disk_keeps_the_old_file(programs, tmp_path):
    disk = Disk(tmp_path / "full.img", {"/big": bytes(400_000), "/old": "keep me"})
    status, out = text(programs.run("cp", "/big /old", image=disk.path))
    assert status == 0
    Disk(disk.path, {"/big": bytes(600_000), "/old": "keep me"})
    status, out = text(programs.run("cp", "/big /old", image=disk.path))
    assert (status, out) == (1, "cp: /old: the disk is full\n")
    assert disk.tree() == {"/big": bytes(600_000), "/old": b"keep me"}


def test_mv(programs, disk):
    assert text(programs.run("mv", "/a /c", image=disk.path)) == (0, "")
    assert text(programs.run("mv", "/c /b /d", image=disk.path)) == (0, "")
    assert text(programs.run("mv", "/d /moved", image=disk.path)) == (0, "")
    after = disk.tree()
    assert after["/moved/c"] == b"one\ntwo\n" and after["/moved/e/y"] == b"deep\n" and "/d" not in after and "/a" not in after
    for arg, message in {"/moved /moved/e": "into itself", "/empty /empty": "same file", "/none /x": "not found", "/big": "usage", "/big /empty /x": "not a directory",
                         "/moved /empty": "mv: /moved"}.items():
        status, out = text(programs.run("mv", arg, image=disk.path))
        assert status in (1, 2) and message in out, (arg, out)
    assert disk.tree() == after


def test_rm_and_mkdir(programs, disk):
    assert programs.run("rm", "/d", image=disk.path)[0] == 1
    assert text(programs.run("rm", "-r /", image=disk.path)) == (1, "rm: the whole disk cannot be deleted\n")
    assert programs.run("rm", "", image=disk.path)[0] == 2
    assert set(disk.tree()) == set(FILES)
    assert text(programs.run("rm", "/a /none /b", image=disk.path)) == (1, "rm: /none: not found\n")
    assert text(programs.run("rm", "-r /d /big", image=disk.path)) == (0, "")
    assert set(disk.tree()) == {"/empty", "/with blank"}
    assert text(programs.run("mkdir", "-p /x/y/z /x/y /x", image=disk.path)) == (0, "")
    assert text(programs.run("mkdir", "/x/w /x", image=disk.path))[0] == 1
    assert programs.run("mkdir", "-p /empty/x", image=disk.path)[0] == 1
    assert programs.run("mkdir", "-p relative", image=disk.path)[0] == 1
    assert set(disk.tree()) == {"/empty", "/with blank", "/x", "/x/y", "/x/y/z", "/x/w"}


def test_rm_of_many_files_and_deep_directories(programs, tmp_path):
    files = {f"/d/f{i}": "x" for i in range(70)}
    deep = ""
    for _ in range(25):
        deep += "/d"
        files[deep] = None
    disk = Disk(tmp_path / "deep.img", {"/d": None, **files})
    assert len(programs.run("find", "/", image=disk.path)[1].split()) == len(disk.tree())
    assert text(programs.run("rm", "-r /d", image=disk.path)) == (0, "")
    assert disk.tree() == {}


def test_find(programs, disk):
    everything = programs.run("find", "", image=disk.path)[1].decode().splitlines()
    assert sorted(everything) == sorted(FILES)
    assert text(programs.run("find", "-f /d", image=disk.path))[1].split() == ["/d/x", "/d/e/y"]
    assert text(programs.run("find", "-d /", image=disk.path))[1].split() == ["/d", "/d/e"]
    assert text(programs.run("find", "/ ?", image=disk.path))[1].split() == ["/a", "/b", "/d", "/d/x", "/d/e", "/d/e/y"]
    assert programs.run("find", "/none", image=disk.path)[0] == 1
    assert programs.run("find", "/a", image=disk.path)[0] == 1
    assert programs.run("find", "/ a b", image=disk.path)[0] == 2


# ---- text, compared with the same thing in Python ----
def random_lines(r, end=True):
    words = ["", "a", "b", "ab", "aa", "-3", "10", "9", "+4 x", "  7", "0", "-0", "b" * 700, "a\tb", "99999999999999999999999", "-99999999999999999999999", "z\xff"]
    lines = [r.choice(words) for _ in range(r.randrange(40))]
    body = "".join(line + "\n" for line in lines).encode("latin-1")
    return body if end or not r.randrange(2) else body.removesuffix(b"\n")


def split(body):
    return body.removesuffix(b"\n").split(b"\n") if body else []


def test_head_and_tail(programs):
    r = random.Random(1)
    for _ in range(60):
        body, n = random_lines(r, end=False), r.choice([0, 1, 2, 5, 10, 39, 1000])
        lines = body.splitlines(keepends=True) if b"\r" not in body else []
        assert programs.run("head", r.choice([f"-n {n}", f"-n{n}", f"-{n}"]), body)[:2] == (0, b"".join(lines[:n]))
        assert programs.run("tail", f"-n {n}", body)[:2] == (0, b"".join(lines[-n:] if n else []))
    long = b"x" * 5000 + b"\n" + b"y" * 300_000 + b"\nlast"
    assert programs.run("tail", "-1", long)[1] == b"last"
    assert programs.run("tail", "-2", long)[1] == b"y" * 300_000 + b"\nlast"
    for bad in ("-n", "-n x", "-n -1", "-x", "-n 99999999999999999999999"):
        assert programs.run("head", bad)[0] == 2 and programs.run("tail", bad)[0] == 2


def test_head_of_files(programs, disk):
    assert text(programs.run("head", "-1 /a /none /d/e/y", image=disk.path)) == (2, "==> /a <==\none\nhead: /none: not found\n==> /d/e/y <==\ndeep\n")


def number_key(line):
    m = re.match(rb"[ \t]*([+-]?\d+)", line)
    return int(m[1]) if m else 0


def test_sort_and_uniq(programs):
    r = random.Random(2)
    for _ in range(80):
        body = random_lines(r, end=False)
        numeric, back, once = (r.randrange(2) for _ in range(3))
        want = sorted(split(body), key=lambda line: (number_key(line) if numeric else 0, line), reverse=bool(back))
        if once:
            want = [line for i, line in enumerate(want) if not i or line != want[i - 1]]
        flags = " ".join(f for f, on in (("-n", numeric), ("-r", back), ("-u", once)) if on)
        assert programs.run("sort", flags, body)[:2] == (0, b"".join(line + b"\n" for line in want))
        groups = []
        for line in split(body):
            if groups and groups[-1][1] == line:
                groups[-1][0] += 1
            else:
                groups.append([1, line])
        assert programs.run("uniq", "", body)[1] == b"".join(line + b"\n" for _, line in groups)
        assert programs.run("uniq", "-cd", body)[1] == b"".join(b"%7d %s\n" % (n, line) for n, line in groups if n > 1)
    assert programs.run("sort", "-x")[0] == 2
    many = b"".join(b"%d\n" % (i * 7919 % 20011) for i in range(20000))
    assert programs.run("sort", "-n", many)[1] == b"".join(sorted(many.splitlines(True), key=int))


def test_sort_of_too_much_says_so(programs):
    status, out = text(programs.run("sort", "", b"0123456789\n" * 500_000))
    assert (status, out) == (2, "sort: input: not enough memory\n")


def test_sort_prints_nothing_if_a_file_is_missing(programs, disk):
    assert text(programs.run("sort", "/a /none", image=disk.path)) == (2, "sort: /none: not found\n")


def test_grep(programs, disk):
    r = random.Random(3)
    for _ in range(80):
        body = random_lines(r, end=False)
        pattern = r.choice(["a", "^a", "b$", "^$", "a*b", "[0-9]", "[^a]", ".", "^-", "9*$", "\\+", "a.b"])
        rule = re.compile(pattern.encode(), re.S)
        want = [(i, line) for i, line in enumerate(split(body), 1) if rule.search(line)]
        assert programs.run("grep", f"'{pattern}'", body)[:2] == (0 if want else 1, b"".join(line + b"\n" for _, line in want))
        assert programs.run("grep", f"-n '{pattern}'", body)[1] == b"".join(b"%d:%s\n" % w for w in want)
        assert programs.run("grep", f"-vc '{pattern}'", body)[1] == b"%d\n" % (len(split(body)) - len(want))
    assert text(programs.run("grep", "-F a.b", "axb\na.b\n")) == (0, "a.b\n")
    assert text(programs.run("grep", "-i ONE /a /b", image=disk.path)) == (0, "/a:one\n")
    assert text(programs.run("grep", "-i [^o]ne", "One\nTne\n")) == (0, "Tne\n")
    assert text(programs.run("grep", "-- -x", "-x\n")) == (0, "-x\n")
    assert text(programs.run("grep", "one /none /a", image=disk.path)) == (2, "grep: /none: not found\n/a:one\n")
    for bad in ("", "'*a'", "[a", "'a\\'", "[b-a]", "-q a", "a" * 129):
        assert programs.run("grep", bad)[0] == 2, bad


def test_hexdump(programs):
    body = bytes(range(256)) + b"abc"
    lines = []
    for i in range(0, len(body), 16):
        row = body[i:i + 16]
        cells = [f" {b:02x}" for b in row] + ["   "] * (16 - len(row))
        lines.append(f"{i:08x} {''.join(cells[:8])} {''.join(cells[8:])}  |{''.join(chr(b) if 32 <= b < 127 else '.' for b in row)}|\n")
    assert text(programs.run("hexdump", "", body)) == (0, "".join(lines))
    assert text(programs.run("hexdump", "-n 32", body)) == (0, "".join(lines[:2]))
    assert text(programs.run("hexdump", "-n 0", body)) == (0, "")
    assert text(programs.run("hexdump", "", b"")) == (0, "")


def test_uptime_and_date(programs):
    assert text(programs.run("uptime", TICKS=100 * (86400 * 3 + 3600 * 4 + 5 * 60 + 6) + 7)) == (0, "up 3 days 04:05:06.07\n")
    moments = [0, 1, 59, 86399, 86400, 951782399, 951782400, 951868799, 951868800, 1709164800, 1709251199, 4107542399, 4107542400, 2**31, 2**32 - 1]
    r = random.Random(3)
    for s in moments + [r.randrange(2**32) for _ in range(60)]:                 # 2000 was a leap year, 2100 will not be one
        t = datetime.datetime(1970, 1, 1) + datetime.timedelta(seconds=s)
        assert text(programs.run("date", TIME=s)) == (0, f"{DAYS[t.weekday()]} {t.day} {MONTHS[t.month - 1]} {t:%Y %H:%M:%S} UTC\n"), s
        assert text(programs.run("date", TIME=s, LOCAL_TIME=1)) == (0, f"{DAYS[t.weekday()]} {t.day} {MONTHS[t.month - 1]} {t:%Y %H:%M:%S}\n"), s
    assert text(programs.run("date", "-u"))[0] != 0


# ---- calc: random sums, checked at every step against numbers without a limit ----
class TooLarge(Exception):
    pass


def fits(v):
    if not -2**63 <= v < 2**63:
        raise TooLarge
    return v


def random_sum(r, depth):
    """(text, function that gives the value or raises, strength)."""
    if not depth or r.randrange(6) == 0:
        v = r.choice([0, 1, 2, 3, 7, 10, 63, 2**31, 2**62, 2**63 - 1, r.randrange(1000)])
        return r.choice([str(v), hex(v), bin(v)]), lambda: v, 9
    if r.randrange(6) == 0:
        op = r.choice("-~+")
        t, f, s = random_sum(r, depth - 1)
        t = t if s >= 7 else f"({t})"
        return op + t, lambda: fits({"-": lambda x: -x, "~": lambda x: ~x, "+": lambda x: x}[op](f())), 7
    op, level = r.choice([("|", 0), ("^", 1), ("&", 2), ("<<", 3), (">>", 3), ("+", 4), ("-", 4), ("*", 5), ("/", 5), ("%", 5), ("**", 8)])
    (a, fa, sa), (b, fb, sb) = random_sum(r, depth - 1), random_sum(r, depth - 1)
    if op == "**":
        a, b = a if sa > 8 else f"({a})", b if sb >= 7 else f"({b})"
    else:
        a, b = a if sa >= level else f"({a})", b if sb > level else f"({b})"

    def value():
        x, y = fa(), fb()
        if op in ("/", "%"):
            if not y:
                raise ZeroDivisionError
            q = abs(x) // abs(y) * (1 if (x < 0) == (y < 0) else -1)
            return fits(q) if op == "/" else x - q * y
        if op in ("<<", ">>") and not 0 <= y < 64:
            raise ValueError
        if op == "**":
            if y < 0:
                raise ValueError
            if abs(x) > 1 and y > 64:
                raise TooLarge
            y = y if abs(x) > 1 else min(y, 2 - y % 2) if y else 0
        return fits({"|": lambda: x | y, "^": lambda: x ^ y, "&": lambda: x & y, "<<": lambda: x << y, ">>": lambda: x >> y,
                     "+": lambda: x + y, "-": lambda: x - y, "*": lambda: x * y, "**": lambda: x ** y}[op]())
    return f"{a}{r.choice(['', ' '])}{op}{r.choice(['', ' '])}{b}", value, level


def test_calc(programs):
    r = random.Random(4)
    sums, want = [], []
    while len(sums) < 4000:
        t, f, _ = random_sum(r, r.randrange(6))
        if len(t) > 400:
            continue
        try:
            answer = str(f())
        except TooLarge:
            answer = "too large"
        except ZeroDivisionError:
            answer = "division by zero"
        except ValueError:
            answer = "negative power|a shift must be"
        sums.append(t)
        want.append(answer)
    out = programs.run("calc", "", "\n".join(sums) + "\n")[1].decode().splitlines()
    assert len(out) == len(sums)
    for s, w, o in zip(sums, want, out):
        assert o == w or (not re.fullmatch(r"-?\d+", w) and re.search(w, o)), (s, w, o)
    assert sum(w == "too large" for w in want) > 100


@pytest.mark.parametrize("line, want", [
    ("2+3*4", "14"), ("(2+3)*4", "20"), ("-2**2", "-4"), ("2**3**2", "512"), ("2**62*2", "too large"), ("-9223372036854775808", "-9223372036854775808"),
    ("- 9223372036854775808 / -1", "too large"), ("-9223372036854775808 % -1", "0"), ("--9223372036854775808", "too large"), ("9223372036854775808", "number too large"),
    ("7/-2", "-3"), ("7%-2", "1"), ("1<<63", "too large"), ("-1<<63", "-9223372036854775808"), ("1 2", "cannot read"), ("", None), ("(1", r"a \) is missing"), ("1)", "cannot read"),
    ("1+", "ends too early"), ("*3", "a number is missing"), ("0x", "a number is missing"), ("0b2", "a number is missing"), ("1 < 2", "use << or >>"), ("'6*7'", "42"), ("1**9999999999", "1"),
    ("(" * 41 + "1" + ")" * 41, "too many"), ("-" * 100 + "1", "too many"), ("1.5", "cannot read")])
def test_calc_by_hand(programs, line, want):
    status, out = text(programs.run("calc", line))
    if want is None:
        assert (status, out) == (0, "")
    elif re.fullmatch(r"-?\d+", want):
        assert (status, out) == (0, want + "\n")
    else:
        assert status == 1 and re.search(want, out), out


# ---- the editor ----
def test_edit(programs, disk):
    keys = "p\na 1\nmiddle\n\n.\ns 1 one \"1 & only\"\nr 4   last line \nf l\nw\nd 2 3\np 1 2\nq\nq!\n"
    status, out = text(programs.run("edit", "/a", keys, disk.path))
    assert status == 0
    assert disk.tree()["/a"] == b"1 & only\nmiddle\n\n  last line \n"
    assert "Saved 4 lines, 30 bytes." in out and "not saved. w saves" in out and "    1  1 & only\n    2    last line \n" in out
    status, out = text(programs.run("edit", "/new", "a\nx\n.\nw\nq\n", disk.path))
    assert status == 0 and "New file." in out and disk.tree()["/new"] == b"x\n"
    status, out = text(programs.run("edit", "/new", "a\nlost", disk.path))
    assert status == 1 and "NOT saved" in out and disk.tree()["/new"] == b"x\n"
    assert "saving adds one" in text(programs.run("edit", "/d/x", "w\nq\n", disk.path))[1]
    assert disk.tree()["/d/x"] == b"zz\n"


def test_edit_refuses(programs, disk):
    before = disk.tree()
    for bad in ("p 0", "p 3", "p 2 1", "d 0", "d 3", "d 1 3", "d", "d x", "a 3", "r 9 x", "r", "s 1", "s 1 a b c", "s 1 'a b", "s 9 a b", "s 1 '' x", "x", "w /else", "pp", "p 1 2 3", "p 99999999999999999999",
                "f", "'", "q x y z a b"):
        status, out = text(programs.run("edit", "/a", bad + "\nq\n", disk.path))
        assert status == 0 and ("no such line" in out or "not a command" in out or "Not found" in out or bad.startswith("q")), (bad, out)
    for name, message in {"/b": "Only text", "/d": "wrong kind", "/none/x": "not found|New file", "x": "bad path", "": "usage", "/a /b": "usage"}.items():
        assert re.search(message, text(programs.run("edit", name, "w\nq!\n", disk.path))[1]), name
    assert disk.tree() == before


def test_edit_with_random_keys(programs, disk):
    r = random.Random(5)
    for _ in range(150):
        model, keys = [b"one", b"two"], []
        for _ in range(r.randrange(1, 15)):
            n, kind = len(model), r.randrange(4)
            if kind == 0:
                at, new = r.randrange(n + 1), [r.choice([b"", b"x", b"y z", b"q", b"w" * 600]) for _ in range(r.randrange(4))]
                keys += [b"a %d" % at, *new, b"."]
                model[at:at] = new
            elif kind == 1 and n:
                a = r.randrange(n)
                b = r.randrange(a, n)
                keys.append(b"d %d %d" % (a + 1, b + 1))
                del model[a:b + 1]
            elif kind == 2 and n:
                a = r.randrange(n)
                keys.append(b"r %d new  %d" % (a + 1, a))
                model[a] = b"new  %d" % a
            elif n:
                a = r.randrange(n)
                keys.append(b"s %d w 'v v'" % (a + 1))
                model[a] = model[a].replace(b"w", b"v v")
        status, out, _ = programs.run("edit", "/a", b"\n".join(keys + [b"w", b"q", b""]), disk.path)
        assert status == 0, out
        assert disk.tree()["/a"] == b"".join(line + b"\n" for line in model)
        Disk(disk.path, FILES)


# ---- add-ons ----
ADDONS = {"/addons": None, "/addons/on": "lamps\n\nmineral\nlantern\r\n", "/addons/lamps": None, "/addons/lamps/lamps": "p", "/addons/lamps/about": "a light game\nmore",
          "/addons/lantern": None, "/addons/lantern/lantern": "p", "/addons/empty": None, "/addons/dir": None, "/addons/dir/dir": None, "/addons/mine": None, "/addons/mine/mine": "p"}


def test_addons(programs, tmp_path):
    disk = Disk(tmp_path / "disk.img", ADDONS)

    def run(arg):
        return text(programs.run("addons", arg, image=disk.path))
    assert run("") == (0, "on   lamps            a light game\non   lantern          \noff  mine             \n")
    assert run("off lamps") == (0, "") and disk.tree()["/addons/on"] == b"mineral\nlantern\n"
    assert run("on mine lamps mine") == (0, "") and disk.tree()["/addons/on"] == b"mineral\nlantern\nlamps\nmine\n"
    before = disk.tree()
    for bad in ("on none", "on empty", "on dir", "on lamps/lamps", "on ../addons/lamps", "on ''", "remove none", "off " + "x" * 60, "on on"):
        status, out = run(bad)
        assert status == 1 and "not found" in out, bad
    for bad in ("on", "remove", "lamps", "on 'lamps"):
        assert run(bad)[0] == 2, bad
    assert disk.tree() == before
    assert run("remove lamps none mine")[0] == 1
    left = disk.tree()
    assert left["/addons/on"] == b"mineral\nlantern\n" and "/addons/lamps" not in left and "/addons/mine" not in left and "/addons/lantern/lantern" in left
    assert text(programs.run("addons", "", image=Disk(tmp_path / "none.img", {"/a": "x"}).path)) == (0, "There are no add-ons on this disk.\n")
    Disk(tmp_path / "long.img", {**ADDONS, "/addons/on": "x" * 5000 + "\nlamps\n"})          # a damaged list does no harm
    assert text(programs.run("addons", "", image=tmp_path / "long.img"))[1].startswith("on   lamps")


# ---- games ----
def test_games_survive_any_input(programs):
    r = random.Random(6)
    for game in ("lantern", "lamps"):
        for _ in range(40):
            keys = "".join(r.choice("nsewl123456789 \n\nx") for _ in range(r.randrange(600)))
            status, out = text(programs.run(game, str(r.randrange(10**9)), keys))
            assert status in (0, 1) and out.startswith(game.upper())
        assert programs.run(game, "x")[0] == 2
        assert programs.run(game, "3", "q\n")[0] == 1
        assert programs.run(game, "3", b"\x00\xff" * 500)[0] == 1
    assert "The flame dies" in text(programs.run("lantern", "1", "l" * 200))[1]


# ---- every system call fails once, in every program ----
FAILURES = [
    ("ls", "-l /d /a", ""), ("cat", "/a /big", ""), ("wc", "/a /b", ""), ("cp", "/big /old", ""), ("cp", "-r /d /e", ""), ("mv", "/a /d", ""), ("rm", "-r /d", ""), ("mkdir", "-p /p/q", ""),
    ("head", "-1 /a /big", ""), ("tail", "-1 /a /big", ""), ("grep", "n /a /big", ""), ("sort", "-n /a /big", ""), ("uniq", "/a", ""), ("find", "/", ""),
    ("hexdump", "/a", ""), ("calc", "", "1+1\n2\n"), ("edit", "/a", "a\nnew\n.\nw\nq\n"), ("lamps", "1", "1\nq\n"), ("lantern", "1", "e\nq\n"), ("echo", "x", ""),
    ("addons", "", ""), ("addons", "off q", ""), ("addons", "remove q", "")]


@pytest.mark.parametrize("name, arg, stdin", FAILURES, ids=[f"{n} {a}" for n, a, _ in FAILURES])
def test_failures_are_reported_and_do_no_harm(programs, tmp_path, name, arg, stdin):
    files = {"/a": "one\ntwo\n", "/b": "b", "/d": None, "/d/x": "x", "/d/e": None, "/d/e/y": "y", "/big": b"0123456\n" * 700, "/old": "old contents",
             "/addons": None, "/addons/on": "q\nother\n", "/addons/q": None, "/addons/q/q": "program", "/addons/q/about": "words\n"}
    path = tmp_path / "disk.img"
    good = Disk(path, files)
    before = good.tree()
    status, out, errors = programs.run(name, arg, stdin, path, COUNT=1)
    after = good.tree()
    count = int(re.search(r"CALLS (\d+)", errors)[1])
    assert count > 0
    step = max(1, count // 60)
    for n in list(range(0, count, step)) + [count - 1]:
        for error in (E_IO, E_NOSPC):
            Disk(path, files)
            s, o, _ = programs.run(name, arg, stdin, path, FAIL=f"{n}:{error}")
            now = good.tree()
            if s == status == 0:                        # it claims success: then everything must be right
                assert (o, now) == (out, after) or (name == "edit" and b"no memory" in o), f"call {n} failed with {error} and nobody noticed"
            for file, content in now.items():
                if "/.new-" in file or content is None:
                    continue                            # a temporary file can stay if deleting it was what failed
                assert content in (before.get(file), after.get(file)), f"call {n}: {file} is half written"
            if name in ("cp", "edit"):
                assert set(before) <= set(now), f"call {n}: a file is gone"


def test_nobody_reading_is_not_an_error(programs, disk):
    for name, arg in (("cat", "/big"), ("find", "/"), ("sort", "/big"), ("grep", "-v x /big")):
        assert programs.run(name, arg, image=disk.path, FAIL=f"5:{E_PIPE}")[0] in (0, 1, 2)
    calls = int(re.search(r"CALLS (\d+)", programs.run("cat", "/a", image=disk.path, COUNT=1)[2])[1])
    assert calls == 4                                   # open, read, write, read
    assert text(programs.run("cat", "/a", image=disk.path, FAIL=f"2:{E_PIPE}")) == (0, "")
    assert programs.run("cat", "/a", image=disk.path, FAIL=f"2:{E_NOSPC}")[0] == 1


def test_random_arguments(programs, disk):
    r = random.Random(7)
    pieces = ["-", "--", "-r", "-n", "-1", "-n 3", "/a", "/d", "/d/e", "/none", "/", "x", '"', "'", "\\", "''", "/with\\ blank", "*", "[", "/b", "-l", "-c", "\x01", "é", "/" + "x" * 250]
    for _ in range(400):
        name = r.choice(tool_build.names() + ["cat", "wc", "echo"])
        arg = " ".join(r.choice(pieces) for _ in range(r.randrange(5)))
        if len(arg.encode()) > 255 or name in ("tooltest", "bench"):      # bench waits for the clock, which stands still here
            continue
        assert programs.run(name, arg, b"a\nb 1\n\xff\x00\n", disk.path)[0] in (0, 1, 2)
        disk.tree()


# ---- the shell, with programs that are only pretended ----
SHELL_FILES = {"/bin": None, "/bin/calc": b"\x7fELF....", "/bin/own": b"\x7fELF....", "/home": None, "/home/f": "x", "/home/two words": "x", "/data": b"\x01\x02\x03\x04",
               "/s.sh": "status 0\necho $1 $# '$1' \"[$2]\"\n# nothing\npwd\nexit 5\necho never\n", "/hash": "#!sh\necho hash\n",
               "/loop.sh": "source /loop.sh\n", "/bad.sh": "echo one\necho 'open\necho two\n", "/bin.sh": b"\x00\x00\n"}


@pytest.fixture
def shell(programs, tmp_path):
    disk = Disk(tmp_path / "shell.img", SHELL_FILES)

    def run(lines, arg="", spawn="new", **env):
        lines = lines if isinstance(lines, bytes) else "".join(line + "\n" for line in ([lines] if isinstance(lines, str) else lines)).encode()
        status, out, errors = programs.run("sh", arg, lines, disk.path, SPAWN=spawn, **env)
        started = [m.groups() for m in re.finditer(r"START (\S+) \[(.*)\] (\w+) (\w+)", errors)]
        return status, out.decode("utf-8", "replace").replace("SE OpenOS shell. Type 'help'.\n", "").replace("sh> ", ""), started
    run.disk = disk
    return run


@pytest.mark.parametrize("line, started", [
    ("echo a  b", [("echo", "a  b", "same", "same")]),
    ("  hello   world  ", [("hello", "world", "same", "same")]),
    ("echo a | cat | wc", [("echo", "a", "same", "pipe"), ("cat", "", "pipe", "pipe"), ("wc", "", "pipe", "same")]),
    ("echo 'a | b > c' \"&;#\" \\| '\"'", [("echo", "'a | b > c' \"&;#\" \\| '\"'", "same", "same")]),
    ("cat < /home/f > /o >>/dev", None),
    ("cat < /home/f > /o", [("cat", "", "file", "file")]),
    ("cat</home/f>/o", [("cat", "", "file", "file")]),
    ("cat -x < /home/f | wc >> '/o p'", [("cat", "-x", "file", "pipe"), ("wc", "", "pipe", "file")]),
    ("echo a; echo b ;echo c", [("echo", x, "same", "same") for x in "abc"]),
    ("status 1 && echo no; echo yes", [("status", "1", "same", "same"), ("echo", "yes", "same", "same")]),
    ("status 1 || echo $?", [("status", "1", "same", "same"), ("echo", "1", "same", "same")]),
    ("status 0 && status 3 || echo $? # echo no", [("status", "0", "same", "same"), ("status", "3", "same", "same"), ("echo", "3", "same", "same")]),
    ("echo a & echo b", [("echo", "a", "same", "same"), ("echo", "b", "same", "same")]),
    ("cd home; ls", [("ls", "/home", "same", "same")]),
    ("cd /home; ls -l; ls ..; ls . /; cat f ../s.sh", [("ls", "-l /home", "same", "same"), ("ls", "/", "same", "same"), ("ls", "/home /", "same", "same"), ("cat", "/home/f /s.sh", "same", "same")]),
    ("cd /home; cat 'two words' < f", [("cat", '"/home/two words"', "file", "same")]),
    ("cd /home; grep -n f f; grep -- -x -y; head -n 5 f; head -5 f", [("grep", "-n f /home/f", "same", "same"), ("grep", "-- -x /home/-y", "same", "same"), ("head", "-n 5 /home/f", "same", "same"), ("head", "-5 /home/f", "same", "same")]),
    ("cd /home; find; find -f . f; echo ./f; own ./f x f", [("find", "/home", "same", "same"), ("find", "-f /home f", "same", "same"), ("echo", "./f", "same", "same"), ("own", "/home/f x f", "same", "same")]),
    ("cd /home/; cat ../../.././home//f", [("cat", "/home/f", "same", "same")]),
    ("/bin/own x", [("/bin/own", "x", "same", "same")]),
    ("cd bin; ./own; ../bin/own", [("/bin/own", "", "same", "same")] * 2),
    ("calc 1", [("/bin/calc", "1", "same", "same")]),
    ("/s.sh 'a b'", [("sh", "/s.sh 'a b'", "same", "same")]),
    ("cd /; sh s.sh x", [("sh", "/s.sh x", "same", "same")]),
    ("hash", None), ("/hash", [("sh", "/hash", "same", "same")]),
    ("sh echo hi", [("sh", "echo hi", "same", "same")]), ("sh '/home/f x; ls'", [("sh", "'/home/f x; ls'", "same", "same")]),
    ("cd /home; sh 'ls ../a'; ../s.sh x; sh", [("sh", "-C /home 'ls ../a'", "same", "same"), ("sh", "-C /home /s.sh x", "same", "same"), ("sh", "-C /home ", "same", "same")]),
    ("source /s.sh 'a \"b' c", [("status", "0", "same", "same"), ("echo", '"a \\"b" 2 \'$1\' "[c]"', "same", "same")]),
    ("echo it''s \"\" x", [("echo", "it''s \"\" x", "same", "same")]),
])
def test_shell_starts_the_right_programs(shell, line, started):
    out = shell(line)
    if started is not None:
        assert out[2] == started, out


@pytest.mark.parametrize("line, message", [
    ("missing", "sh: missing: no such program"), ("missing-with-a-very-long-name", "no such program"), ("/none/x", "/none/x: no such program"), ("/home", "no such program"),
    ("/data", "not a program or a script"), ("echo 'a", "a quote is not closed"), ('echo "a\\"', "a quote is not closed"), ("| wc", "a program name is missing"), ("echo |", "a program name is missing"),
    ("status 1 || | b", "a program name is missing"), ("; echo", "a program name is missing"), ("echo a &&", "a program name is missing"), ("&& echo", "a program name is missing"),
    ("''", "a program name is missing"), ("> /x", "a program name is missing"), ("cat <", "a file name is missing"), ("cat < | wc", "a file name is missing"), ("cat > > x", "a file name is missing"),
    ("cat < a < b", "two files"), ("cat < none", "sh: /none: not found"), ("cat > /none/x", "sh: /none/x: not found"), ("cat > /home", "sh: /home: bad path"),
    ("cat < /home/f > /home/f", "would empty the file"), ("cat < /home/f | wc > /home/../home/f", "would empty the file"), ("a|b|c|d|e|f|g", "too many stages"),
    ("cd /none", "/none: no such directory"), ("cd /home/f", "no such directory"), ("cd a b", "needs one directory"), ("pwd | wc", "cannot be in a pipeline"), ("cd / &", "cannot be in a pipeline"),
    ("exit 256", "from 0 to 255"), ("exit x", "from 0 to 255"), ("kill", "not a program started here"), ("kill 99999", "not a program started here"), ("source", "needs a file"), ("source /none", "/none: not found"),
    ("source /home", "/home: bad path"), ("source /loop.sh", "too large, or too many"), ("source /bad.sh", "quote is not closed\nsh: /bad.sh: stopped at line 2"), ("source /bin.sh", "not a text file"),
    ("echo " + "x" * 300, "argument too long"), ("x" * 511, "no such program|too long"), ("y" * 512, "the line is too long"), ("!9", "no such line"), ("!!", "no such line"),
])
def test_shell_errors(shell, line, message):
    status, out, _ = shell(line)
    assert re.search(message, out), out
    assert status or "source" in line or "!" in line
    assert shell.disk.tree() == {k: v if v is None or isinstance(v, bytes) else v.encode() for k, v in SHELL_FILES.items()}


def test_shell_state(shell):
    status, out, started = shell(["cd /home", "pwd", "status 7", "echo $?", "cd", "pwd > /p", "!3", "!!", "history", "exit"])
    assert started == [("status", "7", "same", "same"), ("echo", "7", "same", "same")] + [("status", "7", "same", "same")] * 2
    assert "/home\n" in out and "   1  cd /home\n" in out and "   8  status 7\n" in out and status == 0
    assert shell.disk.tree()["/p"] == b"/\n"
    assert shell(["status 3"])[0] == 3 and shell(["exit 9"])[0] == 9 and shell(["status 3", "exit"])[0] == 3
    assert shell([f"cd /{'' if i % 2 else 'home'}" for i in range(40)] + ["history"])[1].count("\n") >= 32


def test_shell_scripts_and_single_lines(shell):
    status, out, started = shell("", "/s.sh 'x y'")
    assert (status, out) == (5, "/\n")
    assert started == [("status", "0", "same", "same"), ("echo", "\"x y\" 1 '$1' \"[]\"", "same", "same")]
    assert shell("", "status 4; exit 6")[0] == 6
    assert shell("", "-C '/home' pwd")[1] == shell("", "-C /home 'pwd'")[1] == shell("pwd", "-C /home ")[1].strip("\n") + "\n" == "/home\n"
    assert shell("", '"echo a | cat"')[2] == [("echo", "a", "same", "pipe"), ("cat", "", "pipe", "same")]
    assert shell("", "status 256")[0] == 139 and shell("", "status 257")[0] == 137       # a fault, killed
    assert shell("", "status 257; echo no")[2] == [("status", "257", "same", "same")]
    assert shell("", "/none/s.sh")[0] == 127 and shell("", "/bad.sh")[0] == 2


def test_shell_redirection_writes_the_file(shell):
    shell(["help > /h", "pwd >> /h", "history > /h2", "echo x > /empty"])
    tree = shell.disk.tree()
    assert tree["/h"].startswith(b"PROGRAM") and tree["/h"].endswith(b"\n/\n") and tree["/empty"] == b"" and b"help > /h" in tree["/h2"]


def test_shell_paths_like_python(shell):
    r = random.Random(8)
    lines, want, cwd = [], [], "/home"
    for _ in range(300):
        path = "/".join(r.choice(["", ".", "..", "a", "b c", "home"]) for _ in range(r.randrange(1, 7)))
        if not path or path.startswith("-"):
            continue
        lines.append(f"cat {shlex.quote(path)}")
        want.append(posixpath.normpath(posixpath.join(cwd, path)).replace("//", "/"))
    started = shell(["cd /home"] + lines)[2]
    assert [shlex.split(s[1])[0] for s in started] == want


def test_shell_with_random_lines(shell):
    r = random.Random(9)
    pieces = list(" \"'\\|&;<>#$?!1") + ["echo", "cat", "ls", "cd", "/home", "f", "..", "pwd", "exit", "source", "/s.sh", "/bad.sh", "$1", "$?", "!!", "!2", "&&", "||", ">>", "history", "kill", "x" * 100, "\x01", "é"]
    for _ in range(150):
        lines = ["".join(r.choice(pieces) for _ in range(r.randrange(14))) for _ in range(20)]
        shell(lines)
    shell(bytes(r.randrange(256) for _ in range(20000)))


def test_shell_when_calls_fail(shell):
    lines = ["cd /home", "cat < f | wc > /o", "source /s.sh", "calc 1", "ls && pwd", "history > /h", "/s.sh x"]
    for n in range(0, 80):
        for error in (E_IO, E_NOMEM):
            shell(lines, FAIL=f"{n}:{error}")
