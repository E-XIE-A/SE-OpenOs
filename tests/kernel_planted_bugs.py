"""Plant one bug at a time in a temporary copy of the kernel; the QEMU tests must catch each one.

Needs clang, lld, make and QEMU. Run: python3 tests/kernel_planted_bugs.py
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
("line longer than its limit","input.c","&& length < limit","&& length < limit + 30"),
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
("programs can send terminal codes","lib.c","(c >= 32 && c < 127) ||","1 ||")]
if len(sys.argv)>1: M=[m for m in M if sys.argv[1] in m[0]+' '+m[1]]     # optional: only names containing this
# First prove that the unchanged kernel passes under the same time limit. Without this, a
# broken tree or a slow machine would make every planted bug look caught.
M.insert(0,("",'main.c',"kernel_main","kernel_main"))
missed=0
for name,f,a,b in M:
    shutil.rmtree(W,ignore_errors=True); shutil.copytree(SRC,W,ignore=shutil.ignore_patterns('TEST-RESULTS','native-ios'))
    p=W/'kernel'/f; s=p.read_text()
    for x,y in zip(*( (a,b) if isinstance(a,tuple) else ((a,),(b,)) )):
        assert x in s,(name,x); s=s.replace(x,y,1)
    p.write_text(s)
    r=subprocess.run(['make','-C',str(W/'kernel'),'all'],capture_output=True,text=True)
    if r.returncode: print("BUILD?",name,r.stderr[-300:]); missed+=1; continue
    src=(W/'tests/run_kernel_qemu.py'); src.write_text(src.read_text().replace('timeout=90','timeout=40'))
    caught=None
    for only in ('selftest-512M','selftest-exact','overflow','fault','console-programs','shell'):
        r=subprocess.run([sys.executable,str(src),'--only',only],capture_output=True,text=True)
        if r.returncode:
            caught=[l.strip() for l in r.stdout.splitlines() if l.startswith('FAIL')][0]
            log=W/f'TEST-RESULTS/ALPHA-{VERSION}/kernel'/(caught.split()[1]+'.log')
            why=[l for l in log.read_text().splitlines() if l.startswith(('FAIL','KERNEL PANIC','Cause'))] if only.startswith('self') else []
            caught+=' | '+(why[0] if why else 'hang or missing output'); break
    if not name:
        if caught: raise SystemExit('the unchanged kernel fails, so nothing below would mean anything: '+caught)
        continue
    print(('CAUGHT ' if caught else 'MISSED ')+name+(' -> '+caught if caught else ''),flush=True); missed+=not caught
print('missed',missed,'of',len(M)-1)
shutil.rmtree(W.parent,ignore_errors=True)
raise SystemExit(bool(missed))
