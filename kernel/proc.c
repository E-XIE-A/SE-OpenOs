/* User processes: one thread and one private address space each. */
#include "handle.h"

enum proc_state { FREE, LOADING, RUNNING, ZOMBIE };
#define ORPHAN UINT64_MAX
#define KERNEL_STACK_PAGES 3u
struct process {
    enum proc_state state;
    uint64_t pid, parent, root, heap_next, entry, user_sp, syscalls;
    size_t pages, peak;
    int tid, status;
    volatile int killed;                    /* nonzero: status to exit with */
    const char *name;
    struct handle handles[MAX_HANDLES];
};
struct program { const char *name; const uint8_t *start, *end; };
extern const struct program programs[];     /* programs.S, ends with a null name */
static struct process procs[MAX_PROCS];
static uint64_t next_pid = 1;
static char reaper_channel;

static struct process *find(uint64_t pid) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != FREE && procs[i].pid == pid) return &procs[i];
    return NULL;
}
static uint64_t asid_of(const struct process *p) { return (uint64_t)(p - procs) + 1; }

struct handle *process_handles(struct process *p) { return p->handles; }

static bool charge(struct process *p, size_t n) {
    if (n > PROC_PAGE_LIMIT - p->pages) return false;
    p->pages += n;
    if (p->pages > p->peak) p->peak = p->pages;
    return true;
}
/* Map one new zeroed page. Reserves room for a page table it might need. */
static int add_page(struct process *p, uint64_t va, enum vm_kind kind, uint64_t *out) {
    if (p->pages + 2 > PROC_PAGE_LIMIT) return E_NOMEM;
    uint64_t pa = pmm_alloc();
    if (!pa) return E_NOMEM;
    size_t tables = 0;
    int rc = uvm_map(p->root, va, pa, kind, &tables);
    charge(p, tables);
    if (rc) { pmm_free(pa); return rc; }
    charge(p, 1);
    if (out) *out = pa;
    return 0;
}

static int load(struct process *p, const struct program *prog, const char *arg) {
    struct elf_image image;
    if (!elf_parse(prog->start, (size_t)(prog->end - prog->start), &image)) return E_BADELF;
    int rc;
    uint64_t pa;
    for (int i = 0; i < image.count; i++) {
        struct elf_segment *s = &image.seg[i];
        enum vm_kind kind = s->exec ? VM_CODE : s->write ? VM_DATA : VM_RODATA;
        for (uint64_t off = 0; off < s->memsz; off += PAGE_SIZE) {
            if ((rc = add_page(p, s->va + off, kind, &pa))) return rc;
            if (off < s->filesz) {
                size_t n = s->filesz - off < PAGE_SIZE ? s->filesz - off : PAGE_SIZE;
                memcpy((void *)P2V(pa), prog->start + s->offset + off, n);
                if (s->exec) sync_icache(P2V(pa), n);
            }
        }
    }
    for (unsigned i = USER_STACK_PAGES; i > 0; i--)     /* the page below stays unmapped */
        if ((rc = add_page(p, USER_STACK_TOP - i * PAGE_SIZE, VM_DATA, &pa))) return rc;
    char *top = (char *)P2V(pa) + PAGE_SIZE - ARG_MAX;
    for (int i = 0; i < ARG_MAX - 1 && arg[i]; i++) top[i] = arg[i];
    p->user_sp = USER_STACK_TOP - ARG_MAX;
    p->entry = image.entry;
    return 0;
}

static void user_thread(void *arg) {
    struct process *p = arg;
    struct trapframe frame;
    memset(&frame, 0, sizeof frame);        /* no kernel values leak into a new process */
    frame.x[0] = p->user_sp;                /* the argument string sits just above the stack */
    frame.sp = p->user_sp;
    frame.elr = p->entry;
    enter_user(&frame);
}

int proc_spawn(const char *name, const char *arg, uint64_t parent) {
    const struct program *prog = programs;
    while (prog->name && !streq(prog->name, name)) prog++;
    if (!prog->name) return E_NOENT;

    uint64_t flags = irq_save();
    struct process *p = NULL;
    for (int i = 0; i < MAX_PROCS && !p; i++) if (procs[i].state == FREE) p = &procs[i];
    if (p) *p = (struct process){ .state = LOADING, .pid = next_pid++, .parent = parent, .tid = -1,
                                  .name = prog->name, .heap_next = USER_HEAP_BASE };
    irq_restore(flags);
    if (!p) return E_AGAIN;

    int rc = E_NOMEM;
    p->root = uvm_create();
    if (p->root) {
        charge(p, 1 + KERNEL_STACK_PAGES);
        rc = load(p, prog, arg);
        if (!rc) {
            handle_inherit(p, parent ? current_process() : NULL);
            flags = irq_save();             /* the thread must not run before RUNNING is set */
            p->tid = thread_create_for(p, p->root | asid_of(p) << 48, p->name, user_thread, p);
            if (p->tid < 0) rc = E_NOMEM; else p->state = RUNNING;
            irq_restore(flags);
            if (rc) handle_close_all(p);
        }
        if (rc) uvm_destroy(p->root, asid_of(p));
    }
    if (rc) { p->state = FREE; return rc; }
    return (int)p->pid;
}

static void proc_exit(int status) __attribute__((noreturn));
static void proc_exit(int status) {
    struct process *p = current_process();
    handle_close_all(p);
    thread_drop_user();
    uvm_destroy(p->root, asid_of(p));
    irq_save();
    p->root = 0;
    p->status = status;
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != FREE && procs[i].parent == p->pid) procs[i].parent = ORPHAN;
    p->state = ZOMBIE;
    thread_wake(p);
    thread_wake(&reaper_channel);
    thread_exit();
}

static int reap(struct process *p) {
    int status = p->status;
    thread_join(p->tid);
    p->state = FREE;
    return status;
}
int proc_wait(uint64_t pid, uint64_t parent) {
    uint64_t flags = irq_save();
    struct process *p = find(pid), *self = current_process();
    int rc = E_CHILD;
    if (p && p->parent == parent) {
        while (p->state != ZOMBIE && !(self && self->killed)) thread_block(p);
        rc = p->state == ZOMBIE ? reap(p) : E_INVAL;
    }
    irq_restore(flags);
    return rc;
}
bool proc_finished(uint64_t pid) {
    uint64_t flags = irq_save();
    struct process *p = find(pid);
    bool done = !p || p->state == ZOMBIE;
    irq_restore(flags);
    return done;
}
int proc_kill(uint64_t pid, uint64_t parent) {
    uint64_t flags = irq_save();
    struct process *p = find(pid);
    int rc = E_CHILD;
    if (p && (!parent || p->parent == parent)) {
        if (p->state != ZOMBIE && !p->killed) { p->killed = STATUS_KILLED; thread_interrupt(p->tid); }
        rc = 0;
    }
    irq_restore(flags);
    return rc;
}

/* Collects processes whose parent has already gone. */
static void reaper(void *arg) {
    (void)arg;
    for (;;) {
        uint64_t flags = irq_save();
        struct process *p = NULL;
        for (int i = 0; i < MAX_PROCS && !p; i++)
            if (procs[i].state == ZOMBIE && procs[i].parent == ORPHAN) p = &procs[i];
        if (p) reap(p); else thread_block(&reaper_channel);
        irq_restore(flags);
    }
}
void proc_init(void) {
    if (thread_create("reaper", reaper, NULL) < 0) panic("cannot start the reaper thread");
}

int proc_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_PROCS; i++) n += procs[i].state != FREE;
    return n;
}
void proc_list(void) {
    static const char *const names[] = {"", "loading", "alive", "finished"};
    kprintf("PID   PARENT  NAME        STATE     MEM KiB  CPU ms  SYSCALLS\n");
    for (int i = 0; i < MAX_PROCS; i++) {
        uint64_t flags = irq_save();
        struct process p = procs[i];
        struct thread_info t = {0};
        if (p.state != FREE && p.tid >= 0) sched_info(p.tid, &t);
        irq_restore(flags);
        if (p.state == FREE) continue;
        kprintf("%4lu  ", p.pid);
        if (p.parent == ORPHAN) kprintf("     -"); else kprintf("%6lu", p.parent);
        kprintf("  %12s%10s%7lu  %6lu  %8lu\n", p.name, names[p.state], p.pages * PAGE_SIZE / 1024, t.cpu_us / 1000, p.syscalls);
    }
}
bool proc_row(int slot, struct proc_row *out) {
    uint64_t flags = irq_save();
    const struct process *p = &procs[slot];
    bool ok = slot >= 0 && slot < MAX_PROCS && p->state != FREE;
    if (ok) {
        *out = (struct proc_row){ .pid = p->pid, .pages = p->pages, .tid = p->tid };
        for (size_t i = 0; i < sizeof out->name - 1 && p->name[i]; i++) out->name[i] = p->name[i];
    }
    irq_restore(flags);
    return ok;
}
void proc_programs(void) {
    for (const struct program *p = programs; p->name; p++) kprintf("%s\n", p->name);
}

/* ---- traps from user mode ---- */
extern void describe_fault(const struct trapframe *f);

void user_return_check(void) {              /* interrupts masked, about to enter user mode */
    struct process *p = current_process();
    if (p->killed) { irq_enable(); proc_exit(p->killed); }
}
void user_trap(struct trapframe *f) {
    struct process *p = current_process();
    irq_enable();
    if ((f->esr >> 26 & 0x3f) == 0x15) {
        p->syscalls++;
        f->x[0] = (uint64_t)syscall_dispatch(f->x[8], f->x[0], f->x[1], f->x[2], f->x[3]);
        return;
    }
    uint64_t flags = irq_save();
    kprintf("[%s, pid %lu] stopped: ", p->name, p->pid);
    describe_fault(f);
    irq_restore(flags);
    proc_exit(STATUS_FAULT);
}

/* ---- system calls ---- */
static int copy_string(struct process *p, char *dst, uint64_t src, size_t max) {
    for (size_t i = 0; i < max; i++) {
        if (!uvm_copy_in(p->root, &dst[i], src + i, 1)) return E_FAULT;
        if (!dst[i]) return 0;
    }
    return E_INVAL;
}
int copy_user_string(char *dst, uint64_t src, size_t max) { return copy_string(current_process(), dst, src, max); }
static int64_t sys_write(struct process *p, uint64_t h, uint64_t buf, uint64_t len) {
    char chunk[HANDLE_IO_MAX];
    struct handle *handle = handle_get(p, h);
    if (!handle || !handle->ops->write) return E_BADH;
    uint64_t done = 0;
    if (len > IO_MAX) len = IO_MAX;
    while (done < len) {
        size_t n = len - done < sizeof chunk ? len - done : sizeof chunk;
        if (!uvm_copy_in(p->root, chunk, buf + done, n)) return done ? (int64_t)done : E_FAULT;
        int64_t rc = handle->ops->write(handle->obj, chunk, n);
        if (rc <= 0) return done ? (int64_t)done : rc;
        done += (uint64_t)rc;
        if ((size_t)rc < n) break;
    }
    return (int64_t)done;
}
/* One read operation: returns as soon as anything is available. */
static int64_t sys_read(struct process *p, uint64_t h, uint64_t buf, uint64_t len) {
    char chunk[HANDLE_IO_MAX];
    struct handle *handle = handle_get(p, h);
    if (!handle || !handle->ops->read) return E_BADH;
    size_t n = len < sizeof chunk ? len : sizeof chunk;
    uint64_t pa;                            /* refuse a bad buffer before taking any data */
    for (size_t i = 0; i < n; i++) if ((i == 0 || !((buf + i) & PAGE_MASK)) && !uvm_lookup(p->root, buf + i, true, &pa)) return E_FAULT;
    if (!n) return 0;
    int64_t rc = handle->ops->read(handle->obj, chunk, n);
    if (rc > 0 && !uvm_copy_out(p->root, buf, chunk, (size_t)rc)) return E_FAULT;
    return rc;
}
static int64_t sys_spawn(struct process *p, uint64_t uname, uint64_t uarg) {
    char name[NAME_MAX], arg[ARG_MAX];
    int rc = copy_string(p, name, uname, sizeof name);
    if (!rc) rc = copy_string(p, arg, uarg, sizeof arg);
    return rc ? rc : proc_spawn(name, arg, p->pid);
}
static int64_t sys_unmap(struct process *p, uint64_t va, uint64_t n) {
    if ((va & PAGE_MASK) || va < USER_HEAP_BASE || va >= p->heap_next || !n || n > (p->heap_next - va) / PAGE_SIZE) return E_INVAL;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t pa = uvm_unmap(p->root, va + i * PAGE_SIZE);
        if (pa) { pmm_free(pa); p->pages--; }   /* already unmapped pages are skipped */
    }
    return 0;
}
static int64_t sys_map(struct process *p, uint64_t n) {
    uint64_t va = p->heap_next;
    if (!n || n > PROC_PAGE_LIMIT) return n ? E_NOMEM : E_INVAL;
    if ((n + 1) * PAGE_SIZE > USER_HEAP_END - va) return E_NOMEM;
    p->heap_next = va + (n + 1) * PAGE_SIZE;    /* one unmapped page after each block */
    for (uint64_t i = 0; i < n; i++) {
        int rc = add_page(p, va + i * PAGE_SIZE, VM_DATA, NULL);
        if (rc) { sys_unmap(p, va, n); return rc; }
    }
    return (int64_t)va;
}
static int64_t sys_info(struct process *p, uint64_t out) {
    struct thread_info t = {0};
    sched_info(p->tid, &t);
    struct proc_info info = { p->pid, p->parent == ORPHAN ? 0 : p->parent, p->pages, p->peak, PROC_PAGE_LIMIT,
                              t.cpu_us, p->syscalls, t.switches };
    return uvm_copy_out(p->root, out, &info, sizeof info) ? 0 : E_FAULT;
}
static int64_t sys_sleep(struct process *p, uint64_t n) {
    uint64_t flags = irq_save();            /* a kill that arrived just before this must not be slept through */
    if (!p->killed) thread_sleep(n);
    irq_restore(flags);
    return 0;
}

int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    (void)a3;
    struct process *p = current_process();
    switch (nr) {
    case SYS_EXIT:   proc_exit((int)(a0 & 0xff));
    case SYS_WRITE:  return sys_write(p, a0, a1, a2);
    case SYS_GETPID: return (int64_t)p->pid;
    case SYS_YIELD:  thread_yield(); return 0;
    case SYS_SLEEP:  return sys_sleep(p, a0);
    case SYS_TICKS:  return (int64_t)ticks();
    case SYS_SPAWN:  return sys_spawn(p, a0, a1);
    case SYS_WAIT:   return proc_wait(a0, p->pid);
    case SYS_KILL:   return proc_kill(a0, p->pid);
    case SYS_MAP:    return sys_map(p, a0);
    case SYS_UNMAP:  return sys_unmap(p, a0, a1);
    case SYS_INFO:   return sys_info(p, a0);
    case SYS_READ:   return sys_read(p, a0, a1, a2);
    case SYS_CLOSE:  return handle_close(p, a0);
    default:         return E_NOSYS;
    }
}
