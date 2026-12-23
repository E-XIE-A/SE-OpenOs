"""Plant one bug at a time in a temporary copy of the kernel; the QEMU or host tests must catch each one.

Needs clang, gcc, lld, make and QEMU. Run: python3 tests/kernel_planted_bugs.py [FILE.c or BUG NAME ...]
On a busy computer, LIMIT=90 gives each start more than the usual 40 seconds.
"""
import os,shutil,subprocess,sys,tempfile
from pathlib import Path
SRC=Path(__file__).resolve().parents[1]; W=Path(tempfile.mkdtemp())/'mut'
VERSION=(SRC/'VERSION').read_text().strip()
HOST='host'; SELF='selftest-512M'
M=[("injected failing test","selftest.c","#ifdef INJECT_TEST_FAILURE","#if 1"),
("no preemption","sched.c","if (started) schedule();","(void)started;"),
("allocator reuses a live page","pmm.c","for (size_t j = start; j <= i; j++) set_used(j, true);","for (size_t j = start; j <= i; j++) if (j % 97) set_used(j, true);"),
("pages not zeroed","pmm.c","if (pa) memset(","if (0) memset("),
("double free accepted","pmm.c","if (is_used(i)) { set_used","if (1) { set_used"),
("data executable","vmm.c",("[VM_DATA]   = PTE_ATTR(1) | PTE_SH | PTE_UXN | PTE_PXN","| 1UL << 19);"),("[VM_DATA]   = PTE_ATTR(1) | PTE_SH | PTE_UXN",");")),
("constants writable","vmm.c","[VM_RODATA] = PTE_ATTR(1) | PTE_SH | PTE_RO","[VM_RODATA] = PTE_ATTR(1) | PTE_SH"),
("TLB not flushed on unmap","vmm.c","    if (pte) { *pte = 0; flush(va); }","    if (pte) { *pte = 0; }"),
("no thread stack guard","sched.c","        vmm_unmap(region);\n",""),
("no boot stack guard","vmm.c","    vmm_unmap(ADDR(__boot_guard));\n",""),
("switch loses x25/x26","entry.S","    ldp  x25, x26, [sp, #64]\n    ldp  x27, x28, [sp, #80]\n    ldp  x29, x30, [sp], #96","    ldp  x27, x28, [sp, #80]\n    ldp  x29, x30, [sp], #96"),
("interrupt loses x10/x11","entry.S","    ldp x10, x11, [sp, #80]\n",""),
("clock 10% slow","timer.c","/ TICK_HZ;","/ 90;"),
("thread stacks leaked","sched.c","for (unsigned i = 0; i <= STACK_PAGES; i++)\n        if (pmm_free","for (unsigned i = 1; i <= STACK_PAGES; i++)\n        if (pmm_free"),
("second CPU not parked","entry.S","    cbnz x0, .Lpark\n",""),
("faults not reported","trap.c",'kprintf("\\n=== KERNEL FAULT ===\\n");',"power_off();"),
# Alpha 2.0: processes
("user pages not tagged per process","vmm.c","PTE_SH | PTE_NG | PTE_USER","PTE_SH | PTE_USER"),
("address space not switched","sched.c","if (threads[prev].ttbr0 != threads[next].ttbr0) uvm_activate(threads[next].ttbr0);",""),
("kernel code open to user mode","vmm.c","[VM_CODE]   = PTE_ATTR(1) | PTE_SH | PTE_RO | PTE_UXN","[VM_CODE]   = PTE_ATTR(1) | PTE_SH | PTE_RO | PTE_USER"),
("user code writable","vmm.c","case VM_CODE:   bits |= PTE_RO; break;","case VM_CODE:   break;"),
("user data executable","vmm.c",("case VM_DATA:   bits |= PTE_UXN; break;","| 1UL << 19);"),("case VM_DATA:   break;",");")),
("user pointer permission ignored","vmm.c","(write && (*pte & PTE_RO))","(write && 0)"),
("copy ignores the page end","vmm.c","if (part > n) part = n;","part = n;"),
("kernel protection from user pages off","vmm.c",'__asm__ volatile(".inst 0xd500419f");','(void)0;'),
("user register lost on system call","entry.S","    bl   user_trap\n","    bl   user_trap\n    str  xzr, [sp, #(21 * 8)]\n"),
("registers leak into new programs","proc.c","memset(&frame, 0, sizeof frame);","memset(&frame, 0, sizeof frame); frame.x[9] = (uintptr_t)p;"),
("user thread register shared","sched.c","    write_sysreg(tpidr_el0, threads[next].tpidr);\n",""),
("memory limit off by many","proc.c","if (p->pages + 2 > PROC_PAGE_LIMIT) return E_NOMEM;",""),
("failed map keeps its pages","proc.c","if (rc) { sys_unmap(p, va, n); return rc; }","if (rc) return rc;"),
("unmap keeps the page","proc.c","if (pa) { pmm_free(pa); p->pages--; }","if (pa) p->pages--;"),
("unmap range unchecked","proc.c","|| !n || n > (p->heap_next - va) / PAGE_SIZE","|| !n || n > PROC_PAGE_LIMIT * 99"),
("anyone can kill anyone","proc.c","(!parent || p->parent == parent)","(parent || 1)"),
("anyone can wait for anyone","proc.c","if (p && p->parent == parent) {","if (p && (parent || 1)) {"),
("kill does not wake a sleeper","proc.c","thread_interrupt(p->tid); }","}"),
("killed flag never checked","proc.c","if (p->killed) {","if (0) {"),
("orphans never collected","proc.c","    thread_wake(p);\n    thread_wake(&reaper_channel);\n","    thread_wake(p);\n"),
("failed start leaks memory","proc.c","if (rc) uvm_destroy(p->root, asid_of(p));",""),
("address space leaked on exit","proc.c","    uvm_destroy(p->root, asid_of(p));\n    irq_save();","    irq_save();"),
("user code can read the timer","entry.S","    msr  cntkctl_el1, xzr","    mov  x0, #3\n    msr  cntkctl_el1, x0"),
("user code can use cache ops","entry.S",(" | 1 << 26)","=(1 | 1 << 2 "),(" )","=(1 | 1 << 26 | 1 << 2 ")),
("floating point left on","entry.S","    msr  cpacr_el1, xzr","    mov  x0, #(3 << 20)\n    msr  cpacr_el1, x0"),
# Alpha 2.5: pipes, console input, jobs, log, shell and services
("pipe end of file missed","pipe.c","!p->count && p->writers &&","!p->count &&"),
("pipe wraps in the wrong place","pipe.c","p->start = (p->start + n) % CAPACITY;","p->start = (p->start + n) % (CAPACITY - 1);"),
("pipe page leaked","pipe.c","if (unused) {","if (0 && unused) {"),
("pipe freed while in use","pipe.c","!p->readers && !p->writers;","!p->readers || !p->writers;"),
("killed pipe reader keeps waiting","pipe.c","p->writers && !process_killed()","p->writers"),
("killed pipe writer keeps waiting","pipe.c","CAPACITY - p->count < n && !process_killed()","CAPACITY - p->count < n"),
("write to nobody succeeds","pipe.c","if (!p->readers || CAPACITY","if (CAPACITY"),
("closing an end wakes nobody","pipe.c","if (!*end) {","if (0) {"),
("full pipe does not wait","pipe.c","while (p->readers && CAPACITY - p->count < n &&","while (0 &&"),
("full pipe overwrites data","pipe.c",("CAPACITY - p->count < n && !process_killed()","|| CAPACITY - p->count < n) rc"),("0","|| 0) rc")),
("reading wakes no writer","pipe.c","if (n) thread_wake(&p->writers);",""),
("no pipe limit","proc.c","p->pipes >= PIPES_PER_PROCESS","0"),
("pipe count never goes down","pipe.c","        process_pipes(p->owner, -1);\n        if","        if"),
("failed pipe call keeps a handle","pipe.c","else handle_close(p, (uint64_t)h[0]);","else (void)0;"),
("child handle not counted","handle.c","if (to[i].ops && to[i].ops->retain)","if (0)"),
("spawn takes the wrong end of a pipe","proc.c","!(hin && hin->ops->read)","!hin"),
("spawn ignores the given handles","handle.c","if (from == ~0UL) from","from"),
("wait-now waits","proc.c","(options & WAIT_NOW) ?","(options & 128) ?"),
("no limit per process tree","proc.c"," && tree < PROC_TREE_LIMIT;","; (void)tree;"),
("no slots kept for the console","proc.c","MAX_PROCS - PROC_RESERVED","MAX_PROCS"),
("orphans escape the tree limit","proc.c","tree += procs[i].state != FREE &&","tree += procs[i].state != FREE && procs[i].parent != ORPHAN &&"),
("background program steals input","input.c","if (proc_is_foreground() &&","if ("),
("child of a shell shares its input","proc.c","p->job = self && !self->shell ?","p->job = self ?"),
("Ctrl+C misses other jobs below","proc.c","if (hit[k] && procs[k].pid","if (0 && procs[k].pid"),
("Ctrl+C ignored","input.c","(c == CTRL_C || c","(c"),
("Ctrl+C stops a shell","proc.c","else if (!shell) kill_job","else kill_job"),
("console not given back","proc.c","    if (foreground == p->job) set_foreground(p->outer);\n",""),
("anyone can take the console","proc.c","    if (!job) return E_INVAL;\n",""),
("later pipeline stages in the background","proc.c","if (!lent) { set_foreground","if (1) { set_foreground"),
("backspace before the start","input.c","if (length) { length--;","{ length--;"),
("line longer than its limit","input.c","&& length < limit","&& length < limit + 30","long-line"),
("Ctrl+D is not end of file","input.c","(c == CTRL_D) complete = true;","(c == CTRL_D) complete = length > 0;"),
("half-read line leaks to the next program","input.c","if (taken) drop_line();","if (0) drop_line();"),
("log message overruns","log.c","*n < LOG_TEXT - 1","*n < LOG_TEXT"),
("log returns overwritten messages","log.c","if (from < oldest) from = oldest;","if (!from) from = 1; (void)oldest;"),
("control characters in the log","log.c","c >= 32 && c < 127 ? c : '.'","c"),
("faults not logged","proc.c","    user_fault_log(p, f);\n","    if (0) user_fault_log(p, f);\n"),
("log pointer unchecked","log.c","!uvm_copy_out(root, out, &e, sizeof e) ?","0 && !uvm_copy_out(root, out, &e, sizeof e) ?"),
("process list hides failures","proc.c","return uvm_copy_out(self->root, out, &e, sizeof e) ? 0 : E_FAULT;","uvm_copy_out(self->root, out, &e, sizeof e); return 0;"),
("shell keeps a pipe end","user/sh.c","        if (ends[1] >= 0) sys_close(ends[1]);\n",""),
("shell leaves half a pipeline running","user/sh.c","if (rc < 0) for (int i = 0; i < started; i++) sys_kill(pid[i]);",""),
("service restarts without waiting","user/init.c","(first_delay << (s->failures - 1))","0 * first_delay"),
("service is never given up","user/init.c","? GAVE_UP : WAITING","? WAITING : WAITING"),
("finished service restarted","user/init.c","if (status) { failed(s); return; }","{ failed(s); return; }"),
# Independent review of 2.0
("kill just before a sleep is lost","sched.c","if (!threads[current].interrupted) threads[current].state","threads[current].state"),
# Caught only by exact timing: normal QEMU delivers ticks too unevenly.
("yielding before the tick starves others","sched.c","/ TICK_HZ / 2) return;","/ TICK_HZ / 2) (void)0;"),
("released heap addresses never reused","proc.c","p->heap_next = va;\n","(void)0;\n"),
("heap reuse loses the gap","proc.c","&& !uvm_lookup(p->root, va - PAGE_SIZE, false, &below)","&& ((void)below, 1)"),
("user code can use the debug channel","entry.S","    msr  mdscr_el1, x0","    msr  mdscr_el1, xzr"),
("pids go negative","proc.c","if (proc_next_pid > INT32_MAX) proc_next_pid = 1;","if (0) proc_next_pid = 1;"),
("pid of a live process reused","proc.c","while (find(proc_next_pid++));","while (find(proc_next_pid++) && 0);"),
("siblings can kill each other","proc.c","(!parent || p->parent == parent)","(!parent || p->parent == parent || (find(parent)->parent && find(parent)->parent == p->parent))"),
("close does nothing","handle.c","    *slot = (struct handle){ 0 };\n",""),
("children ignore a closed handle","handle.c","struct handle *h = parent ? handle_get(parent, from) : NULL;\n        to[i] = h ? *h : parent ?","struct handle *h = parent ? handle_get(parent, from) : NULL;\n        to[i] = h ? *h : 0 ?"),
("selftest runs beside other programs","console.c","if (proc_count()) kprintf","if (0) kprintf"),
("read takes data before checking the buffer","proc.c","!uvm_lookup(p->root, buf + i, true, &pa)) return E_FAULT;","!uvm_lookup(p->root, buf + i, true, &pa)) (void)0;"),
("programs can send terminal codes","lib.c","(c >= 32 && c < 127) ||","1 ||"),
# Storage. The last item says which test must notice: a disk scenario, or HOST for tests/test_storage.py.
("contents not flushed before the size","fs.c","if (data_waiting && blk_flush()) return offline();","",HOST),
("journal not flushed","fs.c","j, 1) || blk_flush()) return offline();","j, 1)) return offline();",HOST),
("journal cleared too early","fs.c","if (blk_flush() || clear_journal()) return offline();","if (clear_journal()) return offline();",HOST),
("journal checksum ignored","fs.c","if (crc != want) return 0;","(void)want;",HOST),
("journal never replayed","fs.c","int rc = replay();","(void)replay; int rc = 0;",HOST),
("journal never replayed (in QEMU)","fs.c","int rc = replay();","(void)replay; int rc = 0;","disk-cut-"),
("changes written without a journal","fs.c","if (blk_write((uint64_t)sb.journal * SECTORS, j, 1) ||","if (",HOST),
("rename in two steps","fs.c","if (!rc && !replace) rc = add_entry","if (!rc) rc = commit();\n    if (!rc && !replace) rc = add_entry",HOST),
("failed change half kept","fs.c","if (!rc) return commit();","if (1) { commit(); return rc; }","selftest-disk"),
("changed block evicted","fs.c","if (buffers[i].dirty) continue;\n            if (!b","if (!b",HOST),
("close does not commit","fs.c","int rc = read_only ? 0 : commit();","int rc = 0;",HOST),
("old contents show through","fs.c","first = fresh ? 0 : at / SECTOR, last = fresh ? SECTORS - 1 : ","first = at / SECTOR, last = ",HOST),
("deleted open files never freed","fs.c","if (n.links || read_only) continue;","continue;",HOST),
("block numbers unchecked","fs.c","if (p < sb.data || p >= sb.blocks) return E_IO;\n    int rc","int rc",HOST),
("bitmap bit not checked","fs.c",">> p % 32 & 1 ? 0 : E_IO;",">> p % 32 & 1 ? 0 : 0;",HOST),
("directory entries unchecked in lookups","fs.c","if (!entry_ok(e)) { damaged = true; continue; }","",HOST),
("directory entries unchecked","fs.c","if (!entry_ok(&e) ||","if (",HOST),
("inode checksum ignored","fs.c","n->crc != inode_crc(n) || ","",HOST),
("block handed out twice","fs.c","b->u.word[w] |= 1u << p % 32;","if (p % 50) b->u.word[w] |= 1u << p % 32;","selftest-disk"),
("deleting leaks blocks","fs.c","int rc = free_contents(n);","int rc = 0;","selftest-disk"),
("open file deleted at once","fs.c","if (!opens[ino]) return destroy","if (1) return destroy","selftest-disk"),
("dot-dot accepted","fs.c","if (s[0] == '.' &&","if (0 &&","selftest-disk"),
("directory moved into itself","fs.c","if (!from[i] && to[i] == '/') return E_INVAL;","","selftest-disk"),
("bitmap damage not found by the runner's check","fs.c","b->u.word[p % BITS_PER_BLOCK / 32] &= ~(1u << p % 32);","","disk-persist"),
("storage lock does not lock","file.c","while (locked && (must","while (0 && (must","selftest-disk"),
("closing gives up when killed","file.c","storage_lock(true);                     /* also","storage_lock(false);                     /* also","selftest-disk"),
("shared handle not counted","file.c","((struct file *)obj)->refs++;","(void)obj;","selftest-disk"),
("append ignored","file.c","if (out && (f->flags & OPEN_APPEND)) {","if (0) {","selftest-disk"),
("read-only handle can write","file.c","return f->flags & OPEN_WRITE ?","return 1 ?","selftest-disk"),
("open empties the file, then finds no free handle","file.c","if (h == MAX_HANDLES) return E_LIMIT;","","selftest-disk"),
("disk request too long","blk.c","count <= BLK_MAX_SECTORS && ","","selftest-disk"),
("disk errors ignored","blk.c","return status == 0 ? 0 : E_IO;","return 0;","disk-read-error"),
("flush never sent","blk.c","return can_flush ? request(T_FLUSH, 0, 0) : 0;","return 0 * (int)can_flush;","disk-flush-error"),
("device request id unchecked","virtio.c","i >= q->num || !q->chain[i] ||","","selftest-512M"),
("device length unchecked","virtio.c"," || n > q->room[i]","","selftest-512M"),
("device count unchecked","virtio.c","if (ready > q->num) return VIRTQ_BROKEN;","","selftest-512M"),
("queue slots never reused","virtio.c","left--, d = q->next[d]) q->busy[d] = false;","left--, d = q->next[d]) { }","selftest-512M"),
# Alpha 2.5: the screen
("screen: drawing runs past the right edge","gfx.c","x1 = lo(x + w, (int64_t)limit.x + limit.w)","x1 = x + w","screen","keyboard"),
("screen: clip area may leave the picture","gfx.c","if (!cut((struct rect){ 0, 0, s->w, s->h }, r.x, r.y, r.w, r.h, &s->clip)) s->clip = (struct rect){ 0, 0, 0, 0 };","s->clip = r;","screen","keyboard"),
("screen: line pixels unchecked","gfx.c","        if (!inside(s, x, y)) continue;\n","","screen","keyboard"),
("screen: copy reads outside its source","gfx.c","if (!cut((struct rect){ 0, 0, src->w, src->h }, from.x, from.y, from.w, from.h, &a)) return;","a = from;","screen","keyboard"),
("screen: blend rounds down","gfx.c","o * alpha + 127) / 255","o * alpha) / 256","screen","keyboard"),
("screen: fill not reported as changed","gfx.c","p[i] = color;\n    }\n    touch(s, r);","p[i] = color;\n    }","screen","keyboard"),
("screen: changed-area list overruns","gfx.c"," || d->n == DIRTY_MAX","","screen","keyboard"),
("screen: changed areas never forgotten","gfx.c","    back->dirty->n = 0;\n","","screen","keyboard"),
("screen: printing is not mirrored","lib.c","    screen_putc(c);\n","","screen","keyboard"),
("screen: odd bytes stored as they are","term.c","        if (c < 32 || c > 126) c = '?';\n","","screen","keyboard"),
("screen: backspace stops at a wrapped edge","term.c","else if (t->line && t->wrapped","else if (0 && t->wrapped","screen","keyboard"),
("screen: history goes back too far","term.c","(int)above : t->lines - t->rows;","(int)above : t->lines;","screen","keyboard"),
("screen: view slides while looking back","term.c","    if (t->back) t->back = t->back + 1","    if (0) t->back = t->back + 1","screen","keyboard"),
("screen: wrong row length sent to the device","fwcfg.c","be32(w * 4)","be32(w * 4 + 4)","screen","keyboard"),
("screen: console never redrawn","desktop.c","if (v == version && !first) return;","if ((v == version || 1) && !first) return;","screen","keyboard"),
("screen: memory unit erased","desktop.c",'"MiB used", C_DIM, 1);','"MiB used", C_DIM, 1); gfx_fill(&back, (struct rect){ x + 70, y, 30, 32 }, C_PANEL);',"screen","keyboard"),
("screen: panic not shown","lib.c","    screen_panic();\n","","screen","keyboard"),
("screen: panic does not wait for a key","desktop.c","    while (uart_getc() < 0 && !(have_keys && kbd_pressed())) timer_pause();\n","","screen","keyboard"),
("screen: panic shows a scrolled-back view","desktop.c","    console_term()->back = 0;\n","","screen","keyboard"),
("keyboard: buffer number unchecked","kbd.c","id >= KBD_QUEUE || ","","screen","keyboard"),
("keyboard: buffer ownership unchecked","kbd.c"," || !(*owned >> id & 1)","","screen","keyboard"),
("keyboard: event length unchecked","kbd.c"," || len != sizeof(struct kbd_event)"," || (0 && len)","screen","keyboard"),
("keyboard: event count unchecked","kbd.c","    if (waiting > KBD_QUEUE) return -2;\n","","screen","keyboard"),
("keyboard: key code unchecked","kbd.c"," || code >= sizeof plain - 1","","screen","keyboard"),
("keyboard: caps lock changes digits","kbd.c","(letter ? shift != k->caps : shift)","(shift != k->caps)","screen","keyboard"),
("keyboard: buffers not given back","kbd.c","    give((unsigned)id);\n    REG(NOTIFY) = 0;\n","","screen","keyboard"),
("keyboard: typing goes nowhere","kbd.c","            input_push((char)key);\n","","screen","keyboard"),
("keyboard: a mouse is taken for a keyboard","kbd.c"," || !has_letter_keys()"," || (0 && !has_letter_keys())","mouse"),
# Alpha 3.0: windows, the pointer, programs from the disk
("app: copy does not stop at the window's edge","app_window.c","    if (x1 > w->w) x1 = w->w;\n","",SELF),
("app: copy does not stop at the window's end","app_window.c","    if (y1 > w->h) y1 = w->h;\n","",SELF),
("app: copy starts outside the window","app_window.c","int64_t x0 = a.x < 0 ? 0 : a.x,","int64_t x0 = a.x,",SELF),
("app: any window can be used","app_window.c","app_windows[id].used && app_windows[id].owner == p ? &","app_windows[id].used && (p || 1) ? &",SELF),
("app: picture address unchecked","app_window.c","if (!uvm_lookup(root, user, false, &pa)) return false;","if (!uvm_lookup(root, user, false, &pa)) pa = user & 0x3ffffff;",SELF),
("app: stride unchecked","app_window.c","a.stride < 1 || a.stride > 4 * APP_MAX_W || ","",SELF),
("app: window size unchecked","app_window.c","w <= APP_MAX_W && h <= APP_MAX_H; }","w <= APP_MAX_W && h; }",SELF),
("app: no limit on windows of a program","app_window.c","(instead || count < APP_PER_PROCESS)","(instead || count < 99)",SELF),
("app: no limit on window memory","app_window.c","mine - instead + pages <= APP_PROCESS_PAGES","mine + 1",SELF),
("app: old picture leaked","app_window.c","for (size_t i = 0; i < w->pages; i++) pmm_free(w->pa + i * PAGE_SIZE);\n        app_pages","app_pages",SELF),
("app: windows outlive their program","proc.c","    app_process_exit(p, status);\n","",SELF),
("app: lock is not fair","app_window.c",("static uint64_t next_ticket, serving;","while (serving != mine) thread_block(&serving);","    serving++;\n"),("static uint64_t next_ticket, serving; static bool held;","(void)mine; while (held) thread_block(&serving); held = true;","    held = false;\n"),SELF),
("app: a press is lost among moves","app_window.c"," && !e.reserved && !last->reserved) *last = e;",") *last = e;",SELF),
("app: close overtakes typing","app_window.c","if (w->count) {                     /* first","if (w->count && !w->waiting) {      /* first",SELF),
("app: event queue overruns","app_window.c","else if (w->count < size) w->queue","else w->queue",SELF),
("app: a later window takes the keyboard","app_window.c","if (!front) move_in_order","if (0 && !front) move_in_order",SELF),
("app: window can be lost above the screen","app_window.c","    w->y = clamp(y, BAR_H + 1, SCREEN_H - TITLE_H);\n    app_damage_window(w);\n}","    w->y = y;\n    app_damage_window(w);\n}",SELF),
("app: hanging program cannot be closed","app_window.c","ticks() - w->asked > NOT_ANSWERING","0",SELF),
("app: Shift is lost while Alt is down","app_window.c","value && !modifier && shortcut","value && (modifier || 1) && shortcut",SELF),
("app: event pointer unchecked","app_window.c","if (!uvm_lookup(process_root(p), out, true, &pa) || !uvm","if (0 && !uvm",SELF),
("app: any program can stop any other","app_window.c","if (a1 || !app_process_is(p, \"monitor\")) return E_CHILD;","",SELF),
("app: a file named monitor counts as the monitor","proc.c","return p->built_in && streq(p->name, name);","return streq(p->name, name);","app-impostor"),
("app: stops programs of strangers","proc.c","int rc = p && p->parent == parent ? 0 : E_CHILD;","int rc = p ? 0 : E_CHILD; (void)parent;",SELF),
("app: messages are not limited","app_note.c","if (senders[slot].sent >= BURST) return false;","",SELF),
("app: message text not cleaned","app_note.c","text[i] >= 32 && text[i] < 127 ? text[i] : '.';","text[i];",SELF),
("app: settings unchecked","app_note.c","if (to->accent >= APP_ACCENTS || ","if (",SELF),
("app: settings value cut off","app_note.c","return i == n && !word[i];","return i == n;",SELF),
("app: timed wait never ends","sched.c","    threads[current].wake = n > UINT64_MAX - now ? UINT64_MAX : now + n;\n    if (!threads[current].interrupted) threads[current].state = SLEEPING;\n    schedule();\n    threads[current].channel","    threads[current].wake = UINT64_MAX - 0 * (n + now);\n    if (!threads[current].interrupted) threads[current].state = SLEEPING;\n    schedule();\n    threads[current].channel",SELF),
("app: end of a pipe is not an event","pipe.c","*ready = p->count || !p->writers;","*ready = p->count;",SELF),
("app: tablet value unchecked","app_pointer.c",("int64_t v = keep((int32_t)value, s->max[code]);","keep(v * size / ((int64_t)s->max[code] + 1), size - 1);"),("int64_t v = (int32_t)value;","(int)(v * size / ((int64_t)s->max[code] + 1));"),SELF),
("app: mouse can leave the screen","app_pointer.c","*at = keep(*at + moved / 4, (code ? SCREEN_H : SCREEN_W) - 1);","*at = (int)(*at + moved / 4);",SELF),
("app: slow mouse steps lost","app_pointer.c","*rest = (int)(moved % 4);","*rest = 0;",SELF),
("app: pointer drawn past the edge","app_screen.c","if (at >= 0 && at < w && wedge","if (at < w && wedge",SELF),
("app: pointer leaves a trail","app_screen.c","        show(pointer_was);\n","","app-pointer"),
("app: moved window leaves its old picture","app_window.c","    app_damage_window(w);\n    w->x = clamp(x,","    w->x = clamp(x,","app-pointer"),
("app: tablet buffers not given back","app_pointer.c","if (!give(buffer_of[id])) {","if (0) {","app-pointer"),
("app: hidden window still drawn","app_screen.c","if (!w->hidden && overlap(f, below, &common)) draw_window","if (overlap(f, below, &common)) draw_window","app-pointer"),
("app: cut-off window drawn over the status bar","app_screen.c","        gfx_clip(&scene, below);\n","","screen-selftest-512M"),
# Found by the virtual laboratory: these are the mistakes that were really there.
("app: a shorter title leaves a line behind","app_window.c","TITLE_H + 1 });      /* the line","TITLE_H });      /* the line","screen-selftest-512M"),
("app: the mark in the corner loses a piece","app_screen.c","w->h - FOOT }, part)","w->h - ROUND }, part)","screen-selftest-512M"),
("app: messages keep the old colour","app_window.c","app_tabs_changed = app_toasts_changed = true;","app_tabs_changed = true;","screen-selftest-512M"),
("app: a closed window can still be clicked","app_screen.c","app_windows[tabs[i].id].used ? tabs[i].id : -1;","tabs[i].id;","screen-selftest-512M"),
("app: a hidden window takes the keyboard","app_window.c","if (!app_windows[app_order[i]].hidden) return app_order[i];\n","return app_windows[app_order[i]].hidden ? -1 : app_order[i];\n",SELF),
("app: a narrower window is off the screen","app_window.c","    move_to(w, w->x, w->y);  ","    app_damage_window(w);  ",SELF),
("app: a picture too large ends the program","user/applib.c"," &&\n            (sys_app_size(a->window, w, h) || !new_picture(a, w, h))) return false;",") return false;\n        (void)w; (void)h;",SELF),
("app: panic hidden by windows","desktop.c","    gfx_surface(&s, front.px, SCREEN_W, SCREEN_H, SCREEN_W, NULL);\n    gfx_blend","    gfx_surface(&s, back.px, SCREEN_W, SCREEN_H, SCREEN_W, NULL);\n    gfx_blend","app-panic"),
("app: settings not loaded at start","desktop.c","    app_look_load();\n","","app-settings-kept"),
("app: messages never go away","app_note.c","ticks() >= app_toasts[i].until) app_toast_drop(i);","0) app_toast_drop(i);","app-messages"),
("app: editor overwrites in place","user/applib.c","    if (!rc) rc = sys_rename(temp, path);\n","","app-editor"),
("app: editor closes without asking","user/app_editor.c","if (!changed) break;","break;","app-editor"),
("app: file manager deletes at once","user/app_files.c","{ ask(REMOVE); return; }","{ mode = REMOVE; act(); return; }","app-files"),
("app: rename replaces another file","user/app_files.c"," : taken ? E_EXIST : "," : taken && 0 ? E_EXIST : ","app-files"),
("app: Ctrl+C in the terminal does nothing","user/app_terminal.c","if (sys_app_stop(shell, 1) <= 0)","if (1)","app-terminal"),
("app: program copy leaked","proc.c","    app_image_free(&file);\n    if (rc) {","    if (rc) {","selftest-disk"),
("app: program size unchecked","app_load.c"," || size > APP_PROGRAM_MAX","","selftest-disk"),
("app: program runs from a shared buffer","app_load.c","    uint64_t pa = pmm_alloc_contig(pages_of((size_t)size));\n","    static uint64_t pa; if (!pa) pa = pmm_alloc_contig(64);\n","selftest-disk"),
("app: segment may leave the file","elf.c","s.offset > size || s.filesz > size - s.offset","s.offset > size","selftest-disk"),
("app: a command gets no terminal","user/applib.c","is_command(program) ?","is_command(program) && 0 ?","app-commands"),
 ("app: a file name reaches the shell as it is","user/app_terminal.c","typed[typed_n++] = '\\\\';","{}","app-commands"),
 # Independent review of 2.5
("review: a busy program keeps the disk","file.c","if (waiting) thread_yield();","(void)waiting;","selftest-disk"),
("review: programs can take every open file","file.c","current_process() ? KERNEL_FILES : 0","0","selftest-disk"),
("review: last handle left open at exit","handle.c","for (uint64_t i = 0; i < MAX_HANDLES; i++) handle_close(p, i);","for (uint64_t i = 0; i < MAX_HANDLES - 1; i++) handle_close(p, i);","selftest-disk"),
("review: input file of a child not counted","handle.c","if (to[i].ops && to[i].ops->retain)","if (to[i].ops && to[i].ops->retain && (i || to[i].ops != &file_ops))","selftest-disk"),
("review: write without text runs past its path","filecmd.c","while (text[n]) n++;\n","while (text[n]) n++;\n    text[n] = '\\n';\n","disk-write-nothing"),
("review: close hides a disk error","handle.c","old.ops == &file_ops && !storage_ready() ? E_IO : 0;","0;","disk-close-error"),
("review: Ctrl+C does not stop cat","filecmd.c"," && !input_stop","","whole-cat-keys"),
("review: cat swallows typed characters","filecmd.c","&& !input_stop","&& uart_getc() != 3 && !input_stop","whole-cat-keys"),
("review: end of a long line runs as a command","input.c","        if (taken) drop_line();\n        irq","        irq"),
("review: shell forgets its last background program","user/sh.c","#define MAX_JOBS 16","#define MAX_JOBS 10"),
("review: no Ctrl+backslash on the keyboard","kbd.c","(letter || c == '\\\\')","letter"),
("review: a fault while panicking never ends","lib.c","if (++entered > 3) power_off();","(void)entered;","panic-broken")]
if len(sys.argv)>1: M=[m for m in M if any(w in m[0]+' '+m[1] for w in sys.argv[1:])]     # optional: only names or files containing these
if not M: raise SystemExit('no planted bug has a name or file like that')
part,parts=map(int,os.environ.get('PART','1/1').split('/')); M=M[part-1::parts]     # PART=1/2 runs every second bug
# First prove that the unchanged kernel passes under the same time limit. Without this, a
# broken tree or a slow machine would make every planted bug look caught.
# It must pass every test that the chosen bugs rely on, not only the usual ones.
USUAL=('selftest-512M','selftest-exact','overflow','fault','console-programs','shell')
M.insert(0,("",'main.c',"kernel_main","kernel_main",*dict.fromkeys(t for m in M for t in (m[4:] or USUAL))))
missed=0
for name,f,a,b,*how in M:
    shutil.rmtree(W,ignore_errors=True); shutil.copytree(SRC,W,ignore=shutil.ignore_patterns('TEST-RESULTS','native-ios','.git'))
    p=W/'kernel'/f; s=p.read_text()
    for x,y in zip(*( (a,b) if isinstance(a,tuple) else ((a,),(b,)) )):
        assert x in s,(name,x); s=s.replace(x,y,1)
    p.write_text(s)
    r=subprocess.run(['make','-C',str(W/'kernel'),'all'],capture_output=True,text=True)
    if r.returncode: print("BUILD?",name,r.stderr[-300:]); missed+=1; continue
    src=(W/'tests/run_kernel_qemu.py'); src.write_text(src.read_text().replace('timeout=90','timeout='+os.environ.get('LIMIT','40')))
    caught=None
    if HOST in how:
        r=subprocess.run([sys.executable,'-m','pytest','-xq',str(W/'tests/test_storage.py')],capture_output=True,text=True,cwd=W)
        assert 'skipped' not in r.stdout,'the host tests need gcc on Linux'
        if r.returncode: caught='host: '+([l for l in r.stdout.splitlines() if l.startswith('E  ')] or ['?'])[0][4:150].strip()
    for only in how or USUAL:
        if only==HOST: continue
        r=subprocess.run([sys.executable,str(src),'--only',only],capture_output=True,text=True)
        if r.returncode:
            caught=[l.strip() for l in r.stdout.splitlines() if l.startswith('FAIL')][0]
            name_=caught.split()[1]
            log=W/f'TEST-RESULTS/ALPHA-{VERSION}/kernel/{name_}.log'
            why=[l for l in log.read_text().splitlines() if l.startswith(('FAIL','KERNEL PANIC','Cause'))] if name_.startswith('self') else []
            why=why or [l.strip() for l in r.stdout.splitlines() if l.startswith('      ')]
            caught+=' | '+(why[0] if why else 'hang or missing output'); break
    if not name:
        if caught: raise SystemExit('the unchanged kernel fails, so nothing below would mean anything: '+caught)
        continue
    print(('CAUGHT ' if caught else 'MISSED ')+name+(' -> '+caught if caught else ''),flush=True); missed+=not caught
print('missed',missed,'of',len(M)-1)
shutil.rmtree(W.parent,ignore_errors=True)
raise SystemExit(bool(missed))
