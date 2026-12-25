#!/usr/bin/env python3
"""Uses the real window of the desktop app: presses its buttons, types into it and answers its questions.
Started by test_app.py in a process of its own, because the Python that runs pytest may have no tkinter.

  app_window.py HOME [--no-qemu] [--shots PREFIX]
"""
import contextlib
import os
import subprocess
import sys
import time
import tkinter as tk
import traceback
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from app import checks, disks, ui  # noqa: E402

home = Path(sys.argv[1])
shots = sys.argv[sys.argv.index("--shots") + 1] if "--shots" in sys.argv else None
root = tk.Tk()
if "--no-qemu" in sys.argv:
    checks.find_qemu = lambda: None
app = ui.App(root, home)


def broken(*error):
    traceback.print_exception(*error)
    app.machine.kill()
    os._exit(3)


root.report_callback_exception = broken


# ---- tools ----
def until(true, what, seconds=60):
    end = time.monotonic() + seconds
    while not true():
        root.update()
        time.sleep(.01)
        assert time.monotonic() < end, f"never happened: {what}. Status: {app.status.cget('text')} / {note()}"


def idle():
    """Every job is done, every expected question was asked, and nothing else moves."""
    until(lambda: not app.busy and app.results.empty() and not app.stale and not app.dialog, "the job ends")
    for _ in range(8):
        root.update()
        time.sleep(.01)
    assert not questions, f"never asked: {questions[0][0]}"


def note():
    return app.disk_note.cget("text")


def status():
    return app.status.cget("text")


def shot(name):
    if shots:
        for _ in range(20):
            root.update()
            time.sleep(.02)
        subprocess.run(["import", "-window", "root", f"{shots}-{name}.png"], check=True)


def walk(widget):
    yield widget
    for child in widget.winfo_children():
        yield from walk(child)


def fits():
    """No text or button on show is cut off."""
    root.update()
    cut = [(w.cget("text"), w.winfo_width(), w.winfo_reqwidth(), w.winfo_height(), w.winfo_reqheight()) for w in walk(root)
           if isinstance(w, (ui.ttk.Button, ui.ttk.Radiobutton, tk.Label)) and w.winfo_viewable()
           and (w.winfo_width() < w.winfo_reqwidth() - 1 or w.winfo_height() < w.winfo_reqheight() - 1)]
    assert not cut, cut


def key(widget, name):
    """Press a key. Tk drops it while another program has the keyboard, as the QEMU window may for a moment."""
    end = time.monotonic() + 10
    while root.focus_get() is not widget:
        assert time.monotonic() < end, "another program keeps the keyboard: this test needs the app in front"
        widget.focus_force()
        root.update()
        time.sleep(.01)
    widget.event_generate(name)
    root.update()


# Ways to answer a question.
def yes(d): d.do.invoke()                                               # noqa: E704
def cancel(d): d.cancel.invoke()                                        # noqa: E704
def escape(d): key(d.top.focus_lastfor(), "<Escape>")                   # noqa: E704
def habit(d): key(d.top.focus_lastfor(), "<Return>")                    # noqa: E704  Enter, without reading


questions, answered = [], [None]
last_one = False                            # after the last question the window goes away


def answer():
    """Answers what the app asks. A question that is not expected is a failure."""
    d = app.dialog
    if d and d is not answered[0]:
        answered[0] = d
        assert questions, f"an unexpected question: {d.title}"
        title, how, value = questions.pop(0)
        assert d.title == title, (d.title, title)
        if value is not None:
            d.field.set(value)
        fits()
        shot("question-" + "".join(c for c in title.lower() if c.isalpha()))
        how(d)
    if questions or not last_one:
        root.after(20, answer)


def saved():
    """All that must not change by itself."""
    return {p: (p.stat().st_size, p.stat().st_mtime_ns) for folder in ("disks", "backups") for p in (home / folder).glob("*")}


def press(button, *expected):
    """expected: (title, how[, value])"""
    questions.extend((*q, None)[:3] for q in expected)
    root.update()
    assert not button.instate(["disabled"]), button.cget("text")
    button.invoke()
    idle()


def only_yes_does_it(button, title, *before):
    """Saying no in any way changes nothing."""
    for no in (cancel, escape):
        was = saved()
        press(button, *before, (title, no))
        assert saved() == was and not app.busy, (title, no.__name__)


# ---- what is tested ----
def every_page(name):
    for page, _ in ui.PAGES:
        app.show(page)
        idle()
        fits()
        shot(f"{name}-{page}")


def tab_order(first):
    widget, seen = first, []
    while widget not in seen:
        seen.append(widget)
        widget = widget.tk_focusNext()
    return seen


def keyboard():
    """Tab goes through every control that is on, the way the eye goes, and comes back. Arrow keys choose."""
    for page, _ in ui.PAGES:
        app.show(page)
        root.update()
        want = {w for w in walk(root) if isinstance(w, (ui.ttk.Button, ui.ttk.Radiobutton, ui.ttk.Entry, ui.ttk.Treeview))
                and w.winfo_viewable() and not w.instate(["disabled"])}
        order = tab_order(app.nav["start"])
        assert want <= set(order), (page, want - set(order))
        for parent in {w.winfo_parent() for w in order}:                # controls that stand in one row
            row = [w.winfo_rootx() for w in order if w.winfo_parent() == parent]
            assert row == sorted(row), (page, [str(w) for w in order])
    app.show("start")
    key(app.nav["start"], "<Down>")
    assert app.page.get() == "check" and app.pages["check"].winfo_ismapped() and root.focus_lastfor() is app.nav["check"]
    root.event_generate("<Alt-Key-3>")
    root.update()
    assert app.page.get() == "disks"
    app.show("start")
    key(app.modes[0], "<Right>")
    assert app.mode.get() == "phone" and root.focus_lastfor() is app.modes[1]
    key(app.modes[1], "<Right>")
    assert app.mode.get() == "text" and root.focus_lastfor() is app.modes[2]
    assert app.network.get() and "this PC and your home network" in status()        # on, and it says what that means
    key(app.networks[0], "<Right>")
    assert not app.network.get() and "nothing outside" in status()
    key(app.networks[1], "<Left>")
    assert app.network.get() and "home network" in status()


def without_qemu():
    assert "QEMU is not installed" in status() and app.go.instate(["disabled"]) and app.fix.winfo_ismapped()
    app.go.invoke()
    assert not app.machine.running and not app.busy and root.focus_lastfor() is app.fix
    fits()
    shot("missing-first")
    app.fix.invoke()
    assert app.page.get() == "check"
    every_page("missing")
    opened = []
    ui.webbrowser.open = opened.append
    [link] = [w for w in walk(app.check_panels["this pc"].body) if isinstance(w, ui.ttk.Button)]
    link.invoke()
    assert opened == [checks.QEMU_LINK]


def disk_page():
    app.show("disks")
    assert "No disk yet" in note() and app.disk.get() == ui.NEW_DISK
    only_yes_does_it(app.b_new, "New disk")
    press(app.b_new, ("New disk", habit, "My disk"))
    assert [d.name for d in app.store.disks()] == ["My disk"] and app.disk.get() == "My disk"

    def taken(d):
        d.do.invoke()
        assert "already exists" in d.error.cget("text") and d.top.winfo_exists()
        d.field.set("a/b")
        d.do.invoke()
        assert "letters" in d.error.cget("text") and d.top.winfo_exists()
        fits()
        escape(d)
    press(app.b_new, ("New disk", taken, "My disk"))
    assert len(app.store.disks()) == 1

    # Copy in: a name that SE OpenOS cannot use, then one that is taken.
    source = home / "Ünïcode näme.txt"
    source.write_text("first", encoding="utf-8")
    app.pick_file = lambda *a, **k: str(source)
    only_yes_does_it(app.b_in, "Name in SE OpenOS")
    press(app.b_in, ("Name in SE OpenOS", yes))
    assert app.store.files("My disk") == [*((name, True, 4096) for name in ("addons", "apps", "bin", "home")), ("Unicode_name.txt", False, 5)]
    source = home / "plain.txt"
    source.write_text("one")
    press(app.b_in)
    source.write_text("two two")
    only_yes_does_it(app.b_in, "Replace plain.txt?")
    assert "Nothing was changed" in note()
    press(app.b_in, ("Replace plain.txt?", habit))                      # the keyboard starts on Cancel
    assert ("plain.txt", False, 3) in app.store.files("My disk")
    press(app.b_in, ("Replace plain.txt?", yes))
    assert ("plain.txt", False, 7) in app.store.files("My disk")
    source = ""                                                         # closed the file window without choosing
    was = saved()
    app.pick_file = lambda *a, **k: ""
    press(app.b_in)
    press(app.b_add)
    assert saved() == was

    press(app.b_backup)
    assert "Backed up" in note() and len(app.store.backups()) == 1
    app.pick_save = lambda title, name: str(home / ("out " + name))
    app.choose(app.file_list, "plain.txt")
    press(app.b_out)
    assert (home / "out plain.txt").read_text() == "two two"
    app.pick_file = lambda *a, **k: str(app.store.backups()[0].path)
    only_yes_does_it(app.b_add, "Add a disk")
    press(app.b_add, ("Add a disk", yes, "Second"))
    assert app.store.files("Second") == app.store.files("My disk")
    app.store.path("Second").unlink()
    app.refresh_disks("My disk")
    idle()
    press(app.b_check)
    assert "My disk is healthy" in note(), note()


def strange_names():
    """A disk can hold any name, even one twice."""
    names = ["{", "a}b", "$x", "[exit]", "\\", 'q"q', "#;", " s p ", "007", "-x", "twice", "twice"]
    path = app.store.create("Strange", 16)
    image = disks.sefs.Image.load(path)
    for i, name in enumerate(names):
        image.add_entry(disks.sefs.ROOT, name, image.new_inode(disks.sefs.FILE, b"x" * i))
    image.save(path)
    app.show("disks")
    app.refresh_disks("Strange")
    idle()
    started_with = ["addons", "apps", "bin", "home"]                           # every new disk has these folders
    assert sorted(app.file_list.keys.values()) == sorted([*names, *started_with]) and len(app.file_list.get_children()) == len(names) + len(started_with)
    press(app.b_check)
    assert "two entries named twice" in note(), note()
    app.disk.set("Strange")
    press(app.go)
    assert "is damaged, so SE OpenOS was not started" in status() and not app.machine.running
    path.unlink()
    app.refresh_disks("My disk")
    idle()


def run_it():
    """Start, type, look at the disk while it is in use, and shut down."""
    path = app.store.path("My disk")
    image = disks.sefs.Image.load(path)
    image.write("/bin/ls", b"from another version")
    image.save(path)
    app.show("start")
    app.mode.set("text")
    app.memory.set("256 MB")
    app.networks[1].invoke()
    press(app.go)
    assert "-netdev" not in app.machine.process.args and all(b.instate(["disabled"]) for b in app.networks)
    assert disks.sefs.Image(bytearray(path.read_bytes())).read("/bin/ls") == (ROOT / "kernel" / "bin" / "ls").read_bytes()
    until(lambda: app.machine.ready and status().startswith("Running"), "SE OpenOS starts")
    assert app.machine.disk == "My disk" and "memory: 256 MiB" in app.machine.text
    assert app.go.cget("text") == "Shut down" and root.focus_lastfor() is app.entry
    for line, expect in (("cat /plain.txt", "two two"), ("write /made here", "openos> "), ("version", "SE OpenOS Alpha")):
        before = len(app.machine.text)
        app.line.set(line)
        key(app.entry, "<Return>")
        until(lambda: expect in app.machine.text[before + len(line):], expect, 20)
    order = tab_order(app.go)
    assert order[:6] == [app.go, app.copy, app.log, app.entry, app.send, app.interrupt], [str(w) for w in order]
    until(lambda: app.log.get("1.0", "end-1c") == app.machine.text, "the log shows all of the output")
    app.copy.invoke()
    assert root.clipboard_get() == app.machine.text
    app.line.set("ключ")
    app.send_line()
    assert "plain English" in status() and app.line.get() == "ключ"
    app.line.set("")
    app.say_running()
    fits()
    shot("running")
    app.show("disks")
    idle()
    assert "is using My disk" in note() and all(b.instate(["disabled"]) for b in (app.b_backup, app.b_in, app.b_check))
    fits()
    app.show("start")
    app.entry.focus_force()
    press(app.go)
    until(lambda: app.go.cget("text") == "Start", "it shuts down")
    idle()
    assert not app.machine.running and status() == "SE OpenOS shut down.", status()
    assert root.focus_lastfor() is app.go and "Shutting down" in app.log.get("1.0", "end")
    assert ("made", False, 5) in app.store.files("My disk")
    app.show("disks")
    idle()
    assert "made" in app.file_list.keys.values()


def go_back():
    """Restore. The disk as it is now becomes one more backup."""
    app.show("disks")
    app.choose(app.backup_list, str(app.store.backups()[-1].path))
    only_yes_does_it(app.b_restore, "Restore a backup")
    only_yes_does_it(app.b_restore, "Replace My disk?", ("Restore a backup", yes))
    press(app.b_restore, ("Restore a backup", yes), ("Replace My disk?", yes))
    assert "Restored My disk" in note() and len(app.store.backups()) == 2
    assert not any(name == "made" for name, *_ in app.store.files("My disk"))


def closing_ends_it():
    """This time with the QEMU window."""
    app.show("start")
    app.mode.set("window")
    press(app.go)
    until(lambda: app.machine.running and app.machine.ready and status().startswith("Running"), "it starts again")
    assert "[ok] screen" in app.machine.text and "[ok] keyboard" in app.machine.text
    pid = app.machine.process.pid
    for no in (cancel, escape, habit):
        questions.append(("Shut down SE OpenOS?", no, None))
        app.close()
        idle()
        assert app.machine.running and not app.machine.stopping and not app.closing, no.__name__
    global last_one
    last_one = True
    questions.append(("Shut down SE OpenOS?", yes, None))
    app.close()
    end = time.monotonic() + 30
    while not app.closing and time.monotonic() < end:
        with contextlib.suppress(tk.TclError):                          # the window goes away in the middle of this
            root.update()
    assert app.closing and not questions and app.machine.process.returncode is not None
    if sys.platform.startswith("linux"):
        assert not Path(f"/proc/{pid}").exists()


try:
    root.after(20, answer)
    until(lambda: app.checked, "the first check")
    idle()
    if "--no-qemu" in sys.argv:
        without_qemu()
    else:
        assert status() == ui.READY[True] and root.focus_lastfor() is app.go
        if (ROOT / checks.manifest.NAME).exists():                      # a release: nothing at all to remark
            words = [w.cget("text") for w in walk(app.pages["check"]) if isinstance(w, tk.Label)]
            assert "[ok]" in words and "[note]" not in words and "[fix]" not in words, words
        disk_page()
        every_page("ready")
        keyboard()
        strange_names()
        run_it()
        go_back()
        closing_ends_it()
except Exception as error:
    broken(type(error), error, error.__traceback__)
print("WINDOW TEST PASSED")
