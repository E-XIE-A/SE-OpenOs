"""The window. It shows state and asks questions; checks.py, disks.py and machine.py do the work."""
from __future__ import annotations
import contextlib
import queue
import threading
import time
import tkinter as tk
import traceback
import webbrowser
from pathlib import Path
from tkinter import filedialog, font, ttk

from app import checks, host, machine
from app.disks import SIZES_MB, DiskDamaged, DiskError, DiskExists, Disks, NotRefreshed, check_name, size_text, suggest_name, windows_name

# The same colours as kernel/theme.h.
DESK, PANEL, EDGE = "#090b0d", "#101316", "#22272c"
BRIGHT, TEXT, DIM = "#e3e6e8", "#aeb5bb", "#78818a"
ACCENT, ALERT = "#d4925c", "#e2675d"
RAISED, HOVER, WARM = "#1a1f23", "#262c32", "#e2a673"
NO_DISK, NEW_DISK = "No disk", "New disk"
NETWORK = {True: "Programs in SE OpenOS can reach the internet, this PC and your home network. Nothing they send is encrypted.",
           False: "Programs in SE OpenOS can reach nothing outside it."}
OLD_DISK = checks.ROOT / "disk.img"         # made by Run-Desktop.bat and Run-Kernel.bat
PAGES = (("start", "Start"), ("check", "Check this PC"), ("disks", "Disks"), ("iphone", "iPhone"))
IPHONE = "SE OpenOS cannot be installed on an iPhone"
IPHONE_WHY = "It is written for a pretend computer that QEMU provides, not for the chips inside an iPhone. iPhones also start only " \
             "software signed by Apple. No button, cable or setting in this app changes that."
IPHONE_MORE = (
    ("This app never talks to a phone",
     "It contains no USB or phone code. It cannot erase, unlock, back up or change a phone, and it cannot read anything from one. "
     "You can leave your iPhone unplugged."),
    ("Be careful with anyone who offers it",
     "Do not use kernel.elf with a phone tool: it would not start there. If a website or a person offers to put SE OpenOS on your "
     "iPhone, it did not come from this project."),
    ("What you can do instead",
     "The install-site folder holds a small demo that looks like a phone. It is an ordinary web page: you can open it in Safari and "
     "add it to the Home Screen, and iOS stays exactly as it is. INSTALL-ON-IPHONE.md in that folder explains the steps."),
)


def pick_font(root, *names) -> str:
    have = set(font.families(root))
    return next((n for n in names if n in have), names[-1])


def arrow_keys(buttons: list) -> None:
    """Arrow keys choose the next or previous of a group of radio buttons."""
    def move(event, step):
        on = [b for b in buttons if not b.instate(["disabled"])]
        if event.widget in on:
            target = on[(on.index(event.widget) + step) % len(on)]
            target.focus_set()
            target.invoke()
        return "break"
    for button in buttons:
        for key, step in (("<Up>", -1), ("<Left>", -1), ("<Down>", 1), ("<Right>", 1)):
            button.bind(key, lambda e, s=step: move(e, s))


class Panel(tk.Frame):
    """A box with a small title, like the ones on the SE OpenOS desktop."""

    def __init__(self, app, parent, title: str):
        super().__init__(parent, bg=PANEL, highlightthickness=1, highlightbackground=EDGE, highlightcolor=EDGE)
        self.head = tk.Frame(self, bg=PANEL, height=app.px(38))
        self.head.pack(fill="x", padx=app.px(16))
        self.head.pack_propagate(False)
        self.title = tk.Label(self.head, text=title, bg=PANEL, fg=DIM, font=app.mono, anchor="w")
        self.title.pack(side="left")
        tk.Frame(self, bg=EDGE, height=1).pack(fill="x")
        self.body = tk.Frame(self, bg=PANEL)
        self.body.pack(fill="both", expand=True, padx=app.px(16), pady=app.px(14))


class Scroller(tk.Frame):
    """A page that scrolls when the window is too short for it."""

    def __init__(self, app, parent):
        super().__init__(parent, bg=DESK)
        self.canvas = tk.Canvas(self, bg=DESK, highlightthickness=0, bd=0, yscrollincrement=app.px(24))
        self.bar = ttk.Scrollbar(self, command=self.canvas.yview, takefocus=0)
        self.canvas.configure(yscrollcommand=self._moved)
        self.canvas.pack(side="left", fill="both", expand=True)
        self.inside = tk.Frame(self.canvas, bg=DESK)
        self.item = self.canvas.create_window(0, 0, window=self.inside, anchor="nw")
        self.inside.bind("<Configure>", lambda e: self.canvas.configure(scrollregion=(0, 0, e.width, e.height)))
        self.canvas.bind("<Configure>", lambda e: self.canvas.itemconfigure(self.item, width=e.width))
        self.gap = app.px(12)

    def _moved(self, first, last):
        self.bar.set(first, last)
        if float(first) <= 0 and float(last) >= 1:
            self.bar.pack_forget()
        elif not self.bar.winfo_ismapped():
            self.bar.pack(side="right", fill="y", padx=(self.gap, 0), before=self.canvas)

    def scroll(self, units: int) -> None:
        if self.canvas.yview() != (0.0, 1.0):
            self.canvas.yview_scroll(units, "units")

    def show(self, widget) -> None:
        """Scroll until a widget that got the keyboard is visible."""
        top = widget.winfo_rooty() - self.inside.winfo_rooty()
        height, whole = self.canvas.winfo_height(), max(1, self.inside.winfo_height())
        seen = self.canvas.canvasy(0)
        if top < seen or top + widget.winfo_height() > seen + height:
            self.canvas.yview_moveto(max(0, top - height // 3) / whole)


class Dialog:
    """A question in the app's own colours. `yes` is True only when the person pressed the button that does it."""

    def __init__(self, app, title, text, do, entry=None, choices=None, check=None):
        self.app, self.title, self.yes, self.check = app, title, False, check
        self.value = self.choice = ""
        self.field, self.pick = tk.StringVar(value=entry or ""), tk.StringVar(value=choices[0] if choices else "")
        before = app.root.focus_lastfor()
        top = self.top = tk.Toplevel(app.root, bg=PANEL, highlightthickness=1, highlightbackground=EDGE, highlightcolor=EDGE)
        top.withdraw()
        top.title("SE OpenOS")
        top.transient(app.root)
        top.resizable(False, False)
        box = tk.Frame(top, bg=PANEL)
        box.pack(padx=app.px(24), pady=app.px(20))
        width = app.px(420)
        tk.Label(box, text=title, bg=PANEL, fg=BRIGHT, font=app.big, wraplength=width, justify="left").pack(anchor="w")
        tk.Label(box, text=text, bg=PANEL, fg=TEXT, font=app.body, wraplength=width, justify="left").pack(anchor="w", pady=(app.px(8), 0))
        focus = None
        if entry is not None:
            focus = ttk.Entry(box, textvariable=self.field, font=app.body, width=44)
            focus.pack(fill="x", pady=(app.px(14), 0), ipady=app.px(3))
            focus.select_range(0, "end")
            focus.icursor("end")
        if choices:
            row = tk.Frame(box, bg=PANEL)
            row.pack(anchor="w", pady=(app.px(12), 0))
            made = [ttk.Radiobutton(row, text=text, value=text, variable=self.pick, style="Seg.Toolbutton") for text in choices]
            for b in made:
                b.pack(side="left", padx=(0, app.px(6)))
            arrow_keys(made)
        self.error = tk.Label(box, bg=PANEL, fg=ALERT, font=app.body, wraplength=width, justify="left")
        row = self.row = tk.Frame(box, bg=PANEL)
        row.pack(anchor="e", pady=(app.px(20), 0))
        self.cancel = ttk.Button(row, text="Cancel", command=self.close)
        self.cancel.pack(side="left", padx=(0, app.px(8)))
        self.do = ttk.Button(row, text=do, style="Accent.TButton", command=self.accept)
        self.do.pack(side="left")
        if focus:
            focus.bind("<Return>", lambda e: self.accept())
        top.bind("<Escape>", lambda e: self.close())
        top.protocol("WM_DELETE_WINDOW", self.close)
        top.update_idletasks()
        root = app.root
        x = root.winfo_rootx() + (root.winfo_width() - top.winfo_reqwidth()) // 2
        y = root.winfo_rooty() + (root.winfo_height() - top.winfo_reqheight()) // 3
        top.geometry(f"+{max(0, x)}+{max(0, y)}")
        top.deiconify()
        host.dark_title_bar(top)
        top.wait_visibility()
        top.grab_set()
        # The safe button gets the keyboard, so Enter by habit never replaces or deletes anything.
        (focus or self.cancel).focus_force()
        app.dialog = self
        root.wait_window(top)
        app.dialog = None
        if before and before.winfo_exists():
            before.focus_force()

    def accept(self):
        if self.check:
            try:
                self.check(self.field.get())
            except DiskError as error:
                self.error.configure(text=str(error))
                self.error.pack(anchor="w", pady=(self.app.px(8), 0), before=self.row)
                return
        self.close(True)

    def close(self, yes=False):
        self.yes, self.value, self.choice = yes, self.field.get(), self.pick.get()
        self.field = self.pick = None       # tkinter variables must go on this thread, not in a worker's garbage collection
        self.top.destroy()


class App:
    def __init__(self, root: tk.Tk, home: Path, scale: float | None = None):
        self.root, self.home = root, home
        self.scale = scale or max(1.0, root.winfo_fpixels("1i") / 96)
        self.store, self.machine = Disks(home), machine.Machine(home)
        self.results, self.busy, self.dialog = queue.Queue(), "", None
        self.qemu, self.kernel, self.blocked, self.checked = None, b"", "", False
        self.shown, self.was_running, self.closing = None, False, False
        self.folder, self.listed, self.entries = "/", "", {}
        self.stale, self.told = False, ("", False)      # the list of files must be read again, and what to say then
        self._fonts_and_styles()
        root.title("SE OpenOS")
        root.configure(bg=DESK)
        across, down = root.winfo_screenwidth(), root.winfo_screenheight() - self.px(80)        # 80: title bar and taskbar
        width, height = min(self.px(1040), int(across * .96)), min(self.px(700), down)
        root.geometry(f"{width}x{height}+{(across - width) // 2}+{(down - height) // 3}")
        root.minsize(min(width, self.px(860)), min(height, self.px(460)))
        self._header()
        self._nav()
        self.stage = tk.Frame(root, bg=DESK)
        self.stage.pack(side="left", fill="both", expand=True, padx=(0, self.px(20)), pady=self.px(20))
        self.pages = {name: getattr(self, f"_{name}_page")() for name, _ in PAGES}
        self._keys()
        root.protocol("WM_DELETE_WINDOW", self.close)
        self.icons = [self._icon(size) for size in (64, 32, 16)]
        root.iconphoto(True, *self.icons)
        self.show("start")
        self.refresh_disks()
        root.update_idletasks()
        host.dark_title_bar(root)
        self.run_checks()
        self._tick()

    def px(self, n: float) -> int:
        return round(n * self.scale)

    # ---- looks ----
    def _fonts_and_styles(self):
        root = self.root
        sans = pick_font(root, "Segoe UI", "Open Sans", "Noto Sans", "DejaVu Sans")
        mono = pick_font(root, "Cascadia Mono", "Consolas", "DejaVu Sans Mono", "Courier New")
        make = lambda family, size, weight="normal": font.Font(root=root, family=family, size=-self.px(size), weight=weight)  # noqa: E731
        self.body, self.small, self.big = make(sans, 14), make(sans, 13), make(sans, 18)
        self.mono, self.strong = make(mono, 13), make(sans, 14, "bold")
        s = ttk.Style(root)
        s.theme_use("clam")
        s.configure(".", background=PANEL, foreground=TEXT, font=self.body, bordercolor=EDGE, lightcolor=PANEL, darkcolor=PANEL,
                    troughcolor=DESK, fieldbackground=DESK, focuscolor=PANEL, insertcolor=ACCENT, selectbackground=EDGE, selectforeground=BRIGHT)

        def button(name, back, fore, over, ring, off=PANEL):
            s.configure(name, background=back, foreground=fore, bordercolor=back if back == ACCENT else EDGE, lightcolor=back, darkcolor=back,
                        focuscolor=back, padding=(self.px(14), self.px(6)), relief="raised", anchor="center", width=0, shiftrelief=0)
            state = [("disabled", off), ("pressed", back), ("active", over)]
            edge = [("disabled", off), ("focus", ring), ("active", over)]
            s.map(name, background=state, foreground=[("disabled", DIM)], bordercolor=[("disabled", EDGE), ("focus", ring)],
                  lightcolor=edge, darkcolor=edge, focuscolor=state, relief=[])
        button("TButton", RAISED, BRIGHT, HOVER, ACCENT)
        button("Accent.TButton", ACCENT, DESK, WARM, BRIGHT)
        s.configure("Accent.TButton", font=self.strong)
        button("Head.TButton", PANEL, TEXT, HOVER, ACCENT)      # small, for panel titles
        s.configure("Head.TButton", font=self.small, padding=(self.px(10), self.px(1)))
        for name, back, pad in (("Seg.Toolbutton", RAISED, (12, 6)), ("Nav.Toolbutton", DESK, (12, 8))):
            s.configure(name, background=back, foreground=TEXT, bordercolor=back, lightcolor=back, darkcolor=back, focuscolor=back,
                        padding=tuple(map(self.px, pad)), relief="raised", anchor="w" if name[0] == "N" else "center")
            state = [("selected", EDGE if name[0] == "S" else PANEL), ("active", HOVER if name[0] == "S" else PANEL)]
            s.map(name, background=state, foreground=[("disabled", DIM), ("selected", BRIGHT), ("active", BRIGHT)], focuscolor=state,
                  relief=[], **{k: [("focus", ACCENT), *([("selected", ACCENT)] if name[0] == "S" and k == "bordercolor" else []), ("disabled", EDGE), *state]
                                for k in ("bordercolor", "lightcolor", "darkcolor")})
        s.configure("TEntry", foreground=BRIGHT, padding=(self.px(8), self.px(5)), lightcolor=DESK, darkcolor=DESK)
        s.map("TEntry", bordercolor=[("focus", ACCENT)], lightcolor=[("focus", DESK)], darkcolor=[("focus", DESK)],
              fieldbackground=[("disabled", PANEL)], foreground=[("disabled", DIM)])
        s.configure("TCombobox", foreground=BRIGHT, background=DESK, arrowcolor=TEXT, arrowsize=self.px(18), padding=(self.px(8), self.px(6)),
                    lightcolor=DESK, darkcolor=DESK)
        s.map("TCombobox", bordercolor=[("focus", ACCENT)], lightcolor=[("focus", ACCENT)], darkcolor=[("focus", ACCENT)],
              fieldbackground=[("disabled", PANEL), ("readonly", DESK)], foreground=[("disabled", DIM), ("readonly", BRIGHT)],
              selectbackground=[("readonly", DESK), ("disabled", PANEL)], selectforeground=[("disabled", DIM), ("readonly", BRIGHT)],
              background=[("disabled", PANEL)], arrowcolor=[("disabled", EDGE)])
        for key, value in dict(background=DESK, foreground=TEXT, selectBackground=EDGE, selectForeground=BRIGHT, font=self.body,
                               borderWidth=0, highlightThickness=0).items():
            root.option_add(f"*TCombobox*Listbox.{key}", value)
        s.configure("Vertical.TScrollbar", background=EDGE, troughcolor=PANEL, bordercolor=PANEL, lightcolor=EDGE, darkcolor=EDGE,
                    arrowcolor=PANEL, arrowsize=self.px(10), gripcount=0, relief="flat")
        s.map("Vertical.TScrollbar", background=[("disabled", PANEL), ("active", DIM)], lightcolor=[("disabled", PANEL)], darkcolor=[("disabled", PANEL)])
        s.layout("Vertical.TScrollbar", [("Vertical.Scrollbar.trough", dict(sticky="ns", children=[
            ("Vertical.Scrollbar.thumb", dict(expand="1", sticky="nswe"))]))])
        s.configure("Treeview", background=DESK, fieldbackground=DESK, foreground=TEXT, rowheight=self.px(28), bordercolor=EDGE,
                    lightcolor=DESK, darkcolor=DESK, relief="flat", font=self.body)
        s.map("Treeview", background=[("selected", EDGE)], foreground=[("disabled", DIM), ("selected", BRIGHT)], bordercolor=[("focus", ACCENT)],
              lightcolor=[("focus", ACCENT)], darkcolor=[("focus", ACCENT)])
        s.layout("Treeview.Item", [("Treeitem.padding", dict(sticky="nswe", children=[("Treeitem.text", dict(sticky="we"))]))])
        s.configure("Treeview.Cell", padding=(self.px(10), 0))

    @staticmethod
    def _mark(n: int, t: int):
        """The mark from the SE OpenOS desktop, as boxes in a square of n with lines of t."""
        c = max(1, n // 7)
        return ((0, 0, n, t), (0, 0, t, n), (0, n - t, n, n), (n - t, 0, n, n // 3), (n - t, n - n // 3, n, n),
                (n // 2 - c, n // 2 - c, n // 2 + c, n // 2 + c))

    def _icon(self, size: int) -> tk.PhotoImage:
        icon = tk.PhotoImage(master=self.root, width=size, height=size)
        icon.put(DESK, to=(0, 0, size, size))
        edge = size // 5
        for box in self._mark(size - 2 * edge, max(2, size // 12)):
            icon.put(ACCENT, to=tuple(edge + n for n in box))
        return icon

    def _header(self):
        bar = tk.Frame(self.root, bg=DESK, height=self.px(44))
        bar.pack(fill="x")
        bar.pack_propagate(False)
        tk.Frame(self.root, bg=EDGE, height=1).pack(fill="x")
        n = self.px(14)
        mark = tk.Canvas(bar, width=n, height=n, bg=DESK, highlightthickness=0)
        for box in self._mark(n, max(2, self.px(2))):
            mark.create_rectangle(*box, fill=ACCENT, width=0)
        mark.pack(side="left", padx=(self.px(20), self.px(12)))
        try:
            version = (checks.ROOT / "VERSION").read_text(encoding="utf-8").strip()[:12]
        except (OSError, UnicodeDecodeError):
            version = "?"
        tk.Label(bar, text="SE OpenOS", bg=DESK, fg=BRIGHT, font=self.mono).pack(side="left")
        tk.Label(bar, text=f"alpha {version}", bg=DESK, fg=DIM, font=self.mono).pack(side="left", padx=self.px(4))
        self.meter = tk.Label(bar, bg=DESK, fg=DIM, font=self.mono)
        self.meter.pack(side="right", padx=self.px(20))

    def _nav(self):
        nav = tk.Frame(self.root, bg=DESK, width=self.px(188))
        nav.pack(side="left", fill="y", pady=self.px(20))
        nav.pack_propagate(False)
        self.page, self.marks, self.nav = tk.StringVar(value="start"), {}, {}
        for name, title in PAGES:
            row = tk.Frame(nav, bg=DESK)
            row.pack(fill="x", padx=(0, self.px(20)), pady=(0, self.px(4)))
            self.marks[name] = tk.Frame(row, bg=DESK, width=self.px(3))
            self.marks[name].pack(side="left", fill="y")
            b = ttk.Radiobutton(row, text=title, value=name, variable=self.page, style="Nav.Toolbutton", command=lambda n=name: self.show(n))
            b.pack(side="left", fill="x", expand=True)
            self.nav[name] = b
        arrow_keys(list(self.nav.values()))
        self.working = tk.Label(nav, bg=DESK, fg=DIM, font=self.small, wraplength=self.px(150), justify="left", anchor="w")
        self.working.pack(side="bottom", fill="x", padx=self.px(15))

    def _keys(self):
        root = self.root
        for i, (name, _) in enumerate(PAGES, 1):
            root.bind(f"<Alt-Key-{i}>", lambda e, n=name: (self.show(n), self.nav[n].focus_set(), "break")[2])
        root.bind("<F5>", lambda e: self.run_checks())
        root.bind_class("TButton", "<Return>", lambda e: e.widget.invoke())
        for name in ("check", "iphone"):
            page = self.pages[name]
            for widget in (page.canvas, self.nav[name]):
                widget.bind("<Prior>", lambda e, p=page: p.scroll(-8))
                widget.bind("<Next>", lambda e, p=page: p.scroll(8))

        def wheel(event):
            page = self.pages[self.page.get()]
            if isinstance(page, Scroller) and event.widget.winfo_toplevel() is root:
                page.scroll(-1 if event.num == 4 or event.delta > 0 else 1)
        for name in ("<MouseWheel>", "<Button-4>", "<Button-5>"):
            root.bind(name, wheel)

        def focused(event):
            page = self.pages[self.page.get()]
            if isinstance(page, Scroller) and str(event.widget).startswith(str(page.inside)):
                page.show(event.widget)
        root.bind("<FocusIn>", focused)

    def show(self, name: str):
        self.page.set(name)
        for other, page in self.pages.items():
            page.pack_forget()
            self.marks[other].configure(bg=ACCENT if other == name else DESK)
        self.pages[name].pack(fill="both", expand=True)

    def _button(self, parent, text, command, style="TButton", **pack):
        b = ttk.Button(parent, text=text, command=command, style=style)
        b.pack(**{"side": "left", "padx": (0, self.px(8)), **pack})
        return b

    @staticmethod
    def _fit_bar(bar, beside, first, last):
        """Show a scroll bar only when there is something to scroll."""
        bar.set(first, last)
        if float(first) <= 0 and float(last) >= 1:
            bar.pack_forget()
        elif not bar.winfo_ismapped():
            bar.pack(side="right", fill="y", before=beside)

    # ---- start page ----
    def _start_page(self):
        page = tk.Frame(self.stage, bg=DESK)
        top = Panel(self, page, "computer")
        top.pack(fill="x")
        row = tk.Frame(top.body, bg=PANEL)
        row.pack(fill="x")
        row.columnconfigure(2, weight=1)
        self.mode, self.memory, self.disk = tk.StringVar(value=machine.WINDOW), tk.StringVar(value="512 MB"), tk.StringVar()
        self.network, self.remark = tk.BooleanVar(value=True), ""

        def label(text, column):
            tk.Label(row, text=text, bg=PANEL, fg=DIM, font=self.small, anchor="w").grid(row=0, column=column, sticky="w", pady=(0, self.px(5)))
        label("Show it as", 0)
        both = tk.Frame(row, bg=PANEL)
        both.grid(row=1, column=0, sticky="nsw", padx=(0, self.px(16)))
        self.modes = [ttk.Radiobutton(both, text=text, value=value, variable=self.mode, style="Seg.Toolbutton")
                      for text, value in (("Desktop window", machine.WINDOW), ("Text only", machine.TEXT))]
        for b in self.modes:
            b.pack(side="left", fill="y", padx=(0, self.px(4)))
        arrow_keys(self.modes)
        label("Memory", 1)
        self.memory_box = ttk.Combobox(row, textvariable=self.memory, values=[f"{m} MB" for m in machine.MEMORY_MB], state="readonly", width=8, font=self.body)
        self.memory_box.grid(row=1, column=1, sticky="ns", padx=(0, self.px(16)))
        label("Disk", 2)
        self.disk_box = ttk.Combobox(row, textvariable=self.disk, state="readonly", width=14, font=self.body)
        self.disk_box.grid(row=1, column=2, sticky="nsew", padx=(0, self.px(16)))
        for box in (self.memory_box, self.disk_box):
            box.bind("<<ComboboxSelected>>", lambda e: e.widget.selection_clear())
        self.go = ttk.Button(row, text="Start", style="Accent.TButton", command=self.start_or_stop, width=11)
        self.go.grid(row=1, column=3, sticky="ns")
        net = tk.Frame(top.body, bg=PANEL)
        net.pack(fill="x", pady=(self.px(12), 0))
        tk.Label(net, text="Network", bg=PANEL, fg=DIM, font=self.small).pack(side="left", padx=(0, self.px(10)))
        self.networks = [ttk.Radiobutton(net, text=text, value=value, variable=self.network, style="Seg.Toolbutton", command=self.say_network)
                         for text, value in (("On", True), ("Off", False))]
        for b in self.networks:
            b.pack(side="left", padx=(0, self.px(4)))
        arrow_keys(self.networks)
        self.network_note = tk.Label(net, bg=PANEL, fg=DIM, font=self.small, justify="left", anchor="w")
        self.network_note.pack(side="left", fill="x", expand=True, padx=(self.px(8), 0))
        self.network_note.bind("<Configure>", lambda e: self.network_note.configure(wraplength=max(100, e.width - 6)))
        self.say_network()
        line = tk.Frame(top.body, bg=PANEL)
        line.pack(fill="x", pady=(self.px(12), 0))
        self.status = tk.Label(line, bg=PANEL, fg=TEXT, font=self.body, justify="left", anchor="w")
        self.status.pack(side="left", fill="x", expand=True)
        self.status.bind("<Configure>", lambda e: self.status.configure(wraplength=max(100, e.width - 6)))
        self.fix = ttk.Button(line, text="Show how to fix it", command=lambda: (self.show("check"), self.nav["check"].focus_set()))
        self.say("Checking this PC…")

        log = Panel(self, page, "console")
        log.pack(fill="both", expand=True, pady=(self.px(16), 0))
        self.copy = ttk.Button(log.head, text="Copy log", command=self.copy_log, style="Head.TButton")
        self.copy.pack(side="right")
        typing = tk.Frame(log.body, bg=PANEL)
        typing.pack(side="bottom", fill="x", pady=(self.px(12), 0))
        self.line = tk.StringVar()
        tk.Label(typing, text="Type here", bg=PANEL, fg=DIM, font=self.small).pack(side="left", padx=(0, self.px(10)))
        self.interrupt = ttk.Button(typing, text="Stop program", command=lambda: threading.Thread(target=self.machine.interrupt, daemon=True).start())
        self.interrupt.pack(side="right", padx=(self.px(8), 0))
        self.send = ttk.Button(typing, text="Send", command=self.send_line)
        self.send.pack(side="right")
        self.entry = ttk.Entry(typing, textvariable=self.line, font=self.mono)
        self.entry.pack(side="left", fill="both", expand=True, padx=(0, self.px(8)))
        self.entry.bind("<Return>", lambda e: self.send_line())
        area = tk.Frame(log.body, bg=PANEL)
        area.pack(fill="both", expand=True)
        self.log = tk.Text(area, bg=PANEL, fg=TEXT, font=self.mono, wrap="char", bd=0, padx=0, pady=0, state="disabled", height=4, width=20,
                           highlightthickness=1, highlightbackground=PANEL, highlightcolor=ACCENT, insertwidth=0, takefocus=1,
                           selectbackground=EDGE, selectforeground=BRIGHT, spacing1=self.px(1), spacing3=self.px(1), cursor="arrow")
        bar = ttk.Scrollbar(area, command=self.log.yview, takefocus=0)
        self.log.configure(yscrollcommand=lambda first, last: self._fit_bar(bar, self.log, first, last))
        self.log.pack(side="left", fill="both", expand=True)
        self.log.bind("<Button-1>", lambda e: self.log.focus_set())       # so that Ctrl+C copies what is selected
        for widget in (typing, self.send, self.interrupt):
            widget.lift()                   # Tab goes from top to bottom and from left to right
        self.log.tag_configure("prompt", foreground=ACCENT)
        self.log.tag_configure("typed", foreground=BRIGHT)
        self.log.tag_configure("dim", foreground=DIM)
        self.log.tag_configure("bad", foreground=ALERT)
        self._show_log("What SE OpenOS prints appears here.\n")
        return page

    def say(self, text: str, bad=False, fix=False):
        self.status.configure(text=text, fg=ALERT if bad else TEXT)
        if fix:
            self.fix.pack(side="right", padx=(self.px(12), 0), before=self.status)
        else:
            self.fix.pack_forget()

    def say_network(self):
        self.network_note.configure(text=NETWORK[self.network.get()])

    def say_running(self):
        self.say(("Running. Click in the SE OpenOS window and type help. If it keeps your mouse, press Ctrl+Alt+G." if self.machine.mode == machine.WINDOW
                  else "Running. Type help below and press Enter.") + (f" {self.remark}" if self.remark else ""), bad=bool(self.remark))

    def _show_log(self, text: str):
        """Redraw only from the first changed line."""
        old = self.shown if self.shown is not None else ""
        if text == old and self.shown is not None:
            return
        same = 0
        if text.startswith(old):
            same = len(old)
        elif old[:2000] == text[:2000]:
            low, high = 0, min(len(old), len(text))
            while low < high:
                middle = (low + high + 1) // 2
                low, high = (middle, high) if old[:middle] == text[:middle] else (low, middle - 1)
            same = low
        same = text.rfind("\n", 0, same) + 1
        line = text.count("\n", 0, same) + 1
        at_end = self.log.yview()[1] >= .999
        self.log.configure(state="normal")
        self.log.delete(f"{line}.0", "end")
        if line > 1:
            self.log.insert("end", "\n")
        rest = text[same:].split("\n")
        for i, row in enumerate(rest):
            end = "\n" if i < len(rest) - 1 else ""
            prompt = next((p for p in ("openos> ", "sh> ") if row.startswith(p)), "")
            if prompt:
                self.log.insert("end", prompt, "prompt", row[len(prompt):] + end, "typed")
            elif row.startswith("[ok]"):
                self.log.insert("end", "[ok]", "dim", row[4:] + end)
            else:
                self.log.insert("end", row + end, "bad" if "KERNEL PANIC" in row or "KERNEL FAULT" in row else "")
        self.log.configure(state="disabled")
        if at_end:
            self.log.see("end")
        self.shown = text

    def copy_log(self):
        self.root.clipboard_clear()
        self.root.clipboard_append(self.machine.text)
        self.copy.configure(text="Copied")
        self.root.after(1500, lambda: self.copy.configure(text="Copy log"))

    def send_line(self):
        text = self.line.get()
        if not self.machine.running or not self.machine.ready:
            return
        if len(text) > machine.LINE_MAX or not all(" " <= c <= "~" for c in text):
            self.say(f"SE OpenOS understands plain English letters, digits and signs, up to {machine.LINE_MAX} in a line.", bad=True)
            return
        self.line.set("")
        self.say_running()
        self.log.see("end")
        threading.Thread(target=self.machine.send_line, args=(text,), daemon=True).start()

    def start_or_stop(self):
        if self.busy:
            return
        if self.machine.running:
            self.work("Shutting down…", self.machine.stop)
            return
        if self.blocked or not self.checked:
            return
        choice, mode, memory, network = self.disk.get(), self.mode.get(), int(self.memory.get().split()[0]), self.network.get()
        self.remark = ""

        def prepare():
            kernel, check = checks.read_kernel()                # again: the file may have changed since the check
            if check.state == checks.FIX:
                raise machine.MachineError(check.detail)
            if choice == NEW_DISK:
                name = "My disk"
                if not self.store.path(name).exists():
                    self.store.create(name, 16)
                return kernel, self.store.path(name)
            if choice == NO_DISK:
                return kernel, None
            try:
                self.store.refresh(choice)                      # the programs of this version, for a disk from an older one
            except DiskDamaged as error:
                raise DiskError(f"{choice} is damaged, so SE OpenOS was not started. Restore a backup on the Disks page, "
                                "or choose another disk.") from error
            except NotRefreshed as error:                       # the user's files are fine, so start and say it
                self.remark = str(error)
            return kernel, self.store.path(choice)

        def ready(result):
            kernel, path = result
            self.refresh_disks(path.stem if path else "")
            try:
                self.machine.start(self.qemu.path, kernel, mode, memory, path, network)     # on the main thread: see host.spawn
            except machine.MachineError as error:
                self.say(str(error), bad=True)
                return
            self.was_running = True
            self.say("Starting…")
            self.entry.focus_set()
        self.work("Getting ready…", prepare, ready, lambda error: self.say(str(error), bad=True))

    # ---- check page ----
    def _check_page(self):
        page = Scroller(self, self.stage)
        self.check_panels = {}
        for title in ("this pc", "system files"):
            panel = Panel(self, page.inside, title)
            panel.pack(fill="x", pady=(0, self.px(16)))
            self.check_panels[title] = panel
        self.again = ttk.Button(self.check_panels["this pc"].head, text="Check again", command=self.run_checks, style="Head.TButton")
        self.again.pack(side="right")
        tk.Label(page.inside, text="This app only looks. It never downloads or installs anything.", bg=DESK, fg=DIM, font=self.small).pack(anchor="w")
        return page

    def run_checks(self):
        def look():
            self.store.clean_up() if not self.checked else None
            qemu = checks.ask_qemu(checks.find_qemu())
            kernel, kernel_check = checks.read_kernel()
            pc = [checks.check_python(), checks.check_qemu(qemu), checks.check_space(self.home)]
            files = [kernel_check, checks.check_app_files(), checks.check_versions(), *checks.check_disks(self.store)]
            return qemu, pc, [f for f in files if f]
        if not self.busy:
            self.work("Checking…", look, self._checked)

    def _checked(self, result):
        self.qemu, pc, files = result
        self.checked = True
        for title, found in (("this pc", pc), ("system files", files)):
            body = self.check_panels[title].body
            for child in body.winfo_children():
                child.destroy()
            for i, check in enumerate(found):
                self._check_row(body, check, i)
        wrong = [c for c in pc + files if c.state == checks.FIX]
        self.blocked = wrong[0].detail if wrong else ""
        self.nav["check"].configure(text=f"Check this PC  ({len(wrong)})" if wrong else "Check this PC")
        if not self.machine.running:
            if wrong:
                self.say(f"SE OpenOS cannot start yet. {self.blocked}", bad=True, fix=True)
            else:
                self.say("Ready. Press Start.")
        self._buttons()
        if self.root.focus_lastfor() is self.root:      # nothing was chosen yet
            (self.fix if wrong else self.go).focus_set()
        self.refresh_disks()

    def _check_row(self, body, check, i):
        row = tk.Frame(body, bg=PANEL)
        row.pack(fill="x", pady=(self.px(12) if i else 0, 0))
        colour = {checks.OK: DIM, checks.NOTE: ACCENT, checks.FIX: ALERT}[check.state]
        tk.Label(row, text=f"[{check.state}]", bg=PANEL, fg=colour, font=self.mono, width=7, anchor="nw").pack(side="left", anchor="n")
        text = tk.Frame(row, bg=PANEL)
        text.pack(side="left", fill="x", expand=True)

        def line(words, colour, face):
            made = tk.Label(text, text=words, bg=PANEL, fg=colour, font=face, justify="left", anchor="w")
            made.pack(fill="x")
            made.bind("<Configure>", lambda e: made.configure(wraplength=max(100, e.width - 6)))
        line(check.title, BRIGHT, self.body)
        line(check.detail, TEXT, self.small)
        if check.help:
            line(check.help, TEXT if check.state == checks.FIX else DIM, self.small)
        if check.link:
            ttk.Button(text, text=f"Open {check.link.split('/')[2]}", command=lambda: webbrowser.open(check.link)).pack(anchor="w", pady=(self.px(8), self.px(2)))

    # ---- disks page ----
    def _tree(self, parent, columns, pick, enter=None):
        """A list. Its rows have numbers, and `keys` says what each row stands for: names from a disk can be anything."""
        area = tk.Frame(parent, bg=PANEL)
        area.pack(fill="both", expand=True)
        tree = ttk.Treeview(area, columns=[c for c, _, _ in columns], show="", selectmode="browse", height=2)
        for name, width, anchor in columns:
            tree.column(name, width=self.px(width), minwidth=self.px(40), stretch=anchor == "w", anchor=anchor)
        bar = ttk.Scrollbar(area, command=tree.yview, takefocus=0)
        tree.configure(yscrollcommand=lambda first, last: self._fit_bar(bar, tree, first, last))
        tree.pack(side="left", fill="both", expand=True)
        tree.keys = {}
        tree.bind("<<TreeviewSelect>>", lambda e: pick())
        if enter:
            tree.bind("<Return>", lambda e: enter())
            tree.bind("<Double-1>", lambda e: enter())
        return tree

    def _disks_page(self):
        page = tk.Frame(self.stage, bg=DESK)
        page.columnconfigure(0, weight=5, uniform="c")
        page.columnconfigure(1, weight=6, uniform="c")
        page.rowconfigure(0, weight=1, uniform="r")
        page.rowconfigure(1, weight=1, uniform="r")
        gap = self.px(16)

        def buttons(panel, tree):
            """A row under the list. Made after the list, so that Tab reaches the list first."""
            row = tk.Frame(panel.body, bg=PANEL)
            row.pack(side="bottom", fill="x", pady=(self.px(10), 0), before=tree.master)
            return row

        def small(panel, text, command):
            b = ttk.Button(panel.head, text=text, command=command, style="Head.TButton")
            b.pack(side="right", padx=(self.px(6), 0))
            return b
        left = Panel(self, page, "disks")
        left.grid(row=0, column=0, sticky="nsew", padx=(0, gap), pady=(0, gap))
        self.b_add = small(left, "Add file…", self.add_disk)
        self.b_new = small(left, "New…", self.new_disk)
        self.b_add.lift()
        self.disk_list = self._tree(left.body, (("name", 150, "w"), ("size", 80, "e")), self._disk_picked)
        row = buttons(left, self.disk_list)
        self.b_backup = self._button(row, "Back up", self.backup_disk)
        self.b_check = self._button(row, "Check", self.check_disk)
        saved = Panel(self, page, "backups")
        saved.grid(row=1, column=0, sticky="nsew", padx=(0, gap))
        small(saved, "Open folder", self.open_folder)
        self.backup_list = self._tree(saved.body, (("name", 230, "w"),), lambda: self._buttons(), self.restore_backup)
        self.b_restore = self._button(buttons(saved, self.backup_list), "Restore…", self.restore_backup)
        right = self.files_panel = Panel(self, page, "files")
        right.grid(row=0, column=1, rowspan=2, sticky="nsew")
        self.up = small(right, "Up", self.folder_up)
        self.file_list = self._tree(right.body, (("name", 200, "w"), ("size", 90, "e")), lambda: self._buttons(), self.open_item)
        self.file_list.bind("<BackSpace>", lambda e: self.folder_up())
        row = buttons(right, self.file_list)
        self.b_in = self._button(row, "Copy in…", self.copy_in)
        self.b_out = self._button(row, "Copy out…", self.copy_out)
        self.disk_note = tk.Label(right.body, bg=PANEL, fg=TEXT, font=self.small, justify="left", anchor="w")
        self.disk_note.pack(side="bottom", fill="x", pady=(self.px(10), 0), before=self.file_list.master)
        self.disk_note.bind("<Configure>", lambda e: self.disk_note.configure(wraplength=max(100, e.width - 6)))
        return page

    def note(self, text: str, bad=False):
        self.disk_note.configure(text=text, fg=ALERT if bad else TEXT)

    @staticmethod
    def _picked(tree) -> str:
        """What the selected row stands for."""
        return tree.keys.get(tree.selection()[0], "") if tree.selection() else ""

    @staticmethod
    def _fill(tree, rows, choose=""):
        """rows: (key, text, ...). Selects the row with the key `choose`, or the first."""
        tree.delete(*tree.get_children())
        tree.keys = {str(i): key for i, (key, *_) in enumerate(rows)}
        for i, (_, *values) in enumerate(rows):
            tree.insert("", "end", iid=str(i), values=values)
        if rows:
            App.choose(tree, choose if choose in tree.keys.values() else rows[0][0])

    @staticmethod
    def choose(tree, key):
        row = next(i for i, k in tree.keys.items() if k == key)
        tree.selection_set(row)
        tree.focus(row)
        tree.see(row)

    def refresh_disks(self, select: str = "", say: str = "", backup: str = ""):
        """Read the lists again. `say` appears when the files are listed."""
        try:
            found, saved = self.store.disks(), self.store.backups()
        except DiskError as error:
            self.note(str(error), bad=True)
            return
        self._fill(self.disk_list, [(d.name, d.name, size_text(d.size)) for d in found], select or self._picked(self.disk_list))
        self._fill(self.backup_list, [(str(d.path), d.name) for d in saved], backup or self._picked(self.backup_list))
        choices = ([d.name for d in found] or [NEW_DISK]) + [NO_DISK]
        self.disk_box.configure(values=choices)
        if select in choices or self.disk.get() not in choices:
            self.disk.set(select if select in choices else choices[0])
        self.list_later(say)

    def list_later(self, say: str = "", bad=False):
        """_tick lists the files once, when no job has the disk."""
        self.stale, self.told = True, (say, bad)

    def _disk_picked(self):
        if self._picked(self.disk_list) != self.listed:
            self.list_later()

    def _list_files(self):
        name, (say, bad) = self._picked(self.disk_list), self.told
        if name != self.listed:
            self.listed, self.folder = name, "/"
        self.stale, self.told = False, ("", False)
        rows, self.entries = [], {}
        if not name:
            say = "No disk yet. Press New to make one, or press Start: it makes one for you."
            if OLD_DISK.is_file():
                say += " To keep the files from Run-Desktop.bat, press Add file and choose disk.img."
        elif self.machine.running and self.machine.disk == name:
            say = f"SE OpenOS is using {name}. Shut it down to see and copy files."
        else:
            try:
                for entry, folder, size in self.store.files(name, self.folder):
                    self.entries[entry] = folder
                    rows.append((entry, entry + ("/" if folder else ""), "folder" if folder else size_text(size)))
                say = say or ("" if rows else "This folder is empty. Copy in puts a file here.")
            except DiskError as error:
                say, bad = say or str(error), True
        self.files_panel.title.configure(text=f"files  {self.folder}" if name else "files")
        self._fill(self.file_list, rows, self._picked(self.file_list))
        self.note(say, bad)
        self._buttons()

    def open_item(self):
        name = self._picked(self.file_list)
        if self.entries.get(name):
            self.folder = f"{self.folder.rstrip('/')}/{name}"
            self.list_later()
        elif name:
            self.copy_out()

    def folder_up(self):
        if self.folder != "/":
            self.folder = self.folder.rpartition("/")[0] or "/"
            self.list_later()

    def _buttons(self):
        """Only offer what can work now."""
        running, busy = self.machine.running, bool(self.busy)
        name = self._picked(self.disk_list)
        free = name and not busy and not (running and self.machine.disk == name)
        item = self._picked(self.file_list)
        for button, on in ((self.b_new, not busy), (self.b_add, not busy), (self.b_check, free), (self.b_backup, free), (self.b_in, free),
                           (self.b_out, free and item and not self.entries.get(item)), (self.up, free and self.folder != "/"),
                           (self.b_restore, not busy and self._picked(self.backup_list)), (self.again, not busy),
                           (self.go, not busy and (running or (self.checked and not self.blocked))),
                           (self.send, running and self.machine.ready), (self.interrupt, running and self.machine.ready),
                           (self.entry, running and self.machine.ready), (self.copy, bool(self.machine.text)), (self.disk_box, not busy and not running),
                           (self.memory_box, not running), *((m, not running) for m in (*self.modes, *self.networks))):
            button.state(["!disabled"] if on else ["disabled"])
        self.go.configure(text="Shut down" if running else "Start")

    # These wrap the system file windows so tests can answer them.
    def pick_file(self, title, types=(("All files", "*"),), **more) -> str:
        return filedialog.askopenfilename(parent=self.root, title=title, filetypes=types, **more) or ""

    def pick_save(self, title, name) -> str:
        """The system asks before replacing a file."""
        return filedialog.asksaveasfilename(parent=self.root, title=title, initialfile=name) or ""

    def ask(self, title, text, do, **more) -> Dialog:
        if self.root.state() == "iconic":
            self.root.deiconify()           # a question about a minimised window would stay hidden
        return Dialog(self, title, text, do, **more)

    def replace_first(self, job, title, text, done):
        """Run job(False). If something is in the way, ask, and only then run job(True)."""
        def failed(error):
            if not isinstance(error, DiskExists):
                self.note(str(error), bad=True)
            elif self.ask(title, text, "Replace").yes:
                self.work("Working…", lambda: job(True), done)
            else:
                self.note("Nothing was changed.")
        self.work("Working…", lambda: job(False), done, failed)

    def _free_name(self, name: str) -> str:
        used = {d.name.lower() for d in self.store.disks()}
        return next(n for n in (name, *(f"{name} {i}" for i in range(2, 9999))) if n.lower() not in used)

    def _new_name(self, name):
        if self.store.path(name).exists():
            raise DiskError(f"{name.strip()} already exists. Choose another name.")

    def new_disk(self):
        d = self.ask("New disk", "Give the disk a name and choose its size. The file takes up that much space on this PC.", "Create",
                     entry=self._free_name("My disk"), choices=[f"{s} MB" for s in SIZES_MB], check=self._new_name)
        if d.yes:
            name, size = check_name(d.value), int(d.choice.split()[0])
            self.work("Making the disk…", lambda: self.store.create(name, size), lambda _: self.refresh_disks(name))

    def add_disk(self):
        source = self.pick_file("Choose a SE OpenOS disk file", (("Disk files", "*.img"), ("All files", "*")),
                                **(dict(initialdir=str(OLD_DISK.parent)) if OLD_DISK.is_file() else {}))
        if source:
            d = self.ask("Add a disk", f"{Path(source).name} is copied into your disks folder. The original stays where it is.", "Add",
                         entry=self._free_name("Added disk"), check=self._new_name)
            if d.yes:
                name = check_name(d.value)
                self.work("Copying the disk…", lambda: self.store.add(Path(source), name), lambda _: self.refresh_disks(name))

    def check_disk(self):
        name = self._picked(self.disk_list)

        def done(health):
            if health.problems:
                self.list_later(f"{name} is damaged: {health.problems[0]}. Restore a backup if you have one.", bad=True)
            else:
                self.list_later(f"{name} is healthy. {health.summary}.")
        self.work("Checking the disk…", lambda: self.store.check(name), done)

    def backup_disk(self):
        name = self._picked(self.disk_list)
        self.work("Backing up…", lambda: self.store.backup(name), lambda path: self.refresh_disks(say=f"Backed up {name}.", backup=str(path)))

    def restore_backup(self):
        if not self._picked(self.backup_list) or self.busy:
            return
        backup = Path(self._picked(self.backup_list))
        d = self.ask("Restore a backup", f"{backup.stem}\n\nType the name of the disk to restore it to. A new name makes a new disk.", "Restore",
                     entry=self._picked(self.disk_list) or "My disk", check=check_name)
        if not d.yes:
            return
        name = check_name(d.value)

        def done(kept):
            self.refresh_disks(name, f"Restored {name}." + (" The disk as it was before is in the backups list." if kept else ""))
        self.replace_first(lambda yes: self.store.restore(backup, name, yes), f"Replace {name}?",
                           f"Everything on {name} goes back to how it was in this backup. The disk as it is now is backed up first.", done)

    @staticmethod
    def _file_name(name):
        if suggest_name(name) != name:
            raise DiskError(f"SE OpenOS cannot use that name. This one works: {suggest_name(name)}")

    def copy_in(self):
        name, source = self._picked(self.disk_list), self.pick_file("Choose a file to copy into SE OpenOS")
        if not source:
            return
        wanted = suggest_name(Path(source).name)
        if wanted != Path(source).name:
            d = self.ask("Name in SE OpenOS", "SE OpenOS uses short names without spaces or special letters. This file will be called:", "Copy in",
                         entry=wanted, check=self._file_name)
            if not d.yes:
                return
            wanted = d.value
        target = f"{self.folder.rstrip('/')}/{wanted}"
        self.replace_first(lambda yes: self.store.copy_in(name, Path(source), target, yes), f"Replace {wanted}?",
                           f"There is already a file called {wanted} on {name}. Its contents will be lost.",
                           lambda _: self.list_later(f"Copied {wanted} into {name}."))

    def copy_out(self):
        name, item = self._picked(self.disk_list), self._picked(self.file_list)
        if not item or self.entries.get(item) or self.busy:
            return
        target = self.pick_save("Save the file on this PC", windows_name(item))
        if target:
            source = f"{self.folder.rstrip('/')}/{item}"
            self.work("Copying…", lambda: self.store.copy_out(name, source, Path(target), overwrite=True),
                      lambda _: self.note(f"Saved {Path(target).name} on this PC."))

    def open_folder(self):
        try:
            self.home.mkdir(parents=True, exist_ok=True)
            host.open_folder(self.home)
        except OSError:
            self.note(f"Your disks and backups are in {self.home}")

    # ---- iphone page ----
    def _iphone_page(self):
        page = Scroller(self, self.stage)
        panel = Panel(self, page.inside, "iphone")
        panel.pack(fill="x")

        def line(words, colour, face, gap=0):
            made = tk.Label(panel.body, text=words, bg=PANEL, fg=colour, font=face, justify="left", anchor="w")
            made.pack(fill="x", pady=(0, self.px(gap)))
            made.bind("<Configure>", lambda e: made.configure(wraplength=min(self.px(640), max(100, e.width - 6))))
        line(IPHONE, ACCENT, self.big, 8)
        line(IPHONE_WHY, BRIGHT, self.body)
        for title, text in IPHONE_MORE:
            tk.Frame(panel.body, bg=EDGE, height=1).pack(fill="x", pady=self.px(18))
            line(title, BRIGHT, self.strong, 4)
            line(text, TEXT, self.body)
        return page

    # ---- work in the background ----
    def work(self, label, job, done=None, failed=None):
        """One job at a time. `done` and `failed` run on the main thread."""
        if self.busy:
            return
        self.busy = label
        self.working.configure(text=label)
        self._buttons()

        def run():
            try:
                self.results.put((done, job()))
            except (DiskError, machine.MachineError) as error:
                self.results.put((failed or self._failed, error))
            except Exception as error:
                self.results.put((self._failed, DiskError(f"Something unexpected went wrong: {error}")))
        threading.Thread(target=run, daemon=True).start()

    def _failed(self, error):
        self.note(str(error), bad=True)
        self.say(str(error), bad=True)

    def _tick(self):
        """The one timer: finished jobs, new output, and the end of a run."""
        if self.closing:
            return
        self.root.after(60, self._tick)         # first, because a job may open a dialog and stay in it
        try:
            then, value = self.results.get_nowait()
        except queue.Empty:
            pass
        else:
            self.busy = ""
            self.working.configure(text="")
            self._buttons()
            if then:
                then(value)
            if self.closing:
                return
            self._buttons()
        self._follow()
        if self.stale and not self.busy:
            self._list_files()

    def _follow(self):
        m = self.machine
        if m.process is not None:
            self._show_log(m.text)
        if m.running:
            up = int(time.monotonic() - m.started)
            self.meter.configure(text=f"mem {m.memory_mb} MB   disk {m.disk or 'none'}   up {up // 3600:02}:{up // 60 % 60:02}:{up % 60:02}")
            if self.was_running and m.ready and self.status.cget("text") == "Starting…":
                self.say_running()
                self._buttons()
                self.entry.focus_set()
                self.list_later()
        elif self.was_running and not m.reader.is_alive():
            self.was_running = False
            m.kill()                            # closes the pipes; nothing is left running
            text, bad = m.ending()
            self._show_log(m.text)
            self.say(text, bad=bad)
            self.meter.configure(text="")
            self._buttons()
            if self.root.focus_lastfor() in (self.entry, self.send, self.interrupt):
                self.go.focus_set()         # these are off now; the keyboard should not be stuck on them
            self.refresh_disks()

    def close(self):
        if self.dialog or self.closing:
            return
        if self.busy:
            self.working.configure(text=f"{self.busy} Closing when it is done.")
            self.root.after(200, self.close)
            return
        if self.machine.running:
            if not self.ask("Shut down SE OpenOS?", "SE OpenOS is running. It is shut down before this app closes. Files on its disk are kept.",
                            "Shut down and close").yes:
                return
            self.work("Shutting down…", self.machine.stop, lambda _: self.close())
            return
        self.closing = True
        self.root.destroy()


def run(home: Path) -> None:
    host.feel_at_home()
    root = tk.Tk(className="SE OpenOS")
    app = App(root, home)

    def surprised(*error):
        """A mistake in this app. There is no console to print it on, so keep it in a file and say so."""
        with contextlib.suppress(OSError):
            (home / "app-error.log").write_text("".join(traceback.format_exception(*error)), encoding="utf-8")
        app.say(f"Something in this app went wrong. The details are in {home / 'app-error.log'}", bad=True)
    root.report_callback_exception = surprised
    try:
        root.mainloop()
    finally:
        app.machine.kill()
