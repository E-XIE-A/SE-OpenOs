"""Windows and programs, driven like a person would: real key presses and pointer moves through QEMU,
checked by reading the pixels. For run_kernel_qemu.py."""
from __future__ import annotations
import re
import struct
import sys
import time
from pathlib import Path

import screen_qemu
import storage_scenarios
from screen_qemu import T, shows

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

DEVICES = [*screen_qemu.DEVICES, "-device", "virtio-tablet-device"]
MOUSE = [*screen_qemu.DEVICES, "-device", "virtio-mouse-device"]
RAISED, STEEL, EDGE_ON = 0x171B1F, 0x7FA6C2, 0x3B434A          # as in app_screen.c and app_note.c
UPTIME = ROOT / "kernel" / "bin" / "uptime"
CLOCK = ROOT / "kernel" / "apps" / "clock"
LAMPS = ROOT / "kernel" / "addons" / "lamps"
ADDON = 400, 264                                                # the first line of the launcher's list


def built_in(words: bytes) -> bytes:
    """The program in kernel.elf that contains these words. It is not a file of its own unless the kernel was built here."""
    kernel = (ROOT / "kernel" / "kernel.elf").read_bytes()
    start = kernel.rfind(b"\x7fELF", 0, kernel.index(words))
    sections, = struct.unpack_from("<Q", kernel, start + 0x28)          # the table of sections comes last
    size, count = struct.unpack_from("<HH", kernel, start + 0x3A)
    return kernel[start:start + sections + size * count]
INK = {"accent": T["C_ACCENT"], "bright": T["C_BRIGHT"], "text": T["C_TEXT"], "dim": T["C_DIM"], "alert": T["C_ALERT"], "steel": STEEL}
GROUND = {"desk": T["C_DESK"], "panel": T["C_PANEL"], "raised": RAISED, "chosen": T["C_EDGE"]}


# ---- input ----
def combo(*keys):
    def do(qmp):
        qmp.run("send-key", **{"keys": [{"type": "qcode", "data": k} for k in keys], "hold-time": 20})
        time.sleep(0.08)
    return "do", do


def read(path):
    return path.read_bytes() if path.is_file() else b"missing"


def move(x, y):
    def do(qmp):
        qmp.run("input-send-event", events=[{"type": "abs", "data": {"axis": a, "value": -(-v * 32768 // size)}}
                                            for a, v, size in (("x", x, 1280), ("y", y, 800))])
        time.sleep(0.08)
    return "do", do


def push(dx, dy):
    def do(qmp):
        qmp.run("input-send-event", events=[{"type": "rel", "data": {"axis": a, "value": v}} for a, v in (("x", dx), ("y", dy))])
        time.sleep(0.08)
    return "do", do


def button(down):
    def do(qmp):
        qmp.run("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
        time.sleep(0.08)
    return "do", do


def click(x, y):
    return [move(x, y), button(True), button(False)]


# ---- what is on the screen ----
def at(slot, x, y):
    """Screen position of a place in the picture of the window that opened in this slot (app_window.c, place())."""
    return 140 + (slot - 1) % 6 * 36 + 1 + x, 92 + (slot - 1) % 6 * 36 + 37 + y


def text(where, words, ink="text", ground="panel"):
    """Exactly these letters, every pixel of them, at this place."""
    def check(p, _version):
        if p.drawn(*where, words, INK[ink], GROUND[ground]):
            return None
        return f"{words!r} is not at {where}; there is {p.read(*where, len(words), GROUND[ground])!r}"
    return "see", check


def nothing(where, n):
    def check(p, _version):
        found = p.read(*where, n, GROUND["panel"]).strip()
        return f"there is {found!r} at {where}" if found else None
    return "see", check


def pixel(x, y, color):
    return "see", lambda p, _v: None if p.at(x, y) == color else f"the pixel at {x},{y} is {p.at(x, y):06x}, not {color:06x}"


def pointer_at(x, y):
    def check(p, _version):
        ok = p.at(x, y) == T["C_DESK"] == p.at(x, y + 16) == p.at(x + 11, y + 11) and all(p.at(x + i, y + 9) == T["C_BRIGHT"] for i in range(1, 9))
        return None if ok else f"the pointer is not at {x},{y}"
    return "see", check


class Memory:
    """Remembers a part of the picture and later checks that it looks the same again."""
    def __init__(self, x, y, w, h):
        self.box, self.was = (x, y, w, h), None

    def grab(self, p):
        x, y, w, h = self.box
        return [p.rgb[(r * p.w + x) * 3:(r * p.w + x + w) * 3] for r in range(y, y + h)]

    def keep(self):
        def check(p, _version):
            self.was = self.grab(p)
        return "see", check

    def same(self):
        return "see", lambda p, _v: None if self.grab(p) == self.was else f"the area {self.box} does not look as before"


def tabs(words):
    """The list of windows in the status bar."""
    def check(p, _version):
        found = " ".join(p.read(T["GAP"] + 26 + 24 * 8, 12, 63, T["C_PANEL"]).split())
        return None if found == words else f"the status bar lists {found!r}, not {words!r}"
    return "see", check


def windows(count):
    """So many windows are open, by the numbers in the status bar (names do not fit when there are many)."""
    def check(p, _version):
        found = {int(n) for n in re.findall(r"\d+", p.read(T["GAP"] + 26 + 24 * 8, 12, 63, T["C_PANEL"]))}
        return None if found == set(range(1, count + 1)) else f"the status bar lists the windows {sorted(found)}, not 1 to {count}"
    return "see", check


def launch(name):
    """The launcher, a few letters and Enter; the next window takes the lowest free slot."""
    return [combo("alt", "spc"), ("see", launcher_open), ("keys", name + "\n")]


def launcher_open(p, _version):
    x, y = (1280 - 522) // 2, 40 + (760 - 442) * 2 // 5
    return None if p.drawn(x + 16, y + 11, "launcher", T["C_TEXT"], RAISED) else "the launcher is not open"


FULL = "The file cannot get any larger than 256 KiB."
LAST = [combo("alt", "1"), ("keys", "off\n")]
QUIT = [("serial", "off\r")]


def disk(*files):
    return storage_scenarios.formatted(4, [("/home", None), ("/home/note", b"one\ntwo\n"), ("/apps", None), *files])


def left_on_disk(want: dict, gone=()):
    def after(path):
        problems = storage_scenarios.clean(path)
        image = sefs.Image.load(path)
        for name, content in want.items():
            try:
                found = image.listing(name) if content is None else image.read(name)
            except sefs.SefsError as error:
                problems.append(str(error))
                continue
            if content is not None and found != content:
                problems.append(f"{name} holds {found!r}")
        for name in gone:
            if image.lookup(name)[3]:
                problems.append(f"{name} is still there")
        for folder in ("/", "/home", "/etc"):
            if folder == "/" or image.lookup(folder)[3]:
                problems += [f"left over: {folder} {n}" for n, *_ in image.listing(folder) if str(n).startswith(".new")]
        return problems
    return after


def scenarios(clean: list[str], fault: list[str]) -> list[dict]:
    def app(name, steps, files=(), after=None, devices=DEVICES, forbid=clean, want=("Shutting down",), args=""):
        s = screen_qemu.screen(name, args, [("wait", "openos> "), *steps] if not args else steps, want=list(want), forbid=forbid, devices=devices)
        return dict(s, disk=disk(*files), after=after or storage_scenarios.clean)
    under, title = Memory(700, 500, 60, 60), Memory(0, 0, 1280, 41)
    clock = [("/apps/clock", CLOCK.read_bytes() if CLOCK.is_file() else b"missing")]
    spin = r"(?m)^  \d  spin +\d+%"
    return [
        app("app-files", [
            *launch("files"), tabs("1 console 2 files"), text(at(1, 16, 14), "/", "bright"), text(at(1, 44, 54), "apps", "bright", "chosen"),
            ("keys", ["down"]), text(at(1, 44, 78), "home", "bright", "chosen"), ("keys", "\n"), text(at(1, 16, 14), "/home", "bright"),
            ("keys", "n"), ("keys", "work\n"), text(at(1, 16, 364), "Created work", "dim"), text(at(1, 44, 54), "work", "bright", "chosen"),
            # A name that is taken, then another one.
            ("keys", "r"), ("keys", "\b\b\b\bnote\n"), text(at(1, 16, 364), "That name is taken, or the folder is not empty.", "alert"),
            ("keys", "2\n"), text(at(1, 44, 54), "note2", "bright", "chosen"),
            # The button asks too, and Escape keeps the file.
            ("keys", "\t\t\t\t\n"), text(at(1, 16, 408), "Delete note2? This cannot be undone.", "bright"), ("keys", ["esc"]),
            text(at(1, 44, 54), "note2", "bright", "chosen"),
            # One file cannot take the name of another.
            ("keys", ["down"]), text(at(1, 44, 78), "note", "bright", "chosen"), ("keys", "r"), ("keys", "\b\b\b\bother\n"),
            text(at(1, 16, 364), "That name is taken, or the folder is not empty.", "alert"), ("keys", ["esc"]),
            # Enter alone chooses Cancel; only Delete deletes.
            ("keys", ["delete"]), text(at(1, 16, 408), "Delete note? This cannot be undone.", "bright"), ("keys", "\n"),
            text(at(1, 44, 78), "note", "bright", "chosen"), ("keys", ["delete"]), ("keys", "\t\n"),
            text(at(1, 16, 364), "Deleted note", "dim"), ("keys", "\b"), text(at(1, 16, 14), "/", "bright"),
            combo("alt", "w"), tabs("1 console"), ("keys", "off\n")],
            files=[("/home/other", b"keep me\n")], after=left_on_disk({"/home/note2": None, "/home/other": b"keep me\n"}, ["/home/note", "/home/work"])),
        app("app-editor", [
            *launch("files"), tabs("1 console 2 files"), ("keys", ["down"]), ("keys", "\n"), text(at(1, 16, 14), "/home", "bright"), ("keys", "\n"),
            tabs("1 console 2 files 3 editor"), text(at(2, 64, 52), "ne", "text", "raised"), text(at(2, 56, 70), "two"),
            ("keys", ["down", "end"]), ("keys", "!\nthree"), text(at(2, 56, 70), "two!"), text(at(2, 56, 88), "thre", "text", "raised"),
            text(at(2, 16 + 12 * 8, 14), "changed", "accent"),
            # Closing asks first, and Escape goes back.
            combo("alt", "w"), text(at(2, 16, 470), "There are unsaved changes.", "bright"), ("keys", ["esc"]),
            text(at(2, 16, 470), "line 3, column 6", "dim"), combo("ctrl", "s"), text(at(2, 720 - 16 - 10 * 8, 470), "Saved 15 B", "dim"),
            combo("alt", "w"), tabs("1 console 2 files"),
            # A new file: saving asks for its name, and warns before it replaces another.
            *launch("editor"), tabs("1 console 2 files 3 editor"), ("keys", "new"), combo("ctrl", "s"), ("keys", "home/note\n"),
            text(at(2, 28, 423), "That file exists. Once more replaces it.", "alert", "raised"), ("keys", "2"), ("keys", "\n"),
            text(at(2, 16, 14), "/home/note2", "bright"), ("keys", "x"), combo("alt", "w"), ("keys", "\t\n"), tabs("1 console 2 files"),
            *LAST], after=left_on_disk({"/home/note": b"one\ntwo!\nthree\n", "/home/note2": b"new"})),
        # A file of the largest size: there is no room for a tab, and the editor must say so and go on.
        app("app-editor-full", [
            ("keys", "run editor /home/full\n"), tabs("1 console 2 editor"), ("keys", ["right"]), text(at(1, 16, 470), "line 1, column 2", "dim"),
            ("keys", "\t"), text(at(1, 720 - 16 - len(FULL) * 8, 470), FULL, "alert"), ("keys", ["right"]), text(at(1, 16, 470), "line 1, column 3", "dim"),
            combo("alt", "w"), tabs("1 console"), ("keys", "off\n")], files=[("/home/full", b"a" * 262144)], after=left_on_disk({"/home/full": b"a" * 262144})),
        # As many programs as the system can hold, all from the file manager: it notices when the last one ends.
        app("app-files-many", [
            ("keys", "run files &\n"), tabs("1 console 2 files"), ("keys", ["down"]), ("keys", "\n"), text(at(1, 16, 14), "/home", "bright"),
            *[step for i in range(13) for step in (("keys", "\n"), windows(3 + i), combo("alt", "2"))],
            combo("alt", "shift", "tab"), combo("alt", "w"), windows(14), ("pause", 2), ("serial", "ps\r"), ("wait", "editor +alive"), ("serial", "off\r")],
            forbid=clean + ["editor +finished"], want=[r"(?s)(editor +alive.*){12}", "Shutting down"]),
        app("app-terminal", [
            *launch("terminal"), tabs("1 console 2 terminal"), text(at(1, 14, 10), "SE OpenOS shell. Type 'help'."), text(at(1, 14, 28), "sh>", "accent"),
            ("keys", "echo from a window | upper\n"), text(at(1, 14, 46), "FROM A WINDOW"),
            ("keys", "spin\n"), shows(spin, "side"), combo("ctrl", "c"), text(at(1, 14, 82 + 18), "sh: spin: killed"), text(at(1, 14, 118), "sh>", "accent"),
            ("keys", ["up", "up"]), ("keys", "\n"), text(at(1, 14, 136), "FROM A WINDOW"),
            # Wider with the keyboard; the window's right edge moves by 64 pixels.
            combo("alt", "shift", "right"), combo("alt", "shift", "right"), pixel(140 + 682 + 64 - 1, 300, EDGE_ON), pixel(140, 300, EDGE_ON),
            ("keys", "exit\n"), tabs("1 console"), shows("no programs running", "side"), ("keys", "off\n")]),
        app("app-pointer", [
            pointer_at(640, 400), move(400, 600), ("pause", 0.2), under.keep(), move(710, 510), pointer_at(710, 510), move(1100, 700), pointer_at(1100, 700), under.same(),
            *launch("files"), tabs("1 console 2 files"),
            # By the title to another place: what was under it comes back.
            move(300, 105), button(True), move(420, 255), button(False), text((276, 253), "files", "text", "raised"),
            shows(r"\ASE OpenOS generic AArch64 kernel\nBuild: .*\nThis is a generic QEMU kernel, not iPhone firmware\.\n"),
            move(430, 262), pointer_at(430, 262), *click(200, 700), pixel(45, 99, T["C_ACCENT"]), pixel(276, 260, T["C_PANEL"]),
            *click(340, 20), text((276, 253), "files", "text", "raised"),
            # The corner makes it larger; the buttons in the title hide and close it.
            move(260 + 602 - 4, 242 + 478 - 4), button(True), move(260 + 602 + 46, 242 + 478 + 16), button(False), pixel(260 + 602 + 50 - 1, 400, EDGE_ON),
            *click(260 + 652 - 5 - 42, 260), tabs("1 console 2 files"), text((24 + 16, 75), "console", "dim"),
            move(1100, 700), pointer_at(1100, 700), shows(r"(?m)^openos>$"),
            *click(340, 20), *click(260 + 652 - 5 - 14, 260), tabs("1 console"), shows("no programs running", "side"),
            # With everything hidden the desktop says how to go on.
            combo("alt", "m"), text((256, 412), "Alt+Space, or a click on SE OpenOS, opens the launcher.", "dim", "desk"), *click(40, 20), ("see", launcher_open),
            combo("alt", "spc"), tabs("1 console"), combo("alt", "1"), ("keys", "off\n")],
            want=[r"\[ok\] pointer: tablet", "Shutting down"]),
        app("app-mouse", [
            pointer_at(640, 400), push(40, -20), pointer_at(680, 380), push(-30000, -30000), pointer_at(0, 0),
            push(30000, 30000), pixel(1279, 799, T["C_DESK"]), *launch("settings"),
            text(at(1, 24, 24), "Accent colour", "bright"), ("keys", "\t" * 12 + "\n"), pixel(*at(1, 24 + 4 * 104 + 40, 236 + 26), T["C_ACCENT"]),
            push(-200, -200), push(-10, 0), ("pause", 0.2), combo("alt", "w"), tabs("1 console"), *LAST],
            devices=MOUSE, want=[r"\[ok\] pointer: mouse", "Shutting down"], after=left_on_disk({"/etc/settings": b"accent=copper\nclock=uptime\npointer=5\n"})),
        app("app-settings", [
            title.keep(), *launch("settings"), text(at(1, 24, 24), "Accent colour", "bright"), ("keys", ["right", "right"]), ("keys", "\n"),
            text(at(1, 24, 320), "Saved in /etc/settings.", "dim"), pixel(24, 13, STEEL), text((40, 403), "openos>", "steel"), ("keys", "\t\t\t\t"), ("keys", "\n"),
            shows(r"utc \d\d:\d\d$", "bar"), ("keys", ["right"]), ("keys", "\n"), shows(r"utc [ 1]\d:\d\d [ap]m$", "bar"),
            combo("alt", "w"), tabs("1 console"), pixel(24, 13, STEEL), *LAST],
            after=left_on_disk({"/etc/settings": b"accent=steel\nclock=12\npointer=3\n"})),
        app("app-settings-kept", [pixel(24, 13, STEEL), shows(r"utc \d\d:\d\d$", "bar"), *QUIT],
            files=[("/etc", None), ("/etc/settings", b"accent=steel\nclock=24\npointer=3\n")]),
        app("app-settings-damaged", [pixel(24, 13, T["C_ACCENT"]), shows(r"up 00:00:\d\d$", "bar"), *QUIT],
            files=[("/etc", None), ("/etc/settings", bytes(range(256)) * 40 + b"accent=99\nclock=\n")]),
        app("app-monitor", [
            ("keys", "run spin &\n"), ("wait", "Started as pid 1"), *launch("monitor"), text(at(1, 76, 54), "spin", "bright", "chosen"),
            ("keys", "\t\n"), text(at(1, 20, 368), "Stop spin? Unsaved work in it is lost.", "bright"), ("keys", "\n"),
            shows(spin, "side"), ("keys", "\t\n"), ("keys", "\t\n"), text(at(1, 20, 368), "Stopped.", "dim"),
            combo("alt", "1"), ("keys", "\n"), ("wait", r"\[pid 1\] Killed"), ("keys", "off\n")]),
        app("app-from-disk", [
            ("keys", "run /apps/clock &\n"), tabs("1 console 2 clock"), text(at(1, 36, 102), "since the system started", "dim"),
            shows(r"(?m)^  1  clock ", "side"), combo("alt", "w"), tabs("1 console"),
            *launch("clock"), tabs("1 console 2 clock"), combo("alt", "w"), tabs("1 console"),
            ("keys", "run /apps/bad\n"), ("wait", "/apps/bad: not a program this system can run"), ("keys", "run /home\n"), ("wait", "error -"),
            *launch("/apps/bad"), text((964 + 14, 776 - 4 - 80 + 28), "This is not a program that can", "text", "raised"),
            ("keys", "run /apps/none\n"), ("wait", "No program called '/apps/none'"), ("keys", "off\n")],
            files=[*clock, ("/apps/bad", b"\x7fELF" + bytes(500))]),
        # A command prints text, so it opens in a terminal: from the launcher and from the file manager.
        app("app-commands", [
            *launch("uptime"), tabs("1 console 2 terminal"), text(at(1, 14, 28), "sh>", "accent"), text(at(1, 14 + 4 * 8, 28), "/bin/uptime", "bright"),
            text(at(1, 14, 46), "up 0 days 00:0"), text(at(1, 14, 64), "sh>", "accent"), ("keys", "echo still here\n"), text(at(1, 14, 82), "still here"),
            *launch("files"), tabs("1 console 2 terminal 3 files"), ("keys", ["down", "down"]), text(at(2, 44, 102), "bin", "bright", "chosen"), ("keys", "\n"),
            text(at(2, 44, 54), "uptime", "bright", "chosen"), ("keys", "\n"), tabs("1 console 2 terminal 3 files 4 terminal"),
            text(at(3, 14 + 4 * 8, 28), "/bin/uptime", "bright"), text(at(3, 14, 46), "up 0 days 00:0"), text(at(3, 14, 64), "sh>", "accent"),
            ("keys", "exit\n"), tabs("1 console 2 terminal 3 files"), *LAST],
            files=[("/bin", None), ("/bin/uptime", UPTIME.read_bytes() if UPTIME.is_file() else b"missing")]),
        # A click must not run a script from somebody else's disk either.
        app("app-addons-script", [
            combo("alt", "spc"), ("see", launcher_open), ("keys", "lists"), text(ADDON, "dir", "bright", "chosen"), ("keys", "\n"), tabs("1 console 2 terminal"),
            text(at(1, 14 + 4 * 8, 28), "/addons/dir/dir", "bright"), text(at(1, 14, 46), "sh: /addons/dir/dir: not from this build"), combo("alt", "w"), *LAST],
            files=[("/home/note", b"precious\n"), ("/addons", None), ("/addons/on", b"dir\n;rm -r home\n"), ("/addons/dir", None), ("/addons/dir/dir", b"#!\necho gone > /home/note\n"), ("/addons/dir/about", b"lists a folder\n")],
            after=left_on_disk({"/home/note": b"precious\n"})),
        # Add-ons have a name and a line of text in the launcher, unless they are switched off.
        app("app-addons", [
            combo("alt", "spc"), ("see", launcher_open), ("keys", "lam"), text(ADDON, "lamps", "bright", "chosen"), text((ADDON[0] + 18 * 8, ADDON[1]), "nine lamps, nine switches", "dim", "chosen"),
            ("keys", "\n"), tabs("1 console 2 terminal"), text(at(1, 14 + 4 * 8, 28), "/addons/lamps/lamps", "bright"), text(at(1, 14, 46), "LAMPS"),
            combo("alt", "w"), tabs("1 console"), ("keys", "run /bin/addons off lamps\n"), ("wait", "status 0"),
            combo("alt", "spc"), ("see", launcher_open), ("keys", "lam"), text(ADDON, "Nothing with that name.", "dim"), combo("alt", "spc"),
            *launch("clock"), tabs("1 console 2 clock"), combo("alt", "w"), *LAST],                # "window" in its second line: no terminal
            files=[("/bin", None), ("/bin/addons", read(ROOT / "kernel" / "bin" / "addons")), ("/addons", None), ("/addons/on", b"lamps\nclock\n"), ("/addons/lamps", None), ("/addons/lamps/lamps", read(LAMPS / "lamps")), ("/addons/lamps/about", read(LAMPS / "about")),
                   ("/addons/clock", None), ("/addons/clock/clock", read(CLOCK)), ("/addons/clock/about", b"the time of day\nwindow\n")]),
        # A copy of the monitor that is not from this build. tests/perm_scenarios.py has signed ones.
        app("app-impostor", [
            ("keys", "run /apps/monitor\n"), ("wait", "/apps/monitor: not from this build"), ("keys", "run-unsigned /apps/monitor\n"), ("wait", "status 1"), tabs("1 console"),
            *launch("/apps/monitor"), text((964 + 14, 776 - 4 - 80 + 28), "Not from this build, so not", "text", "raised"), ("keys", "off\n")],
            files=[("/apps/monitor", built_in(b"It could not be stopped."))]),
        # Text programs get a terminal, where the shell starts them. A name that means more to the shell is not typed.
        app("app-text-program", [
            *launch("zz"), tabs("1 console 2 terminal"), text(at(1, 14, 10), "That file name has unusual characters"), text(at(1, 14, 46), "sh>", "accent"),
            ("pause", 0.5), nothing(at(1, 14 + 5 * 8, 46), 40),
            combo("alt", "w"), tabs("1 console"), ("keys", "off\n")],
            files=[("/bin", None), ("/bin/zz;rm -r home", b"\x7fELF")], after=left_on_disk({"/home/note": b"one\ntwo\n"})),
        app("app-messages", [
            ("keys", "run apptest die\n"), ("wait", "Stopped by a fault"), text((964 + 14, 776 - 4 - 80 + 28), "apptest stopped because of a", "text", "raised"),
            text((964 + 14, 776 - 4 - 80 + 46), "fault.", "text", "raised"), pixel(1100, 700, RAISED), combo("alt", "n"), tabs("1 console 2 notices"),
            text(at(1, 20 + 14 * 8, 12), "apptest stopped because of a fault.", "bright", "chosen"),
            pixel(1100, 700, T["C_PANEL"]), ("keys", ["esc"]), tabs("1 console"), ("keys", "off\n")]),
        # Everything on the screen while a program draws as fast as it can.
        app("app-flood", [
            ("keys", "run apptest flood &\n"), tabs("1 console 2 apptest"), move(1100, 700), combo("alt", "1"), ("keys", "echo\n"), shows("(?m)^echo: command not found$"),
            shows(r"up 00:00:\d[05]$", "bar"), combo("alt", "2"), combo("alt", "shift", "w"), tabs("1 console"), ("keys", "\n"), ("wait", r"\[pid 1\] Killed"), shows("no programs running", "side"), *QUIT]),
        app("app-panic", [
            *launch("files"), *launch("terminal"), tabs("1 console 2 files 3 terminal"), ("serial", "crash\r"), ("wait", "System halted"),
            ("see", screen_qemu.panic_problem), shows("(?m)^KERNEL PANIC: unrecoverable fault$"), ("keys", "x")], want=fault, forbid=[]),
        app("app-no-screen", [("keys", "run files\n"), ("wait", "This program needs a screen."), ("keys", "run apptest hold\n"), ("wait", "status 1"),
                              ("keys", "off\n")], devices=DEVICES[2:]),
        app("app-selftest", [], args="test=all", want=[r"SELFTEST: \d+ passed, 0 failed", "RESULT: PASS", r"\[ok\] pointer: tablet"]),
    ]
