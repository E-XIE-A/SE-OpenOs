"""Screen scenarios for run_kernel_qemu.py: boot with a screen and a keyboard but no window,
type through QEMU, take real screenshots and read them back. Standard library only.

Text is checked by pixels. The font table comes from tools/make_font.py and colours and positions
from kernel/theme.h, so a letter counts as drawn only if every pixel of its cell is right.
"""
from __future__ import annotations
import json
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import make_font  # noqa: E402

FONT = make_font.load()
LETTERS = {tuple(rows): char for char, rows in FONT.items()}
DEVICES = ["-device", "ramfb", "-device", "virtio-keyboard-device", "-global", "virtio-mmio.force-legacy=false"]
SIZE = (1280, 800)
COLS, ROWS, LINE_H = 109, 36, 18


def type_into(stdin, data: bytes) -> None:
    """Type into QEMU's serial port. On Windows, QEMU drops a piped carriage return, and
    also any character that arrives while the serial port is full, so type at a human pace."""
    if sys.platform != "win32":
        stdin.write(data)
        stdin.flush()
        return
    data = data.replace(b"\r", b"\n")
    for i in range(0, len(data), 4):
        stdin.write(data[i:i + 4])
        stdin.flush()
        time.sleep(0.04)


def theme() -> dict[str, int]:
    values: dict[str, int] = {}
    for name, text in re.findall(r"(?m)^#define (\w+) +(.+?)(?: +/\*.*)?$", (ROOT / "kernel" / "theme.h").read_text(encoding="utf-8")):
        text = re.sub(r"0x([0-9a-f]+)u", lambda m: str(int(m[1], 16)), text)
        if not re.fullmatch(r"[\w+\-* ()]+", text):
            raise ValueError(f"cannot read {name} in theme.h")
        values[name] = eval(text, {"__builtins__": {}}, values)     # our own header: numbers and + - * only
    return values


T = theme()


# ---- pictures ----
class Picture:
    def __init__(self, path: Path):
        data = path.read_bytes()
        head = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", data)
        if not head:
            raise ValueError("not a PPM picture")
        self.w, self.h = int(head[1]), int(head[2])
        self.rgb = data[head.end():]
        if len(self.rgb) != self.w * self.h * 3:
            raise ValueError("PPM picture has the wrong length")

    def at(self, x: int, y: int) -> int:
        i = (y * self.w + x) * 3
        return int.from_bytes(self.rgb[i:i + 3], "big")

    def save_png(self, path: Path) -> None:
        raw = b"".join(b"\0" + self.rgb[y * self.w * 3:(y + 1) * self.w * 3] for y in range(self.h))

        def chunk(kind: bytes, body: bytes) -> bytes:
            return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", self.w, self.h, 8, 2, 0, 0, 0))
                         + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))

    def drawn(self, x: int, y: int, text: str, ink: int, ground: int, scale: int = 1) -> bool:
        """Is exactly this text, in this colour, at this place?"""
        return all(self.at(x + i * 8 * scale + px, y + py) == (ink if FONT[char][py // scale] & 0x80 >> px // scale else ground)
                   for i, char in enumerate(text) for py in range(16 * scale) for px in range(8 * scale))

    def read(self, x: int, y: int, cols: int, ground: int) -> str:
        """Recognise one row of text. A cell that is not exactly one letter reads as U+FFFD."""
        out = []
        for col in range(cols):
            cell = [[self.at(x + col * 8 + px, y + py) for px in range(8)] for py in range(16)]
            colours = {c for row in cell for c in row}
            back = T["C_ACCENT"] if cell[0][0] == T["C_ACCENT"] else ground       # the cursor is a solid block
            if colours - {back} and len(colours - {back}) > 1:
                out.append("\ufffd")
                continue
            out.append(LETTERS.get(tuple(sum(0x80 >> i for i, c in enumerate(row) if c != back) for row in cell), "\ufffd"))
        return "".join(out).rstrip()

    def terminal(self) -> str:
        return "\n".join(self.read(T["TERM_X"], T["TERM_Y"] + r * LINE_H + 1, COLS, T["C_PANEL"]) for r in range(ROWS))

    def side(self) -> str:
        first = T["LIST_Y"] + T["TITLE_H"] + 10
        return "\n".join(self.read(T["SIDE_X"] + T["PAD"], first + r * T["LIST_ROW"], T["SIDE_COLS"], T["C_PANEL"])
                         for r in range((T["LIST_H"] - T["TITLE_H"] - 20) // T["LIST_ROW"]))

    def bar(self) -> str:
        """The numbers at the right of the status bar."""
        return self.read(SIZE[0] - T["GAP"] - 72 * 8, (T["BAR_H"] - 16) // 2, 72, T["C_PANEL"])


# ---- talking to QEMU ----
KEYS = {" ": "spc", "\n": "ret", "\b": "backspace", "\t": "tab", "-": "minus", "=": "equal", ",": "comma", ".": "dot", "/": "slash",
        ";": "semicolon", "'": "apostrophe", "[": "bracket_left", "]": "bracket_right", "\\": "backslash", "`": "grave_accent",
        "\x03": "ctrl c", "PgUp": "pgup", "PgDn": "pgdn", "Caps": "caps_lock"}
SHIFTED = dict(zip('!@#$%^&*()_+{}|:"~<>?', "1234567890-=[]\\;'`,./"))


def key_names(char: str) -> list[str]:
    if char in SHIFTED:
        return ["shift"] + key_names(SHIFTED[char])
    if len(char) == 1 and char.isupper():
        return ["shift", char.lower()]
    return KEYS.get(char, char).split()


class Qmp:
    def __init__(self, port: int):
        for _ in range(100):
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=20)
                break
            except OSError:
                time.sleep(0.05)
        else:
            raise RuntimeError("QEMU's control port did not open")
        self.file = self.sock.makefile("rw", encoding="utf-8")
        self.file.readline()
        self.run("qmp_capabilities")

    def run(self, command: str, **args) -> None:
        self.file.write(json.dumps({"execute": command, "arguments": args}) + "\n")
        self.file.flush()
        while line := self.file.readline():
            reply = json.loads(line)
            if "error" in reply:
                raise RuntimeError(f"{command}: {reply['error']['desc']}")
            if "return" in reply:
                return
        raise RuntimeError(f"QEMU closed during {command}")

    def press(self, char: str) -> None:
        self.run("send-key", **{"keys": [{"type": "qcode", "data": k} for k in key_names(char)], "hold-time": 15})
        time.sleep(0.04)

    def picture(self, folder: Path) -> Picture:
        path = folder / "screen.ppm"
        self.run("screendump", filename=str(path))
        return Picture(path)


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


# ---- checks on a picture: each returns a problem, or None ----
def frame_problem(p: Picture, version: str) -> str | None:
    if (p.w, p.h) != SIZE:
        return f"the picture is {p.w}x{p.h}"
    if len(set(struct.iter_unpack("3s", p.rgb))) < 6:
        return "the picture is blank"
    title_y = T["MAIN_Y"] + (T["TITLE_H"] - 16) // 2 + 1
    for x, y, text, ink in [(T["GAP"] + 26, 12, "SE OpenOS", "C_BRIGHT"), (T["GAP"] + 106, 12, f"alpha {version}", "C_DIM"),
                            (T["MAIN_X"] + T["PAD"], title_y, "console", "C_DIM"), (T["SIDE_X"] + T["PAD"], title_y, "memory", "C_DIM"),
                            (T["SIDE_X"] + T["PAD"], title_y + T["LIST_Y"] - T["MAIN_Y"], "processes", "C_DIM")]:
        if not p.drawn(x, y, text, T[ink], T["C_PANEL"]):
            return f"{text!r} is not drawn at {x},{y}"
    left, row = T["SIDE_X"] + T["PAD"], T["MEM_Y"] + T["TITLE_H"] + 24
    if not any(p.drawn(left + n * 16 + 8, row, "MiB used", T["C_DIM"], T["C_PANEL"]) for n in range(3, 8)):
        return "the memory figure has no unit"
    caption = p.read(left, row + 120, T["SIDE_COLS"], T["C_PANEL"])
    if not re.fullmatch(r"last 2 min +scale 0-\d+ MiB", caption) or len(caption) != T["SIDE_COLS"]:
        return f"the caption under the graph reads {caption!r}"
    if any(p.at(T["SIDE_X"] + T["SIDE_W"] - T["PAD"] + dx, y) != T["C_PANEL"] for dx in range(T["PAD"] - 1)
           for y in range(T["MEM_Y"] + T["TITLE_H"] + 1, T["MEM_Y"] + T["MEM_H"] - 8)):
        return "something is drawn in the right margin of the memory panel"
    return None


def panic_problem(p: Picture, _version: str) -> str | None:
    if not p.drawn(T["GAP"] + 26, 12, "SE OpenOS has stopped", T["C_DESK"], T["C_ALERT"]):
        return "the panic bar is missing"
    if not p.drawn(T["MAIN_X"] + T["PAD"], T["MAIN_Y"] + 11, "kernel panic", T["C_ALERT"], T["C_PANEL"]):
        return "the panel does not say 'kernel panic'"
    if any(p.at(x, y) == T["C_ACCENT"] for x in range(T["TERM_X"], T["TERM_X"] + 8) for y in range(T["TERM_Y"], T["TERM_Y"] + ROWS * LINE_H, LINE_H)):
        return "a stopped system still shows a cursor"
    return None


def text_problem(where: str, pattern: str):
    def check(p: Picture, _version: str) -> str | None:
        text = getattr(p, where)()
        return None if re.search(pattern, text) else f"the {where} does not show {pattern!r}. It reads:\n{text.rstrip()}"
    return check


def run_screen(qemu, s, elf, base_command, version, timeout=90):
    """Steps: ("wait", serial pattern), ("keys", text or [names]), ("serial", text), ("see", check), ("save", png path), ("do", function of the QMP connection)."""
    start = time.monotonic()
    port = free_port()
    cmd = [*base_command, *(DEVICES if s["devices"] is None else s["devices"]), "-qmp", f"tcp:127.0.0.1:{port},server=on,wait=off"]
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = bytearray()

    def reader():
        while chunk := proc.stdout.read1(4096):
            out.extend(chunk)
    thread = threading.Thread(target=reader, daemon=True)
    thread.start()

    def text():
        return out.decode("utf-8", "replace").replace("\r", "")
    problems = []
    limit = start + timeout
    with tempfile.TemporaryDirectory() as folder:
        try:
            qmp = Qmp(port)
            seen = 0                                        # each wait looks only at what came after the last one
            for kind, value in s["steps"]:
                if kind == "wait":
                    while not (hit := re.compile(value).search(text(), seen)):
                        if time.monotonic() > limit or proc.poll() is not None:
                            raise RuntimeError(f"serial output never showed {value!r}")
                        time.sleep(0.05)
                    seen = hit.end()
                elif kind == "keys":
                    for char in value:
                        qmp.press(char)
                elif kind == "serial":
                    type_into(proc.stdin, value.encode())
                    proc.stdin.flush()
                elif kind == "see":                         # drawing lags printing a little, so look again for a while
                    patience = time.monotonic() + 8
                    while problem := value(qmp.picture(Path(folder)), version):
                        if time.monotonic() > patience:
                            raise RuntimeError(problem)
                        time.sleep(0.1)
                elif kind == "save":
                    qmp.picture(Path(folder)).save_png(Path(value))
                elif kind == "pause":
                    time.sleep(value)
                elif kind == "do":                          # anything else, such as the pointer: a function of the connection
                    value(qmp)
        except (OSError, RuntimeError, ValueError) as problem:
            problems.append(str(problem))
            try:
                Picture(Path(folder) / "screen.ppm").save_png(ROOT / "TEST-RESULTS" / f"ALPHA-{version}" / "kernel" / f"{s['name']}-failed.png")
            except (OSError, ValueError):
                pass
        try:
            code = proc.wait(timeout=0.1 if problems else max(20, limit - time.monotonic()))
            if code:
                problems.append(f"QEMU exited with status {code}")
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            if not problems:
                problems.append("still running at the end (hang)")
    thread.join(5)
    log = text()
    problems += [f"missing: {p}" for p in s["want"] if not re.search(p, log)]
    problems += [f"should not appear: {p}" for p in s["forbid"] if re.search(p, log)]
    return dict(name=s["name"], passed=not problems, problems=problems, seconds=round(time.monotonic() - start, 1)), log


def screen(name, args="", steps=(), want=(), forbid=(), devices=None, ram="512M", cpus=4):
    return dict(name=name, args=args, ram=ram, cpus=cpus, cpu="cortex-a76", machine="virt", send=(), want=want, forbid=forbid,
                steps=steps, devices=devices)


def shows(pattern, where="terminal"):
    return ("see", text_problem(where, pattern))


def scenarios(suite: list[str], clean: list[str], fault: list[str]) -> list[dict]:
    frame, stopped = ("see", frame_problem), ("see", panic_problem)
    on = [r"\[ok\] screen: 1280x800", r"\[ok\] keyboard"]
    return [
        # Every self-test again with the screen thread drawing underneath.
        screen("screen-selftest-512M", "test=all", want=suite + on, forbid=clean),
        screen("screen-selftest-128M-1cpu", "test=all", ram="128M", cpus=1, want=suite + on, forbid=clean),
        screen("screen-desktop", steps=[
            ("wait", "openos> "), frame, shows(r"\ASE OpenOS generic"), shows(r"(?m)^\[ok\] screen: 1280x800$"), shows(r"(?m)^openos>$"),
            ("keys", "helpp\b\n"), ("wait", "shut down"), shows(r"(?m)^openos> help\nhelp      this list$"),
            ("keys", "run spin &\n"), ("wait", "Started as pid 1"), shows(r"(?m)^  1  spin +\d+%  +\d+ KiB$", "side"),
            shows(r"cpu \d+%    processes 1    mem \d+\.\d / 512 MiB    up 00:00:\d\d$", "bar"),
            shows(r"(?m)^  1  idle +\d+% +ready$", "side"),
            ("keys", "kill 1\n"), ("wait", "Killed"), shows("no programs running", "side"), shows("processes 0 ", "bar"),
            # Shift, caps lock and symbols, checked by what the kernel echoes back.
            ("keys", "Ab_1!"), ("keys", ["Caps"]), ("keys", "xY2"), ("keys", ["Caps"]), ("keys", "z~\"\n"),
            ("wait", r'Ab_1!Xy2z~": command not found'), shows(r'(?m)^Ab_1!Xy2z~": command not found$'),
            # Ctrl+C from the keyboard stops a running program.
            ("keys", "run spin\n"), ("pause", 0.4), ("keys", "\x03"), ("wait", "Killed"),
            # Both ways of typing work at once, and the serial port still echoes everything.
            ("serial", "version\r"), ("wait", "SE OpenOS Alpha"), shows("SE OpenOS Alpha"), frame,
            ("keys", "off\n")], want=on + ["Shutting down"], forbid=clean),
        screen("screen-scrollback", steps=[
            ("wait", "openos> "), ("keys", "version\nversion\nversion\n"),       # with three times help: a little over two screens of text
            ("keys", "help\n"), ("wait", "shut down"), ("keys", "help\n"), ("wait", "shut down"), ("keys", "help\n"), ("wait", "shut down"),
            shows(r"net       network address and connections\nopenos>$"), ("keys", ["PgUp", "PgUp"]), shows("SE OpenOS generic AArch64 kernel"),
            ("keys", ["PgDn", "PgDn"]), shows(r"net       network address and connections\nopenos>$"), ("keys", ["PgUp"]), shows("Type 'help'"),
            ("keys", "o"), shows(r"connections\nopenos> o$"), ("keys", "ff\n")], want=["Shutting down"], forbid=clean),
        screen("screen-panic", "test=panic", steps=[
            ("wait", "System halted"), stopped, shows("(?m)^KERNEL PANIC: requested by the test runner$"), ("keys", "x")]),
        screen("screen-fault", steps=[
            ("wait", "openos> "), ("keys", "help\nhelp\nhelp\n"), ("keys", ["PgUp"]), shows("SE OpenOS generic"),
            # While looking back at old lines, so the panic must return to the newest ones.
            ("serial", "crash\r"), ("wait", "System halted"), stopped,
            shows(r"(?m)^Cause:   memory access fault, write at 0x0000000000000008: address is not mapped"),
            shows(r"(?m)^ELR 0x[0-9a-f]{16}  SP  0x[0-9a-f]{16}"), shows(r"(?m)^x30 0x"), shows("(?m)^KERNEL PANIC: unrecoverable fault$"),
            ("keys", "x")], want=fault),
        screen("screen-overflow", "test=thread-overflow", steps=[
            ("wait", "System halted"), stopped, shows("STACK OVERFLOW in thread 'deep'"), ("serial", "x")], want=fault),
        # Each device alone. Without a screen a panic must still end by itself.
        # The size from outside. On an upright screen programs must learn at once that this is a phone, not only after settings were saved.
        screen("screen-upright", "screen=375x667", devices=["-device", "ramfb"], want=[r"\[ok\] screen: 375x667", r"phone\nFinished with status 0", "Shutting down"], forbid=clean,
               steps=[("wait", "openos> "), ("serial", "run apptest phone\r"), ("wait", "Finished with status"), ("serial", "off\r")]),
        screen("screen-bad-size", "screen=9999x9999", devices=["-device", "ramfb"], want=["is not usable. It stays 1280x800", r"\[ok\] screen: 1280x800", r"no-phone\nFinished with status 0", "Shutting down"], forbid=clean,
               steps=[("wait", "openos> "), ("serial", "run apptest no-phone\r"), ("wait", "Finished with status"), ("serial", "off\r")]),
        screen("screen-only", devices=["-device", "ramfb"], steps=[("wait", "openos> "), frame, ("serial", "off\r")],
               want=on[:1] + ["Shutting down"], forbid=clean + on[1:]),
        screen("keyboard-only", devices=DEVICES[2:], steps=[("wait", "openos> "), ("keys", "ticks\n"), ("wait", r"\d+ ticks"), ("keys", "crash\n")],
               want=on[1:] + fault, forbid=on[:1]),
        screen("keyboard-old-interface", devices=["-device", "ramfb", "-device", "virtio-keyboard-device"], steps=[
            ("wait", "openos> "), ("serial", "off\r")], want=["Shutting down"], forbid=clean + on[1:]),
        screen("mouse-is-not-a-keyboard", devices=["-device", "virtio-mouse-device", *DEVICES[4:]], steps=[
            ("wait", "openos> "), ("serial", "off\r")], want=["Shutting down"], forbid=clean + on),
    ]
