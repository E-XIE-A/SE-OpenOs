#!/usr/bin/env python3
"""Does the laboratory notice when something is wrong? Plant one fault at a time in a temporary copy of the
kernel, build it, and run the case that must fail, and must fail for the right reason.

Needs clang, lld, make and QEMU. Run: python3 lab/planted.py [WORD ...]   (only faults whose name contains a word)
"""
from __future__ import annotations
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from lab import cases, machine, report  # noqa: E402

# name, file, old text, new text, cases to try until one notices, what the report must say
FAULTS = [
    ("leak: a page is lost now and then", "proc.c", "if (pa) { pmm_free(pa); p->pages--; }", "if (pa) { if (pa >> 14 & 31) pmm_free(pa); p->pages--; }",
     ["stress:1:80"], "memory pages lost"),
    ("leak: a page is kept when its page table cannot be made", "proc.c", "if (rc) { pmm_free(pa); return rc; }", "if (rc) return rc;",
     ["shortage:1:60", "shortage:2:60", "shortage:3:60"], "memory pages lost"),
    ("leak: an open file is forgotten", "handle.c", "if (old.ops->release) old.ops->release(old.obj);",
     "static int n; if (old.ops->release && ++n % 64) old.ops->release(old.obj);", ["stress:1:80"], "left open|memory pages lost|hang|never ended"),
    ("hang: the storage lock is not given back", "file.c", "    int64_t rc = 0;\n    if (out", "    int64_t rc = 0;\n    static int n;\n    if (++n == 300) return E_IO;\n    if (out",
     ["stress:1:80"], "hang|never ended"),
    ("hang: a wake-up is lost", "pipe.c", "if (n) thread_wake(&p->writers);", "static int c; if (n && ++c % 50) thread_wake(&p->writers);", ["stress:1:80"], "hang|never ended"),
    ("crash: a pipe is used although its page is missing", "pipe.c", "if (!pa) { process_pipes(owner, -1); return E_NOMEM; }", "",
     ["shortage:1:60", "shortage:2:60", "shortage:3:60"], "crash"),
    ("crash: only without a disk", "fs.c", "    if (!mounted) return E_IO;\n    if (!fs_path_ok", "    if (!mounted) return *(volatile int *)8;\n    if (!fs_path_ok", ["missing:1"], "crash"),
    ("crash: only with 4 GB", "pmm.c", "npages = size / PAGE_SIZE;", 'npages = size / PAGE_SIZE; if (npages > 260000) panic("too much");', ["shape:8"], "crash"),
    ("corrupted disk: a changed block is dropped", "fs.c", "if (buffers[i].dirty && write_block(", "if (buffers[i].dirty && buffers[i].block % 7 && write_block(",
     ["stress:1:80", "missing:1"], "disk:|file is not|next start"),
    ("corrupted disk: contents not flushed before their size", "fs.c", "if (data_waiting && blk_flush()) return offline();", "", ["cut-log:3:200", "cut-log:4:200"], "is damaged|is not what"),
    ("corrupted disk: journal not flushed", "fs.c", "j, 1) || blk_flush()) return offline();", "j, 1)) return offline();", ["cut-log:3:200", "cut-log:4:200"], "cut after"),
    ("corrupted disk: journal never replayed", "fs.c", "int rc = replay();", "(void)replay; int rc = 0;", ["missing:%d" % i for i in range(1, 9)], "next start"),
    ("lost save: the flush is not sent", "blk.c", "return can_flush ? request(T_FLUSH, 0, 0) : 0;", "return 0 * (int)can_flush;", ["cut-log:3:40"], "was saved, found|cut after"),
    ("lost error: failed writes are reported as good", "blk.c", "return status == 0 ? 0 : E_IO;", "return 0;", ["io-error:%d" % i for i in range(1, 9)], "next start"),
    ("late answer not noticed", "blk.c", "if (waited > TIMEOUT) return", "if (0) return", ["stall:1"], "did not notice|hang"),
    ("time: a late timer loses its deadline", "timer.c", "while (read_sysreg(cntvct_el0) >= next_deadline);", "while (0); if (read_sysreg(cntvct_el0) >= next_deadline + 20 * interval) next_deadline = ~0UL;",
     ["freeze:1"], "hang|never ended"),
    ("parked core spins", "entry.S", "    wfi                             /*", "    wfe                             /*", ["idle:0"], "idle machine uses"),
    ("slow: finding a free page takes longer", "pmm.c", "    irq_restore(flags);\n    if (pa) memset(", "    irq_restore(flags);\n    for (volatile int i = 0; i < 2000; i++) { }\n    if (pa) memset(",
     ["measure:0"], "fail time: 20000 pages"),
    ("slow: every system call", "proc.c", "        p->syscalls++;\n", "        p->syscalls++;\n        for (volatile int i = 0; i < 20; i++) { }\n", ["measure:0"], "fail time: 200000 calls"),
    # Alpha 3.0: windows, the pointer, programs from the disk, settings
    ("window: its picture is not given back", "app_window.c", "        if (pmm_free(w->pa + i * PAGE_SIZE) != PMM_OK) panic(\"window picture freed twice\");",
     "        if (i && pmm_free(w->pa + i * PAGE_SIZE) != PMM_OK) panic(\"window picture freed twice\");", ["windows:1:80"], "memory pages lost"),
    ("window: moving one leaves its old picture on the screen", "app_window.c", "    app_damage_window(w);\n    w->x = clamp(x,", "    w->x = clamp(x,",
     ["windows:1:80", "windows:2:80"], "the screen does not show"),
    ("window: one can be lost off the screen", "app_window.c", "    move_to(w, w->x, w->y);  ", "    app_damage_window(w);  ", ["windows:%d:160" % i for i in range(1, 7)], "cannot be reached"),
    ("window: the keyboard goes nowhere", "app_window.c", "if (!app_windows[app_order[i]].hidden) return app_order[i];\n", "return app_windows[app_order[i]].hidden ? -1 : app_order[i];\n",
     ["windows:%d:160" % i for i in range(1, 7)], "none has the keyboard"),
    ("window: the lock is not given back", "app_window.c", "TITLE_H + 1 });      /* the line under it reaches one row further */\n        app_unlock();",
     "TITLE_H + 1 });      /* the line under it reaches one row further */\n        static int n; if (++n % 40) app_unlock();", ["windows:1:80"], "hang"),
    ("window: a program gives up and takes the text with it", "user/applib.c", " &&\n            (sys_app_size(a->window, w, h) || !new_picture(a, w, h))) return false;",
     ") return false;\n        (void)w; (void)h;", ["windows:%d:160" % i for i in range(1, 13)], "nobody closed it"),
    ("devices: the keyboard stops after a while", "kbd.c", "    give((unsigned)id);\n    REG(NOTIFY) = 0;", "    static int n; if (++n < 400) give((unsigned)id);\n    REG(NOTIFY) = 0;",
     ["desktop:1:10", "desktop:2:10"], "keyboard no longer"),
    ("devices: the pointer stops after a while", "app_pointer.c", "        if (!give(buffer_of[id])) {", "        static int n; if (++n < 200 && !give(buffer_of[id])) {",
     ["desktop:1:10", "desktop:2:10"], "the pointer is not at"),
    ("program: sizes in a file are believed", "elf.c", "        if (s.filesz > s.memsz || s.offset > size || s.filesz > size - s.offset) return false;\n", "",
     ["program:%d:60" % i for i in range(1, 9)], "crash"),
    ("program: a copy of the file is not given back", "proc.c", "if (!p) { app_image_free(&file); return E_AGAIN; }", "if (!p) return E_AGAIN;", ["stress:%d:80" % i for i in range(1, 7)], "memory pages lost"),
    ("settings: noise is believed", "app_note.c", "&& *value >= '1' && *value < '1' + APP_SPEEDS)", "&& *value >= '1')", ["settings:13", "settings:22", "settings:38", "settings:40"], "was saved as|crash"),
    ("big: the kernel image is twice as large", "log.c", "/* ", 'const char lab_ballast[1500000] __attribute__((used)) = "x";\n/* ', ["measure:0"], "fail size: "),
]


def build(change=None) -> Path:
    """A kernel with one change, in its own folder."""
    folder = Path(tempfile.mkdtemp(prefix="lab-planted-"))
    shutil.copytree(ROOT / "kernel", folder / "kernel")
    shutil.copy(ROOT / "VERSION", folder)
    if change:
        name, old, new = change
        path = folder / "kernel" / name
        text = path.read_text(encoding="utf-8")
        if text.count(old) < 1:
            raise SystemExit(f"{name} no longer contains {old!r}: update lab/planted.py")
        path.write_text(text.replace(old, new, 1), encoding="utf-8")
    done = subprocess.run(["make", "-C", str(folder / "kernel"), "all"], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f"the changed kernel does not build: {done.stderr[-600:]}")
    return folder


def notice(qemu: str, elf: Path, tries: list[str], out: Path, normal: dict) -> tuple[str, str]:
    """(case, what it said) of the first case that fails, or ("", "")."""
    lab = cases.Lab(qemu, elf, out)
    for name in tries:
        result = lab.run(name)
        said = list(result.problems)
        if name.startswith("measure:") and result.passed:
            said += [f"fail {c['name']}: {c['old']} -> {c['new']} ({c['text']})" for c in report.compare(normal, result.metrics) if c["verdict"] == "fail"]
        if said:
            return name, " | ".join(said)
    return "", ""


def main(words: list[str]) -> int:
    qemu = machine.boots.find_qemu()
    if not qemu or not shutil.which("clang"):
        print("needs QEMU and clang")
        return 2
    machine.SILENCE = 25
    chosen = [f for f in FAULTS if not words or any(w in f[0] for w in words)]
    # First the unchanged kernel must pass every case used below. Otherwise a failure would prove nothing.
    clean = build()
    missed = 0
    try:
        lab, normal = cases.Lab(qemu, clean / "kernel" / "kernel.elf", clean / "out"), {}
        for name in sorted({name for f in chosen for name in f[4]}):
            result = lab.run(name)
            if not result.passed:
                print(f"the unchanged kernel fails {name}, so nothing below would mean anything: {result.problems}")
                return 1
            normal = result.metrics if name.startswith("measure:") else normal
        print("the unchanged kernel passes every case used here", flush=True)
        for name, file, old, new, tries, reason in chosen:
            folder = build((file, old, new))
            try:
                case, said = notice(qemu, folder / "kernel" / "kernel.elf", tries, folder / "out", normal)
            finally:
                shutil.rmtree(folder, ignore_errors=True)
            verdict = "MISSED" if not case else "CAUGHT" if re.search(reason, said) else "WRONG REASON"
            missed += verdict != "CAUGHT"
            print(f"{verdict} {name}" + (f" -> {case}: {said[:170]}" if case else ""), flush=True)
    finally:
        shutil.rmtree(clean, ignore_errors=True)
    print(f"missed {missed} of {len(chosen)}")
    return 1 if missed else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
