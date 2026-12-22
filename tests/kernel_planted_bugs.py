"""Plant one bug at a time in a temporary copy of the kernel; the QEMU tests must catch each one.

Needs clang, lld, make and QEMU. Run: python3 tests/kernel_planted_bugs.py [words in a name...]
"""
import shutil,subprocess,sys,tempfile
from pathlib import Path
SRC=Path(__file__).resolve().parents[1]; W=Path(tempfile.mkdtemp())/'mut'
VERSION=(SRC/'VERSION').read_text().strip()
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
("orphans never collected","proc.c","    thread_wake(&reaper_channel);\n",""),
("failed start leaks memory","proc.c","if (rc) uvm_destroy(p->root, asid_of(p));",""),
("address space leaked on exit","proc.c","    uvm_destroy(p->root, asid_of(p));\n    irq_save();","    irq_save();"),
("user code can read the timer","entry.S","    msr  cntkctl_el1, xzr","    mov  x0, #3\n    msr  cntkctl_el1, x0"),
("user code can use cache ops","entry.S",(" | 1 << 26)","=(1 | 1 << 2 "),(" )","=(1 | 1 << 26 | 1 << 2 ")),
("floating point left on","entry.S","    msr  cpacr_el1, xzr","    mov  x0, #(3 << 20)\n    msr  cpacr_el1, x0"),
("kill just before a sleep is slept through","proc.c","    if (!p->killed) thread_sleep(n);","    irq_restore(flags); thread_yield(); thread_sleep(p ? n : 0);"),
# Alpha 2.5: the screen
("screen: drawing runs past the right edge","gfx.c","x1 = lo(x + w, (int64_t)limit.x + limit.w)","x1 = x + w"),
("screen: clip area may leave the picture","gfx.c","if (!cut((struct rect){ 0, 0, s->w, s->h }, r.x, r.y, r.w, r.h, &s->clip)) s->clip = (struct rect){ 0, 0, 0, 0 };","s->clip = r;"),
("screen: line pixels unchecked","gfx.c","        if (!inside(s, x, y)) continue;\n",""),
("screen: copy reads outside its source","gfx.c","if (!cut((struct rect){ 0, 0, src->w, src->h }, from.x, from.y, from.w, from.h, &a)) return;","a = from;"),
("screen: blend rounds down","gfx.c","o * alpha + 127) / 255","o * alpha) / 256"),
("screen: fill not reported as changed","gfx.c","p[i] = color;\n    }\n    touch(s, r);","p[i] = color;\n    }"),
("screen: changed-area list overruns","gfx.c"," || d->n == DIRTY_MAX",""),
("screen: changed areas never forgotten","gfx.c","    back->dirty->n = 0;\n",""),
("screen: printing is not mirrored","lib.c","    screen_putc(c);\n",""),
("screen: odd bytes stored as they are","term.c","        if (c < 32 || c > 126) c = '?';\n",""),
("screen: backspace stops at a wrapped edge","term.c","else if (t->line && t->wrapped","else if (0 && t->wrapped"),
("screen: history goes back too far","term.c","(int)above : t->lines - t->rows;","(int)above : t->lines;"),
("screen: view slides while looking back","term.c","    if (t->back) t->back = t->back + 1","    if (0) t->back = t->back + 1"),
("screen: wrong row length sent to the device","fwcfg.c","be32(w * 4)","be32(w * 4 + 4)"),
("screen: console never redrawn","desktop.c","if (v == version && !first) return;","if ((v == version || 1) && !first) return;"),
("screen: memory unit erased","desktop.c",'"MiB used", C_DIM, 1);','"MiB used", C_DIM, 1); gfx_fill(&back, (struct rect){ x + 70, y, 30, 32 }, C_PANEL);'),
("screen: panic not shown","lib.c","    screen_panic();\n",""),
("screen: panic does not wait for a key","desktop.c","    while (uart_getc() < 0 && !(have_keys && kbd_pressed())) timer_pause();\n",""),
("screen: panic shows a scrolled-back view","desktop.c","    console_term()->back = 0;\n",""),
("keyboard: buffer number unchecked","kbd.c","id >= KBD_QUEUE || ",""),
("keyboard: buffer ownership unchecked","kbd.c"," || !(*owned >> id & 1)",""),
("keyboard: event length unchecked","kbd.c"," || len != sizeof(struct kbd_event)"," || (0 && len)"),
("keyboard: event count unchecked","kbd.c","    if (waiting > KBD_QUEUE) return -2;\n",""),
("keyboard: key code unchecked","kbd.c"," || code >= sizeof plain - 1",""),
("keyboard: caps lock changes digits","kbd.c","(letter ? shift != k->caps : shift)","(shift != k->caps)"),
("keyboard: buffers not given back","kbd.c","    give((unsigned)id);\n    REG(NOTIFY) = 0;\n",""),
("keyboard: typing goes nowhere","kbd.c","            input_push((char)key);\n",""),
("keyboard: a mouse is taken for a keyboard","kbd.c"," || !has_letter_keys()"," || (0 && !has_letter_keys())")]
if sys.argv[1:]: M=[m for m in M if any(w in m[0] for w in sys.argv[1:])]
missed=0
for name,f,a,b in M:
    shutil.rmtree(W,ignore_errors=True); shutil.copytree(SRC,W,ignore=shutil.ignore_patterns('TEST-RESULTS','native-ios'))
    p=W/'kernel'/f; s=p.read_text()
    for x,y in zip(*( (a,b) if isinstance(a,tuple) else ((a,),(b,)) )):
        assert x in s,(name,x); s=s.replace(x,y,1)
    p.write_text(s)
    r=subprocess.run(['make','-C',str(W/'kernel'),'all'],capture_output=True,text=True)
    if r.returncode: print("BUILD?",name,r.stderr[-300:]); missed+=1; continue
    src=(W/'tests/run_kernel_qemu.py'); src.write_text(src.read_text().replace('timeout=90','timeout=12'))
    caught=None
    for only in ('selftest-512M','overflow','fault','screen','keyboard'):
        r=subprocess.run([sys.executable,str(src),'--only',only],capture_output=True,text=True)
        if r.returncode:
            caught=[l.strip() for l in r.stdout.splitlines() if l.startswith('FAIL')][0]
            log=W/f'TEST-RESULTS/ALPHA-{VERSION}/kernel/selftest-512M.log'
            why=[l for l in log.read_text().splitlines() if l.startswith(('FAIL','KERNEL PANIC','Cause'))] if only.startswith('self') else []
            caught+=' | '+(why[0] if why else 'hang or missing output'); break
    print(('CAUGHT ' if caught else 'MISSED ')+name+(' -> '+caught if caught else ''),flush=True); missed+=not caught
print('missed',missed,'of',len(M))
shutil.rmtree(W.parent,ignore_errors=True)
raise SystemExit(bool(missed))
