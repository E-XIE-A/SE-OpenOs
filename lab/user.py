"""Somebody at a real keyboard and pointer: random, but the same for the same seed. Every key press and move goes
through QEMU's virtual devices, so the drivers are part of the test. kernel/lab_user.c does the same thousands of
times faster from inside, without the devices."""
from __future__ import annotations
import random
import time

SIZE = (1280, 800)
LETTERS = "abcdefghijklmnopqrstuvwxyz0123456789"
PROGRAMS = ("files", "editor", "terminal", "monitor", "settings", "notices", "clock", "uptime", "ls", "lamps", "lantern", "edit", "te", "s", "")
LINES = ("ls /bin", "cat /home/welcome | wc", "find / | sort | wc", "spin", "sleep 1 &", "tooltest", "cp /bin/ls /home/ls", "sort /home/ls | wc", "exit", "log")
NAMES = {" ": "spc", "\n": "ret", "/": "slash", "|": "shift backslash", "&": "shift 7", ".": "dot", "-": "minus"}


class User:
    def __init__(self, qmp, seed: int):
        self.qmp, self.rng = qmp, random.Random(f"user {seed}")
        self.held: list[str] = []
        self.buttons: set[str] = set()
        self.at = (SIZE[0] // 2, SIZE[1] // 2)
        self.acts = 0

    # ---- fingers ----
    def _send(self, *events) -> None:
        self.qmp.run("input-send-event", events=list(events))
        time.sleep(self.rng.choice((0.002, 0.01, 0.03)))        # sometimes faster than the machine can follow

    def key(self, name: str, down: bool) -> None:
        self.held = [k for k in self.held if k != name] + ([name] if down else [])
        self._send({"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": name}}})

    def tap(self, *names: str) -> None:
        for name in names:
            self.key(name, True)
        for name in reversed(names):
            self.key(name, False)

    def write(self, text: str) -> None:
        for char in text:
            self.tap(*NAMES.get(char, char).split())

    def move(self, x: int, y: int) -> None:
        self.at = (min(max(x, 0), SIZE[0] - 1), min(max(y, 0), SIZE[1] - 1))
        self._send(*({"type": "abs", "data": {"axis": axis, "value": -(-value * 32768 // size)}}
                     for axis, value, size in zip("xy", self.at, SIZE)))

    def button(self, name: str, down: bool) -> None:
        (self.buttons.add if down else self.buttons.discard)(name)
        self._send({"type": "btn", "data": {"down": down, "button": name}})

    def click(self, name: str = "left") -> None:
        self.button(name, True)
        self.button(name, False)

    def let_go(self) -> None:
        """Hands off. The machine may have missed that a key went up while it was too busy, so tap each of those once more."""
        for name in {*self.held, "alt", "shift", "ctrl"}:
            time.sleep(0.05)
            self.tap(name)
        for name in list(self.buttons):
            self.button(name, False)
        time.sleep(0.2)

    # ---- habits ----
    def anywhere(self) -> tuple[int, int]:
        return self.rng.randrange(SIZE[0]), self.rng.randrange(SIZE[1])

    def launch(self) -> None:
        self.tap(*self.rng.choice((("alt", "spc"), ("f1",))))
        time.sleep(self.rng.choice((0.0, 0.1, 0.4)))
        self.write(self.rng.choice(PROGRAMS))
        for _ in range(self.rng.randrange(3)):
            self.tap("down")
        self.tap("ret")

    def arrange(self) -> None:
        keys = self.rng.choice((("alt", "tab"), ("alt", "shift", "tab"), ("alt", "m"), ("alt", str(self.rng.randrange(1, 10))), ("f2",), ("f3",)))
        if self.rng.random() < 0.5:
            keys = ("alt", *(("shift",) if self.rng.random() < 0.5 else ()), self.rng.choice(("up", "down", "left", "right")))
        for _ in range(self.rng.choice((1, 1, 2, 25))):
            self.tap(*keys)

    def drag(self) -> None:
        self.move(*self.anywhere())
        if self.rng.random() < 0.6:                             # by the title of a window that was just opened
            slot = self.rng.randrange(6)
            self.move(180 + slot * 36, 104 + slot * 36)
        self.button("left", True)
        for _ in range(self.rng.randrange(1, 8)):
            self.move(*self.anywhere())
        self.button("left", False)

    def point(self) -> None:
        for _ in range(self.rng.randrange(1, 5)):
            self.move(*self.anywhere())
        if self.rng.random() < 0.3:
            self.click(self.rng.choice(("wheel-up", "wheel-down")))
        else:
            self.click(self.rng.choice(("left", "left", "left", "right", "middle")))

    def type_something(self) -> None:
        kind = self.rng.randrange(4)
        if kind == 0:
            self.write(self.rng.choice(LINES) + "\n")
        elif kind == 1:
            self.write("".join(self.rng.choices(LETTERS + " ", k=self.rng.randrange(1, 12))))
        elif kind == 2:
            self.tap("ctrl", self.rng.choice("acdlosz"))
        else:
            for _ in range(self.rng.randrange(1, 8)):
                self.tap(self.rng.choice(("up", "down", "left", "right", "pgup", "pgdn", "home", "end", "ret", "tab", "esc", "backspace", "delete")))

    def act(self) -> None:
        self.acts += 1
        self.rng.choice((self.launch, self.launch, self.arrange, self.arrange, self.drag, self.point, self.point, self.type_something, self.type_something,
                         lambda: self.tap("alt", "w"), lambda: self.tap("f4"), lambda: self.tap("alt", "shift", "w")))()
