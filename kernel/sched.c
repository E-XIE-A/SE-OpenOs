/* Preemptive round-robin scheduler on one CPU. A process is a thread with a user address space. */
#include "kernel.h"

#define STACK_PAGES 2u
enum state { UNUSED, READY, RUNNING, SLEEPING, BLOCKED, DEAD };
struct thread {
    uint64_t sp, region, wake, switches;    /* region: guard page, then the stack */
    uint64_t ttbr0, tpidr, runtime;         /* user address space, user thread register, counter ticks used */
    struct process *proc;
    const void *channel;
    const char *name;
    enum state state;
    bool interrupted;                       /* being killed: never sleep again */
};
static struct thread threads[MAX_THREADS];
static int current;
static uint64_t switched_at;
static bool started;
extern void context_switch(uint64_t *save_sp, uint64_t load_sp);
extern char thread_trampoline[];

/* Interrupts must be masked. Slot 1 is the idle thread. */
static void schedule(void) {
    uint64_t now = ticks();
    for (int i = 0; i < MAX_THREADS; i++)
        if ((threads[i].state == SLEEPING || (threads[i].state == BLOCKED && threads[i].wake)) && now >= threads[i].wake) threads[i].state = READY;
    int next = -1;
    for (int n = 1; n <= MAX_THREADS; n++) {
        int i = (current + n) % MAX_THREADS;
        if (i != 1 && (threads[i].state == READY || (i == current && threads[i].state == RUNNING))) { next = i; break; }
    }
    if (next < 0) next = 1;
    if (next == current) return;
    int prev = current;
    if (threads[prev].state == RUNNING) threads[prev].state = READY;
    threads[next].state = RUNNING;
    threads[next].switches++;
    uint64_t counter = read_sysreg(cntvct_el0);
    threads[prev].runtime += counter - switched_at;
    switched_at = counter;
    current = next;
    threads[prev].tpidr = read_sysreg(tpidr_el0);
    write_sysreg(tpidr_el0, threads[next].tpidr);
    if (threads[prev].ttbr0 != threads[next].ttbr0) uvm_activate(threads[next].ttbr0);
    context_switch(&threads[prev].sp, threads[next].sp);
}

static void idle(void *arg) {
    (void)arg;
    for (;;) __asm__ volatile("wfi");
}
void sched_init(void) {
    threads[0] = (struct thread){ .name = "main", .state = RUNNING, .ttbr0 = uvm_none() };
    switched_at = read_sysreg(cntvct_el0);
    if (thread_create("idle", idle, NULL) != 1) panic("cannot start the idle thread");
    started = true;
}

int thread_create(const char *name, void (*entry)(void *), void *arg) {
    return thread_create_for(NULL, uvm_none(), name, entry, arg);
}
int thread_create_for(struct process *proc, uint64_t ttbr0, const char *name, void (*entry)(void *), void *arg) {
    uint64_t stack_pa = pmm_alloc_contig(STACK_PAGES + 1);
    if (!stack_pa) return -1;
    uint64_t region = P2V(stack_pa);
    uint64_t flags = irq_save();
    int id = -1;
    for (int i = 0; i < MAX_THREADS; i++) if (threads[i].state == UNUSED) { id = i; break; }
    if (id >= 0) {
        vmm_unmap(region);
        uint64_t sp = region + (STACK_PAGES + 1) * PAGE_SIZE - 96;
        uint64_t *frame = (uint64_t *)(uintptr_t)sp;    /* layout of context_switch */
        frame[1] = (uintptr_t)thread_trampoline;
        frame[2] = (uintptr_t)entry;
        frame[3] = (uintptr_t)arg;
        threads[id] = (struct thread){ .sp = sp, .region = region, .name = name, .state = READY,
                                        .ttbr0 = ttbr0, .proc = proc };
    }
    irq_restore(flags);
    if (id < 0) for (unsigned i = 0; i <= STACK_PAGES; i++) pmm_free(stack_pa + i * PAGE_SIZE);
    return id;
}
void thread_yield(void) {
    uint64_t flags = irq_save();
    schedule();
    irq_restore(flags);
}
void thread_sleep(uint64_t n) {
    uint64_t flags = irq_save();
    uint64_t now = ticks();
    threads[current].wake = n > UINT64_MAX - now ? UINT64_MAX : now + n;
    /* The kill may have arrived just before this point, when there was no sleep to end. */
    if (!threads[current].interrupted) threads[current].state = SLEEPING;
    schedule();
    irq_restore(flags);
}
void thread_exit(void) {
    irq_save();
    if (current <= 1) panic("thread '%s' must not exit", threads[current].name);
    threads[current].state = DEAD;          /* thread_join frees the stack */
    thread_wake(&threads[current]);
    schedule();
    panic("a dead thread was scheduled");
}
void thread_join(int id) {
    if (id <= 1 || id >= MAX_THREADS || id == current) panic("bad thread id %d in join", id);
    uint64_t flags = irq_save();
    while (threads[id].state != DEAD) {
        if (threads[id].state == UNUSED) { irq_restore(flags); return; }
        thread_block(&threads[id]);
    }
    uint64_t region = threads[id].region;
    vmm_map(region, VM_DATA);
    threads[id] = (struct thread){ .state = UNUSED };
    irq_restore(flags);
    for (unsigned i = 0; i <= STACK_PAGES; i++)
        if (pmm_free(V2P(region) + i * PAGE_SIZE) != PMM_OK) panic("thread stack freed twice");
}
void thread_block(const void *channel) { thread_block_until(channel, 0); }
void thread_block_until(const void *channel, uint64_t tick) {
    threads[current].channel = channel;
    threads[current].wake = tick;
    threads[current].state = BLOCKED;
    schedule();
    threads[current].channel = NULL;
}
void thread_block_for(const void *channel, uint64_t n) {
    uint64_t now = ticks();
    threads[current].channel = channel;
    threads[current].wake = n > UINT64_MAX - now ? UINT64_MAX : now + n;
    if (!threads[current].interrupted) threads[current].state = SLEEPING;
    schedule();
    threads[current].channel = NULL;
}
void thread_wake(const void *channel) {
    uint64_t flags = irq_save();
    for (int i = 0; i < MAX_THREADS; i++)
        if ((threads[i].state == BLOCKED || threads[i].state == SLEEPING) && threads[i].channel == channel) threads[i].state = READY;
    irq_restore(flags);
}
void thread_interrupt(int id) {
    uint64_t flags = irq_save();
    if (id > 1 && id < MAX_THREADS) {
        threads[id].interrupted = true;
        if (threads[id].state == BLOCKED || threads[id].state == SLEEPING) threads[id].state = READY;
    }
    irq_restore(flags);
}
void thread_drop_user(void) {
    uint64_t flags = irq_save();
    threads[current].ttbr0 = uvm_none();
    uvm_activate(uvm_none());
    irq_restore(flags);
}
void sched_tick(void) {
    /* A thread switched in less than half a tick ago keeps the CPU until the next tick. Otherwise
     * a program that always yields just before the tick leaves the others almost no time. */
    if (current != 1 && threads[current].state == RUNNING &&
        read_sysreg(cntvct_el0) - switched_at < read_sysreg(cntfrq_el0) / TICK_HZ / 2) return;
    if (started) schedule();
}

bool sched_info(int id, struct thread_info *out) {
    static const char *const names[] = {"unused", "ready", "running", "sleeping", "blocked", "dead"};
    if (id < 0 || id >= MAX_THREADS || threads[id].state == UNUSED) return false;
    *out = (struct thread_info){ id, threads[id].name, names[threads[id].state], threads[id].switches, 0 };
    uint64_t flags = irq_save(), run = threads[id].runtime;
    if (id == current) run += read_sysreg(cntvct_el0) - switched_at;
    irq_restore(flags);
    uint64_t freq = read_sysreg(cntfrq_el0);
    out->cpu_us = run / freq * 1000000 + run % freq * 1000000 / freq;
    return true;
}
const char *sched_guard_owner(uint64_t addr) {
    if ((addr & ~PAGE_MASK) == (uintptr_t)__boot_guard) return "main";
    for (int i = 1; i < MAX_THREADS; i++)
        if (threads[i].state != UNUSED && threads[i].region == (addr & ~PAGE_MASK)) return threads[i].name;
    return NULL;
}
struct process *current_process(void) { return threads[current].proc; }
const char *sched_current_name(void) { return started ? threads[current].name : "early boot"; }
