"""Plant one bug at a time in a temporary copy of the kernel; the QEMU or host tests must catch each one.

Needs clang, gcc, lld, make and QEMU. Run: python3 tests/kernel_planted_bugs.py [FILE.c or BUG NAME ...]
"""
import shutil,subprocess,sys,tempfile
from pathlib import Path
SRC=Path(__file__).resolve().parents[1]; W=Path(tempfile.mkdtemp())/'mut'
VERSION=(SRC/'VERSION').read_text().strip()
HOST='host'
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
("file leaked when handles run out","file.c","if (rc < 0) file_release(f);","","selftest-disk"),
("disk request too long","blk.c","count <= BLK_MAX_SECTORS && ","","selftest-disk"),
("disk errors ignored","blk.c","return status == 0 ? 0 : E_IO;","return 0;","disk-read-error"),
("flush never sent","blk.c","return can_flush ? request(T_FLUSH, 0, 0) : 0;","return 0 * (int)can_flush;","disk-flush-error"),
("device request id unchecked","virtio.c","i >= q->num || !q->chain[i] ||","","selftest-512M"),
("device length unchecked","virtio.c"," || n > q->room[i]","","selftest-512M"),
("device count unchecked","virtio.c","if (ready > q->num) return VIRTQ_BROKEN;","","selftest-512M"),
("queue slots never reused","virtio.c","left--, d = q->next[d]) q->busy[d] = false;","left--, d = q->next[d]) { }","selftest-512M")]
if len(sys.argv)>1: M=[m for m in M if any(w in (m[1],m[0]) for w in sys.argv[1:])]      # chosen files or names only
missed=0
for name,f,a,b,*how in M:
    shutil.rmtree(W,ignore_errors=True); shutil.copytree(SRC,W,ignore=shutil.ignore_patterns('TEST-RESULTS','native-ios'))
    p=W/'kernel'/f; s=p.read_text()
    for x,y in zip(*( (a,b) if isinstance(a,tuple) else ((a,),(b,)) )):
        assert x in s,(name,x); s=s.replace(x,y,1)
    p.write_text(s)
    r=subprocess.run(['make','-C',str(W/'kernel'),'all'],capture_output=True,text=True)
    if r.returncode: print("BUILD?",name,r.stderr[-300:]); missed+=1; continue
    src=(W/'tests/run_kernel_qemu.py'); src.write_text(src.read_text().replace('timeout=90','timeout=40' if how else 'timeout=12'))
    caught=None
    if how==[HOST]:
        r=subprocess.run([sys.executable,'-m','pytest','-xq',str(W/'tests/test_storage.py')],capture_output=True,text=True,cwd=W)
        assert 'skipped' not in r.stdout,'the host tests need gcc on Linux'
        if r.returncode: caught='host: '+([l for l in r.stdout.splitlines() if l.startswith('E  ')] or ['?'])[0][4:150].strip()
    for only in how or ('selftest-512M','overflow','fault'):
        if only==HOST: continue
        r=subprocess.run([sys.executable,str(src),'--only',only],capture_output=True,text=True)
        if r.returncode:
            caught=[l.strip() for l in r.stdout.splitlines() if l.startswith('FAIL')][0]
            name_=caught.split()[1]
            log=W/f'TEST-RESULTS/ALPHA-{VERSION}/kernel/{name_}.log'
            why=[l for l in log.read_text().splitlines() if l.startswith(('FAIL','KERNEL PANIC','Cause'))] if name_.startswith('self') else []
            why=why or [l.strip() for l in r.stdout.splitlines() if l.startswith('      ')]
            caught+=' | '+(why[0] if why else 'hang or missing output'); break
    print(('CAUGHT ' if caught else 'MISSED ')+name+(' -> '+caught if caught else ''),flush=True); missed+=not caught
print('missed',missed,'of',len(M))
shutil.rmtree(W.parent,ignore_errors=True)
raise SystemExit(bool(missed))
