/* User processes: one thread and one private address space each. */
#include "handle.h"
#include "file.h"
#include "app.h"
#include "fs.h"
#include "net.h"
#include "perm.h"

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
    uint64_t tree;                          /* first process of the tree, for PROC_TREE_LIMIT */
    uint64_t job, outer;                    /* console job, and the job that lent it the console */
    bool shell;                             /* gives every child its own job */
    int pipes;
    char own_name[NAME_MAX];                /* its name, also when it came from the disk */
    bool built_in;                          /* part of the kernel's image: only then does the name say what it is */
    uint64_t started;
    struct perm_state perms;
    uint64_t heap_base, stack_top;          /* random for every process */
};
struct program { const char *name; const uint8_t *start, *end; };
extern const struct program programs[];     /* programs.S, ends with a null name */
static struct process procs[MAX_PROCS];
uint64_t proc_next_pid = 1;
static char reaper_channel;
static void job_leave(struct process *p);
static void user_fault_log(const struct process *p, const struct trapframe *f);

static struct process *find(uint64_t pid) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != FREE && procs[i].pid == pid) return &procs[i];
    return NULL;
}
/* Pids are returned as an int, so they wrap before going negative and skip any still in use. */
static uint64_t new_pid(void) {
    do if (proc_next_pid > INT32_MAX) proc_next_pid = 1; while (find(proc_next_pid++));
    return proc_next_pid - 1;
}
/* Random places for the stack and the heap. Each stays inside one 32 MiB page table, so that
 * the memory a program is charged for does not depend on luck. */
#define REGION (1UL << 25)
static void choose_layout(struct process *p) {
    uint64_t r = perm_random64();
    p->heap_base = p->heap_next = USER_HEAP_BASE + r % 256 * REGION + (r >> 8) % 512 * PAGE_SIZE;
    p->stack_top = USER_STACK_LOW + (r >> 20) % ((USER_STACK_TOP - USER_STACK_LOW) / REGION) * REGION
                   + (8 + (r >> 32) % 2041) * PAGE_SIZE;
}
struct perm_state *process_perms(struct process *p) { return &p->perms; }
uint64_t process_tree(struct process *p) { return p->tree; }
uint64_t process_pid(struct process *p) { return p->pid; }
const char *process_name(struct process *p) { return p->name; }
static uint64_t asid_of(const struct process *p) { return (uint64_t)(p - procs) + 1; }

uint64_t process_root(struct process *p) { return p->root; }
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
            }
            if (s->exec) sync_icache(P2V(pa), PAGE_SIZE);   /* the zeroed rest too: it may hold old code */
        }
    }
    for (unsigned i = USER_STACK_PAGES; i > 0; i--)     /* the page below stays unmapped */
        if ((rc = add_page(p, p->stack_top - i * PAGE_SIZE, VM_DATA, &pa))) return rc;
    char *top = (char *)P2V(pa) + PAGE_SIZE - ARG_MAX;
    for (int i = 0; i < ARG_MAX - 1 && arg[i]; i++) top[i] = arg[i];
    p->user_sp = p->stack_top - ARG_MAX;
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

int proc_spawn(const char *name, const char *arg, uint64_t parent) { return proc_spawn_io(name, arg, parent, ~0UL, ~0UL); }
/* May this process start another? The last slots are kept for the kernel console, and one
 * tree of processes (orphans included) can only take part of the table. */
static bool may_spawn(const struct process *self) {
    int used = 0, tree = 0;
    for (int i = 0; i < MAX_PROCS; i++) {
        used += procs[i].state != FREE;
        tree += procs[i].state != FREE && procs[i].tree == self->tree;
    }
    return !self->killed && used < MAX_PROCS - PROC_RESERVED && tree < PROC_TREE_LIMIT;
}
/* What the user opens from the launcher or the file manager is a family of its own, as if it had
 * been started at the console: one program cannot use up the limits of another. */
static bool opens_for_user(const struct process *p) { return app_process_is(p, "launcher") || app_process_is(p, "files"); }
/* limit: the most it may do. built_in: the program is part of the kernel. */
static int start(const struct program *prog, const char *arg, uint64_t parent, uint64_t in, uint64_t out,
                 const struct perm_set *limit, bool built_in) {
    uint64_t flags = irq_save();
    struct process *p = NULL, *self = parent ? current_process() : NULL;
    if (!self || may_spawn(self))
        for (int i = 0; i < MAX_PROCS && !p; i++) if (procs[i].state == FREE) p = &procs[i];
    if (p) *p = (struct process){ .state = LOADING, .pid = new_pid(), .parent = parent, .tid = -1,
                                  .built_in = built_in };
    if (p) {
        for (int i = 0; i < NAME_MAX - 1 && prog->name[i]; i++) p->own_name[i] = prog->name[i];
        p->name = p->own_name;
        p->tree = self && !opens_for_user(self) ? self->tree : p->pid;
        p->job = self && !self->shell ? self->job : p->pid;
        p->outer = !self ? 0 : self->shell ? self->job : self->outer;
        perm_tree_enter(p->tree);
    }
    irq_restore(flags);
    if (!p) return E_AGAIN;
    /* Never more than the parent may give, and never more than the limit. */
    p->perms.own = self ? self->perms.children : *perm_full();
    perm_intersect(&p->perms.own, limit);
    p->perms.children = p->perms.own;
    choose_layout(p);

    int rc = E_NOMEM;
    p->root = uvm_create();
    if (p->root) {
        charge(p, 1 + KERNEL_STACK_PAGES);
        rc = load(p, prog, arg);
        if (!rc) {
            handle_inherit(p, self, in, out);
            flags = irq_save();             /* the thread must not run before RUNNING is set */
            p->tid = thread_create_for(p, p->root | asid_of(p) << 48, p->name, user_thread, p);
            p->started = ticks();
            if (p->tid < 0) rc = E_NOMEM; else p->state = RUNNING;
            irq_restore(flags);
            if (rc) handle_close_all(p);
        }
        if (rc) uvm_destroy(p->root, asid_of(p));
    }
    if (rc) { perm_tree_leave(p->tree); p->state = FREE; return rc; }
    return (int)p->pid;
}
/* The programs of the laboratory delete and litter files by design, so a normal start does not know them. */
bool proc_laboratory;
static bool hidden(const char *name) { return !proc_laboratory && name[0] == 'l' && name[1] == 'a' && name[2] == 'b' && name[3] == '_'; }
static const struct program *find_program(const char *name) {
    const struct program *prog = programs;
    while (prog->name && !streq(prog->name, name)) prog++;
    return prog->name && !hidden(name) ? prog : NULL;
}
static int start_builtin(const char *name, const char *arg, uint64_t parent, uint64_t in, uint64_t out, const struct perm_set *limit) {
    const struct program *prog = find_program(name);
    if (!prog) return E_NOENT;
    struct perm_set most;
    perm_builtin(name, &most);
    if (limit) perm_intersect(&most, limit);
    return start(prog, arg, parent, in, out, &most, true);
}
/* A program file. It is read once into kernel memory; the checks and the start both use that copy,
 * so later changes to the file mean nothing to us. */
static int start_file(const char *path, const char *arg, uint64_t parent, uint64_t in, uint64_t out, bool unsigned_too) {
    struct app_image file;
    struct perm_manifest m;
    if (!fs_path_ok(path)) return E_INVAL;
    if (parent && !perm_check_path(path, PERM_FILES_READ)) return E_PERM;
    int rc = app_image_read(path, &file);
    if (rc) return rc;
    struct elf_image layout;
    rc = perm_check_program(file.data, file.size, app_base_name(path), &m);
    if (rc == E_NOSIG && !elf_parse(file.data, file.size, &layout)) rc = E_BADELF;     /* say what is really wrong */
    if (rc == E_NOSIG && unsigned_too) rc = 0;
    if (rc == E_NOSIG) perm_audit_refused(m.name);
    if (!rc) {
        struct program prog = { m.name, file.data, file.data + file.size };
        rc = start(&prog, arg, parent, in, out, &m.wants, false);
        if (rc > 0 && !m.known) perm_audit_start(m.name, rc, &m.wants);
    }
    app_image_free(&file);
    return rc;
}
int proc_spawn_io(const char *name, const char *arg, uint64_t parent, uint64_t in, uint64_t out) {
    return name[0] == '/' ? start_file(name, arg, parent, in, out, false) : start_builtin(name, arg, parent, in, out, NULL);
}
int proc_spawn_limited(const char *name, const char *arg, const struct perm_set *limit) {
    return start_builtin(name, arg, 0, ~0UL, ~0UL, limit);
}
int proc_spawn_unsigned(const char *path, const char *arg) { return start_file(path, arg, 0, ~0UL, ~0UL, true); }
int proc_spawn_detached(const char *name, const char *arg) {
    int pid = proc_spawn(name, arg, 0);
    uint64_t flags = irq_save();
    struct process *p = pid > 0 ? find((uint64_t)pid) : NULL;
    if (p) p->parent = ORPHAN;              /* the reaper collects it, also if it has already ended */
    thread_wake(&reaper_channel);
    irq_restore(flags);
    return pid;
}
bool app_builtin(const char *name, struct app_image *out) {
    const struct program *prog = find_program(name);
    if (prog) *out = (struct app_image){ (uint8_t *)(uintptr_t)prog->start, (size_t)(prog->end - prog->start) };
    return prog;
}
uint64_t app_process_pid(const struct process *p) { return p->pid; }
uint64_t app_process_started(const struct process *p) { return p->started; }
const char *app_process_name(const struct process *p) { return p->name; }
bool app_process_is(const struct process *p, const char *name) { return p->built_in && streq(p->name, name); }

static void proc_exit(int status) __attribute__((noreturn));
static void proc_exit(int status) {
    struct process *p = current_process();
    handle_close_all(p);
    app_process_exit(p, status);
    thread_drop_user();
    uvm_destroy(p->root, asid_of(p));
    irq_save();
    p->root = 0;
    p->status = status;
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state != FREE && procs[i].parent == p->pid) procs[i].parent = ORPHAN;
    p->state = ZOMBIE;
    job_leave(p);
    thread_wake(p);
    thread_wake(&reaper_channel);
    thread_exit();
}

static int reap(struct process *p) {
    int status = p->status;
    thread_join(p->tid);
    perm_tree_leave(p->tree);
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
        if (p->state != ZOMBIE && !p->killed) klog("kill: %s, pid %lu, by pid %lu", p->name, pid, parent);
        if (p->state != ZOMBIE && !p->killed) perm_audit(AUDIT_KILL, parent ? current_process()->tree : 0, parent, "stops pid %lu, %s", pid, p->name);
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
        *out = (struct proc_row){ .pid = p->pid, .pages = p->pages, .family = p->tree, .tid = p->tid };
        for (size_t i = 0; i < sizeof out->name - 1 && p->name[i]; i++) out->name[i] = p->name[i];
    }
    irq_restore(flags);
    return ok;
}
const char *proc_program(int i) {
    const struct program *p = programs;
    while (i-- && p->name) p++;
    return p->name;
}
void proc_programs(void) {
    for (const struct program *p = programs; p->name; p++) if (!hidden(p->name)) kprintf("%s\n", p->name);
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
    user_fault_log(p, f);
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
    if (handle->ops == &console_ops && !perm_check(PERM_CONSOLE)) return E_PERM;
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
    if (handle->ops == &console_ops && !perm_check(PERM_CONSOLE)) return E_PERM;
    size_t n = len < sizeof chunk ? len : sizeof chunk;
    uint64_t pa;                            /* refuse a bad buffer before taking any data */
    for (size_t i = 0; i < n; i++) if ((i == 0 || !((buf + i) & PAGE_MASK)) && !uvm_lookup(p->root, buf + i, true, &pa)) return E_FAULT;
    if (!n) return 0;
    int64_t rc = handle->ops->read(handle->obj, chunk, n);
    if (rc > 0 && !uvm_copy_out(p->root, buf, chunk, (size_t)rc)) return E_FAULT;
    return rc;
}
static int64_t sys_spawn(struct process *p, uint64_t uname, uint64_t uarg, uint64_t in, uint64_t out) {
    char name[PATH_MAX], arg[ARG_MAX];
    struct handle *hin = handle_get(p, in), *hout = handle_get(p, out);
    if ((in != ~0UL && !(hin && hin->ops->read)) || (out != ~0UL && !(hout && hout->ops->write))) return E_BADH;
    int rc = copy_string(p, name, uname, sizeof name);
    for (size_t i = 0; !rc && name[0] != '/' && name[i]; i++) if (i == NAME_MAX - 1) rc = E_INVAL;
    if (!rc) rc = copy_string(p, arg, uarg, sizeof arg);
    return rc ? rc : proc_spawn_io(name, arg, p->pid, in, out);
}
static int64_t sys_unmap(struct process *p, uint64_t va, uint64_t n) {
    if ((va & PAGE_MASK) || va < p->heap_base || va >= p->heap_next || !n || n > (p->heap_next - va) / PAGE_SIZE) return E_INVAL;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t pa = uvm_unmap(p->root, va + i * PAGE_SIZE);
        if (pa) { pmm_free(pa); p->pages--; }   /* already unmapped pages are skipped */
    }
    /* Reuse the addresses at the end of the heap, or repeated map and unmap would use up
     * addresses and page tables. Keep them if the page below is in use: it needs its gap. */
    uint64_t below;
    if (va + (n + 1) * PAGE_SIZE >= p->heap_next && !uvm_lookup(p->root, va - PAGE_SIZE, false, &below)) p->heap_next = va;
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

/* ---- jobs, process list and pipe counts ---- */
static uint64_t foreground;                 /* job that owns the console input; 0 = the kernel console */

bool process_killed(void) { struct process *p = current_process(); return p && p->killed; }
int process_pipes(uint64_t pid, int by) {
    uint64_t flags = irq_save();
    struct process *p = pid ? find(pid) : NULL;     /* the creator may be gone when a pipe ends */
    int rc = p && by > 0 && p->pipes >= PIPES_PER_PROCESS ? E_LIMIT : 0;
    if (p && !rc) p->pipes += by;
    irq_restore(flags);
    return rc;
}
static bool alive(const struct process *p) { return p->state == LOADING || p->state == RUNNING; }
/* All functions below run with interrupts masked. */
static uint64_t outer_job(uint64_t job) {
    for (int i = 0; i < MAX_PROCS; i++) if (alive(&procs[i]) && procs[i].job == job) return procs[i].outer;
    return 0;
}
static void set_foreground(uint64_t job) { foreground = job; input_foreground_changed(); }
/* When the last member ends, whoever lent that job the console gets it back. */
static void job_leave(struct process *p) {
    for (int i = 0; i < MAX_PROCS; i++) if (alive(&procs[i]) && procs[i].job == p->job) return;
    for (int i = 0; i < MAX_PROCS; i++) if (procs[i].outer == p->job) procs[i].outer = p->outer;
    if (foreground == p->job) set_foreground(p->outer);
}
static int lend_console(struct process *self, uint64_t pid) {
    if (!pid) { self->shell = true; return 0; }
    uint64_t lent = 0, job = foreground;            /* only a job in the lending chain may decide */
    while (job && job != self->job) { lent = job; job = outer_job(job); }
    if (!job) return E_INVAL;
    if (pid == self->pid) { set_foreground(self->job); return 0; }
    struct process *child = find(pid);
    if (!child || child->parent != self->pid) return E_CHILD;
    if (!alive(child) || child->job == self->job) return 0;
    if (!lent) { set_foreground(child->job); return 0; }
    uint64_t old = child->job;                      /* another stage of the pipeline in front */
    for (int i = 0; i < MAX_PROCS; i++) {
        if (procs[i].job == old) procs[i].job = lent;
        if (procs[i].outer == old) procs[i].outer = lent;
    }
    input_foreground_changed();
    return 0;
}
int proc_foreground(uint64_t pid) {
    uint64_t flags = irq_save();
    struct process *p = pid ? find(pid) : NULL;
    int rc = pid && (!p || p->parent) ? E_CHILD : 0;
    if (!rc && (!p || alive(p))) set_foreground(p ? p->job : 0);
    irq_restore(flags);
    return rc;
}
bool proc_foreground_active(void) { return foreground != 0; }
bool proc_is_foreground(void) {
    struct process *p = current_process();
    return foreground == (p ? p->job : 0);
}
static int kill_below(bool hit[MAX_PROCS], uint64_t job, uint64_t keep) {      /* those hit or in job, and their descendants */
    int n = 0;
    bool more = true;
    while (more) {
        more = false;
        for (int i = 0; i < MAX_PROCS; i++) {
            if (hit[i] || !alive(&procs[i])) continue;
            hit[i] = job && procs[i].job == job;
            for (int k = 0; k < MAX_PROCS; k++) if (hit[k] && procs[k].pid == procs[i].parent) hit[i] = true;
            more = more || hit[i];
        }
    }
    for (int i = 0; i < MAX_PROCS; i++) if (hit[i] && procs[i].pid != keep) { proc_kill(procs[i].pid, 0); n++; }
    return n;
}
static void kill_job(uint64_t job) { bool hit[MAX_PROCS] = {0}; kill_below(hit, job, 0); }
int proc_interrupt_below(uint64_t pid, uint64_t parent) {
    bool hit[MAX_PROCS] = {0};
    uint64_t flags = irq_save();
    struct process *p = find(pid);
    int rc = p && p->parent == parent ? 0 : E_CHILD;
    if (!rc && alive(p)) { hit[p - procs] = true; rc = kill_below(hit, 0, pid); }
    irq_restore(flags);
    return rc;
}
bool proc_interrupt(bool everything) {
    uint64_t flags = irq_save();
    bool shell = false;
    for (int i = 0; i < MAX_PROCS; i++) shell = shell || (alive(&procs[i]) && procs[i].job == foreground && procs[i].shell);
    if (everything) for (uint64_t job = foreground; job; job = outer_job(job)) kill_job(job);
    else if (!shell) kill_job(foreground);
    irq_restore(flags);
    return everything || !shell;
}
static void user_fault_log(const struct process *p, const struct trapframe *f) {
    klog("fault: %s, pid %lu, ESR 0x%lx, address 0x%lx, PC 0x%lx", p->name, p->pid, f->esr, f->far, f->elr);
    perm_audit(AUDIT_FAULT, p->tree, p->pid, "%s: ESR 0x%lx, address 0x%lx", p->name, f->esr, f->far);
}
static int64_t sys_procs(struct process *self, uint64_t index, uint64_t out) {
    if (index >= MAX_PROCS) return E_INVAL;
    struct proc_entry e;
    memset(&e, 0, sizeof e);
    uint64_t flags = irq_save();
    const struct process *p = &procs[index];
    struct thread_info t = {0};
    if (p->tid >= 0) sched_info(p->tid, &t);
    e.pid = p->pid;
    e.parent = p->parent == ORPHAN ? 0 : p->parent;
    e.job = p->job;
    e.pages = p->pages;
    e.cpu_us = t.cpu_us;
    e.syscalls = p->syscalls;
    e.finished = p->state == ZOMBIE;
    e.foreground = p->job == foreground;
    bool used = p->state != FREE;
    for (int i = 0; used && i < NAME_MAX - 1 && p->name[i]; i++) e.name[i] = p->name[i];
    irq_restore(flags);
    if (!used) return E_NOENT;
    return uvm_copy_out(self->root, out, &e, sizeof e) ? 0 : E_FAULT;
}
static int64_t sys_wait(struct process *p, uint64_t pid, uint64_t options) {
    uint64_t flags = irq_save();
    struct process *child = find(pid);
    bool running = child && child->parent == p->pid && child->state != ZOMBIE;
    irq_restore(flags);
    return running && (options & WAIT_NOW) ? E_AGAIN : proc_wait(pid, p->pid);
}
static int64_t sys_sleep(struct process *p, uint64_t n) {
    uint64_t flags = irq_save();            /* a kill between this check and the sleep would be lost */
    if (!p->killed) thread_sleep(n);
    irq_restore(flags);
    return 0;
}
static int64_t sys_foreground(struct process *p, uint64_t pid) {
    uint64_t flags = irq_save();
    int rc = lend_console(p, pid);
    irq_restore(flags);
    return rc;
}

int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    struct process *p = current_process();
    int refused = perm_syscall(nr);
    if (refused) return refused;
    switch (nr) {
    case SYS_EXIT:   proc_exit((int)(a0 & 0xff));
    case SYS_WRITE:  return sys_write(p, a0, a1, a2);
    case SYS_GETPID: return (int64_t)p->pid;
    case SYS_YIELD:  thread_yield(); return 0;
    case SYS_SLEEP:  return sys_sleep(p, a0);
    case SYS_TICKS:  return (int64_t)ticks();
    case SYS_TIME:   return a0 ? app_clock_local : app_clock_seconds();
    case SYS_SPAWN:  return sys_spawn(p, a0, a1, a2, a3);
    case SYS_WAIT:   return sys_wait(p, a0, a1);
    case SYS_KILL:   return proc_kill(a0, p->pid);
    case SYS_MAP:    return sys_map(p, a0);
    case SYS_UNMAP:  return sys_unmap(p, a0, a1);
    case SYS_INFO:   return sys_info(p, a0);
    case SYS_READ:   return sys_read(p, a0, a1, a2);
    case SYS_CLOSE:  return handle_close(p, a0);
    case SYS_PIPE:   return sys_pipe(p, p->pid, p->root, a0);
    case SYS_PROCS:  return sys_procs(p, a0, a1);
    case SYS_LOG_READ:   return sys_log_read(p->root, a0, a1);
    case SYS_FOREGROUND: return sys_foreground(p, a0);
    case SYS_OPEN: case SYS_LIST: case SYS_REMOVE: case SYS_MKDIR: case SYS_RENAME: case SYS_STAT:
                     return file_syscall(nr, a0, a1, a2);
    case SYS_APP_OPEN ... SYS_APP_STOP: case SYS_APP_WANTS: return app_syscall(p, nr, a0, a1, a2);
    case SYS_NET_CONNECT ... SYS_NET_LIST: return net_syscall(p, p->pid, nr, a0, a1, a2, a3);
    case SYS_RANDOM: case SYS_PERM_GET: case SYS_PERM_DROP:
                     return perm_sys(nr, a0, a1, a2);
    default:         return E_NOSYS;
    }
}
