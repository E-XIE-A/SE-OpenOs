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
    ("hang: the storage lock is not given back", "file.c", "    storage_unlock();\n    if (nr == SYS_LIST", "    static int turn;\n    if (++turn == 100) return E_IO;\n    storage_unlock();\n    if (nr == SYS_LIST",
     ["stress:1:80"], "hang|never ended"),
    ("hang: a wake-up is lost", "pipe.c", "if (n) thread_wake(&p->writers);", "static int c; if (n && ++c % 1000 > 40) thread_wake(&p->writers);", ["stress:1:80"], "hang|never ended"),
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
    ("window: a program stays after its window has gone", "user/app_files.c", "    app_shut(&a);\n    return 0;", "    app_shut(&a);\n    for (;;) sys_sleep(100);",
     ["windows:1:160"], "without its window"),
    ("devices: the keyboard stops after a while", "kbd.c", "    give((unsigned)id);\n    REG(NOTIFY) = 0;", "    static int n; if (++n < 400) give((unsigned)id);\n    REG(NOTIFY) = 0;",
     ["desktop:1:10", "desktop:2:10"], "keyboard no longer"),
    ("devices: the pointer stops after a while", "app_pointer.c", "        if (!give(buffer_of[id])) {", "        static int n; if (++n < 60 && !give(buffer_of[id])) {",
     ["desktop:1:10", "desktop:2:10"], "the pointer is not at"),
    ("program: sizes in a file are believed", "elf.c", "        if (s.filesz > s.memsz || s.offset > size || s.filesz > size - s.offset) return false;\n", "",
     ["program:%d:60" % i for i in range(1, 9)], "crash|hang"),
    ("program: a copy of the file is not given back", "proc.c", "    app_image_free(&file);\n    return rc;\n}", "    if (rc != E_AGAIN) app_image_free(&file);\n    return rc;\n}", ["stress:%d:120" % i for i in range(1, 9)], "memory pages lost"),
    ("settings: the end of the file is not respected", "app_note.c", "app_look_parse(text, (size_t)n, &look)", "app_look_parse(text, (size_t)n * 64, &look)", ["settings:1"], "crash"),
    # Alpha 3.5: permissions, programs from outside, the audit log
    ("rights: the programs of the system can be changed", "perm.c", "if ((rights & PERM_FILES_WRITE) && !(set->bits & PERM_SYSTEM) && (perm_path_covers(\"/bin\", path) || perm_path_covers(\"/apps\", path))) return false;", "",
     ["rights:%d:80" % i for i in range(1, 5)], r"status \(20\d\)"),
    ("rights: a folder with a longer name counts too", "perm.c", "return !*directory && (!*path || *path == '/');", "return !*directory;", ["rights:%d:80" % i for i in range(1, 5)], r"status \(2\d\d\)"),
    ("rights: the folder itself can be deleted", "perm.c", "if (below && path[1] && streq(p->path, path)) continue;", "(void)below;", ["rights:%d:120" % i for i in range(1, 7)], r"status \(2\d\d\)"),
    ("rights: what children may not is forgotten", "perm.c", "    perm_intersect(&s->children, &limit);\n", "    if (who == PERM_DROP_OWN) perm_intersect(&s->children, &limit);\n",
     ["rights:%d:80" % i for i in range(1, 5)], r"status \(240\)"),
    ("rights: a child gets more than its parent holds", "proc.c", "p->perms.own = self ? self->perms.children : *perm_full();", "p->perms.own = *perm_full();", ["rights:%d:120" % i for i in range(1, 5)], r"status \(240\)"),
    ("rights: reading the old place is not needed to rename", "file.c", "perm_check_entry(path, PERM_FILES) && perm_check_entry(other", "perm_check_entry(path, PERM_FILES_WRITE) && perm_check_entry(other",
     ["rights:%d:120" % i for i in range(1, 9)], r"status \(208\)"),
    ("rights: the limit for the disk is four times as large", "perm.c", "        limit /= SEFS_BLOCK / 1024;\n", "", ["rights:%d:120" % i for i in range(1, 9)], r"status \(241\)"),
    ("rights: a call without a rule of its own", "perm.c", "[SYS_NET_STATUS] = LISTED | PERM_INSPECT", "[SYS_NET_STATUS] = FREE", ["rights:%d:120" % i for i in range(1, 9)], r"status \(215\)"),
    ("program: only its name counts", "perm.c", "        for (int k = 0; k < 32; k++) same = same && hash[k] == known[i].hash[k];\n", "", ["rights:%d:120" % i for i in range(1, 5)], "a changed program was started"),
    ("program: unsigned, but with every permission", "perm_exec.c", "out->wants = *perm_minimal(); return E_NOSIG;", "out->wants = *perm_full(); return E_NOSIG;", ["rights:%d:120" % i for i in range(1, 7)], r"status \(240\)"),
    ("signed: the signature is not looked at", "perm_sign.c", "if (!perm_ed25519_verify(footer + SIGNATURE_AT, message, sizeof message, key)) return PERM_BAD_SIGNATURE;", "",
     ["signed:%d" % i for i in range(1, 5)], "a program was started that must not"),
    ("signed: every folder may be written", "perm_sign.c", "w->path[i].rights = rights;", "w->path[i].rights = PERM_FILES;", ["signed:%d" % i for i in range(1, 5)], "not get what it was signed for"),
    ("audit: what is left out is not counted", "perm_audit.c", "bucket[i].left_out++;", "{ }", ["rights:%d:120" % i for i in range(1, 7)], "but the audit log shows"),
    ("audit: a record gets lost on its way to the disk", "perm_audit.c", "if (done == (int64_t)REC) number++; else", "if (done == (int64_t)REC) number += 1 + (number % 97 == 96); else", ["rights:1:80"], "audit log"),
    ("audit: the end is promised before the records are there", "perm_audit.c", "    while (on_disk < last) {\n        int64_t count", "    if (on_disk && on_disk < last && (rc = write_head(last, last_hash, file_oldest))) return rc;\n    while (on_disk < last) {\n        int64_t count",
     ["cut-log:%d:200" % i for i in range(1, 9)], "audit log"),
    ("audit: a changed record is not noticed", "perm_audit.c", "if (r.number != f->last + 1 || !equal(hash, r.hash, 32))", "if (r.number != f->last + 1)", ["audit:%d" % i for i in range(1, 7)], "has noticed nothing"),
    ("audit: the evidence is thrown away", "perm_audit.c", '{ LOG, "/audit/bad.log" }', '{ LOG, "/audit/gone" }', ["audit:%d" % i for i in range(1, 4)], "evidence was not kept"),
    # Alpha 3.5: the network
    ("network: early data goes to the wrong place", "net_tcp.c", "(c->rx_first + c->rx_len + (seq - c->rcv_nxt)) % NET_BUFFER", "(c->rx_first + c->rx_len) % NET_BUFFER", ["hostile:%d:10" % i for i in range(1, 4)], r"status \(6[01]\)"),
    ("network: the checksum is not looked at", "net_tcp.c", "if (net_sum_end(net_sum(net_pseudo_sum(src, dst, 6, n), p, n)) || !read", "if (!read", ["bad-link:23:80", "bad-link:9:80", "bad-link:3:80"], r"status \(6\d\)|sent wrong data"),
    ("network: room is promised and taken back", "net_tcp.c", "    return known;\n}", "    return known > 4000 ? known - 4000 : known;\n}", ["hostile:%d:10" % i for i in range(1, 4)], "took back room"),
    ("network: any reset ends a connection", "net_tcp.c", "if (s.seq != c->rcv_nxt) { answer_oddity(c); return; }", "", ["hostile:%d:10" % i for i in range(1, 6)], "for no reason"),
    ("network: nothing is sent again", "net_tcp.c", "        if (c->used && now >= c->timer) timed_out(c);\n", "        if (c->used && now >= c->timer && c->state < NET_ESTABLISHED) timed_out(c);\n", ["hostile:%d:10" % i for i in range(1, 6)], "for no reason|hardly|only|hang"),
    ("network: more is sent than there is room for", "net_tcp.c", "allowed = less(c->wnd, c->cwnd);", "allowed = c->cwnd;", ["hostile:%d:10" % i for i in range(1, 4)], "was allowed"),
    ("network: the address is kept after its time", "net_dhcp.c", "if (net_if.addr && now >= lease_end) { lose_address(); begin(now); }", "", ["lease:1"], "used the address|never came back"),
    ("network: whoever waited at a closed port is forgotten", "net_tcp.c", "        c->listener = NULL;\n        abort_now(c, E_RESET);\n", "        c->listener = NULL;\n", ["net:%d:160" % i for i in range(1, 7)], "never let go|memory pages lost"),
    ("network: a silent partner keeps our memory", "net_tcp.c", "    c->end = net_now() + LEAVING_MS;\n", "    if (c->state != NET_FIN_WAIT_1 || !c->tx_len) c->end = net_now() + LEAVING_MS;\n", ["silent:1", "silent:2", "silent:3"], "never let go"),
    ("network: a datagram's memory is not given back", "net_udp.c", "    net_page_free((uint8_t *)u->queue);\n", "", ["net:1:80"], "memory pages lost"),
    ("big: the kernel image is twice as large", "log.c", "/* ", 'const char lab_ballast[1500000] __attribute__((used)) = "x";\n/* ', ["measure:0"], "fail size: "),
]


def build(change=None) -> Path:
    """A kernel with one change, in its own folder."""
    folder = Path(tempfile.mkdtemp(prefix="lab-planted-"))
    shutil.copytree(ROOT / "kernel", folder / "kernel")
    shutil.copytree(ROOT / "tools", folder / "tools", ignore=shutil.ignore_patterns("__pycache__"))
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


class Bench:
    """Runs a case on some kernel. What the unchanged kernel does is remembered: a case proves something about a
    planted fault only if the unchanged kernel passes the very same case."""

    def __init__(self, qemu: str, clean: Path):
        self.qemu, self.clean = qemu, clean
        self.known: dict[str, cases.Result] = {}

    def run(self, folder: Path, name: str) -> cases.Result:
        return cases.Lab(self.qemu, folder / "kernel" / "kernel.elf", folder / "out", folder / "kernel").run(name)

    def unchanged(self, name: str) -> cases.Result:
        if name not in self.known:
            self.known[name] = self.run(self.clean, name)
        return self.known[name]

    def notice(self, folder: Path, tries: list[str]) -> tuple[str, str]:
        """(case, what it said) of the first case that fails, or ("", "")."""
        for name in tries:
            result = self.run(folder, name)
            said = list(result.problems)
            if name.startswith("measure:") and result.passed:
                said += [f"fail {c['name']}: {c['old']} -> {c['new']} ({c['text']})"
                         for c in report.compare(self.unchanged(name).metrics, result.metrics) if c["verdict"] == "fail"]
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
    clean = build()
    bench, missed = Bench(qemu, clean), 0
    try:
        for name, file, old, new, tries, reason in chosen:
            folder = build((file, old, new))
            try:
                case, said = bench.notice(folder, tries)
            finally:
                shutil.rmtree(folder, ignore_errors=True)
            if not case:
                verdict = "MISSED"
            elif not re.search(reason, said):
                verdict = "WRONG REASON"
            else:
                verdict = "CAUGHT" if bench.unchanged(case).passed else "PROVES NOTHING, the unchanged kernel fails too:"
            missed += verdict != "CAUGHT"
            print(f"{verdict} {name}" + (f" -> {case}: {said[:170]}" if case else ""), flush=True)
    finally:
        shutil.rmtree(clean, ignore_errors=True)
    print(f"missed {missed} of {len(chosen)}; the unchanged kernel passed {sum(r.passed for r in bench.known.values())} of {len(bench.known)} cases used as proof")
    return 1 if missed else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
