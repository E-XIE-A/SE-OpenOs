"""Takes the pictures for the guides again: documentation/screenshots/alpha-VERSION-*.png. Needs QEMU.

Run: python3 tests/take_screenshots.py [NAMES]
"""
import sys
import tempfile
from pathlib import Path

import app_scenarios as app
import new_disk
import run_kernel_qemu as runner
import screen_qemu

FOLDER = runner.ROOT / "documentation" / "screenshots"
TODO = b"""Things to do

- water the plants
- call the workshop about the lamp
- back up the disk

Notes can be written here and saved with Ctrl+S.
The file is replaced in one step, so there is
always a complete copy on the disk.
"""
FILES = [("/home/letters", None), ("/home/journal", b"Monday\n" * 900), ("/home/recipes", b"Bread\n" * 300), ("/home/todo", TODO)]


def keys(times, *names):
    return [app.combo(*names)] * times


def save(name):
    return "save", FOLDER / f"alpha-{runner.VERSION}-{name}.png"


def pictures() -> dict:
    ready = ("wait", "openos> ")
    return {
        "desktop": [
            ready, *app.launch("files"), app.tabs("1 console 2 files"), ("keys", ["down", "down", "\n"]), ("keys", ["down", "down", "down"]),
            *keys(3, "alt", "left"), *app.launch("editor"), app.tabs("1 console 2 files 3 editor"), app.combo("ctrl", "o"), ("keys", "home/todo\n"), ("pause", 0.5), ("keys", ["down"] * 8 + ["end"]),
            *keys(2, "alt", "down"), *app.launch("clock"), *keys(12, "alt", "right"), *keys(3, "alt", "up"), app.combo("alt", "1"), app.combo("alt", "m"),
            app.combo("alt", "3"), app.move(1010, 740), ("pause", 1.5)],
        "launcher": [ready, app.combo("alt", "spc"), ("see", app.launcher_open), app.move(1100, 700), ("pause", 1)],
        "settings": [
            ready, *app.launch("settings"), app.tabs("1 console 2 settings"), ("keys", ["right", "right", "\n"]), ("keys", "\t\t\t\t"), ("keys", ["\n"]),
            app.move(1100, 700), ("pause", 1)],
        "terminal-monitor": [
            ready, *app.launch("terminal"), app.tabs("1 console 2 terminal"), ("keys", "echo from one program to the next | upper | wc\n"), ("keys", "date\n"),
            ("keys", "spin &\n"), ("keys", "ps\n"), ("pause", 1), ("keys", "apptest die\n"), ("pause", 0.5), *app.launch("monitor"),
            app.tabs("1 console 2 terminal 3 monitor"), *keys(5, "alt", "right"), *keys(5, "alt", "down"), app.move(1100, 560), ("pause", 2)],
        "network": [
            ready, *app.launch("terminal"), app.tabs("1 console 2 terminal"), ("keys", "serve 8080 &\n"), ("pause", 0.5), ("keys", "\n"),
            ("keys", "fetch http://127.0.0.1:8080/\n"), ("pause", 1), ("keys", "cp /bin/rm /bin/ls\n"), ("keys", "ping 127.0.0.1\n"), ("pause", 4), app.move(1100, 700), ("pause", 1)],
        "panic": [
            ready, *app.launch("files"), *app.launch("terminal"), app.tabs("1 console 2 files 3 terminal"), ("serial", "crash\r"), ("wait", "System halted"),
            ("see", screen_qemu.panic_problem)],
    }


def main(names) -> int:
    qemu = runner.find_qemu()
    bad = 0
    for name, steps in pictures().items():
        if names and name not in names:
            continue
        end = [("keys", "x")] if name == "panic" else [("serial", "off\r")]
        s = screen_qemu.screen(name, "", [*steps, save(name), *end], devices=app.DEVICES)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "disk.img"
            new_disk.image(16, FILES).save(path)
            base = runner.command(qemu, extra=("-rtc", "base=2026-12-23T17:47:00", *runner.perm_scenarios.RNG), disk=path, net=runner.net_scenarios.USER_NETWORK)
            result, _ = screen_qemu.run_screen(qemu, s, runner.ELF, base, runner.VERSION)
        print(("saved " if result["passed"] else "FAILED ") + name, *result["problems"])
        bad += not result["passed"]
    return bool(bad)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
