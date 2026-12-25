/* Kernel self-tests. They run inside the booted kernel, on the real code paths. */
#include "kernel.h"
#include "file.h"
#include "perm.h"
#include "screen.h"
#include "net.h"

static int passed, failed;
static void check(bool ok, const char *name) {
    kprintf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    if (ok) passed++; else failed++;
}
void selftest_check(bool ok, const char *name) { check(ok, name); }
#define EC(esr)  ((esr) >> 26 & 0x3f)
#define FSC(esr) ((esr) >> 2 & 0xf)         /* 1 = not mapped, 3 = permission */
extern char probe_target[];
extern uint64_t reg_spin(uint64_t seed, uint64_t loops), reg_yield(uint64_t seed);
static uint64_t writable_word;
static const uint64_t constant_word = 7;

static void test_pmm(void) {
    size_t before = pmm_free_count();
    uint64_t a = pmm_alloc(), b = pmm_alloc();
    check(a && b && a != b && !((a | b) & PAGE_MASK), "pages: allocations are distinct and aligned");
    *(uint64_t *)P2V(a) = 0x1234;
    check(pmm_free(a) == PMM_OK && pmm_free(a) == PMM_DOUBLE_FREE, "pages: double free is rejected");
    check(pmm_free(b + 8) == PMM_BAD_ADDRESS && pmm_free(0) == PMM_BAD_ADDRESS, "pages: bad address is rejected");
    check(pmm_free(V2P((uintptr_t)__kernel_start)) == PMM_RESERVED, "pages: kernel memory cannot be freed");
    pmm_free(b);

    /* Take every page, linked through its first word, and stamp each one. */
    uint64_t head = 0, page;
    size_t count = 0;
    bool zeroed = true;
    while ((page = pmm_alloc())) {
        uint64_t *w = (uint64_t *)P2V(page);
        if (w[0] | w[1] | w[PAGE_SIZE / 8 - 1]) zeroed = false;
        w[0] = head;
        w[1] = w[PAGE_SIZE / 8 - 1] = ++count;
        head = page;
    }
    check(count == before && pmm_free_count() == 0, "pages: every free page can be used, then alloc reports out of memory");
    check(zeroed, "pages: pages arrive zeroed, including reused ones");
    check(thread_create("none", NULL, NULL) == -1, "pages: thread creation fails cleanly with no memory");
    bool intact = true, freed = true;
    for (size_t n = count; head; n--) {
        uint64_t *w = (uint64_t *)P2V(head);
        uint64_t next = w[0];
        if (w[1] != n || w[PAGE_SIZE / 8 - 1] != n) intact = false;
        if (pmm_free(head) != PMM_OK) { freed = false; break; }
        head = next;
    }
    check(intact, "pages: no page was handed out twice");
    check(freed && pmm_free_count() == before, "pages: all pages return to the pool");
}

static void test_vmm(void) {
    uint64_t code = (uintptr_t)probe_target, data = (uintptr_t)&writable_word;
    check((read_sysreg(sctlr_el1) & 1) && (read_sysreg(tcr_el1) >> 14 & 3) == 2, "memory: MMU is on with 16 KiB pages");
    check(probe_store(data) && probe_load(code) && probe_exec(code), "memory: allowed accesses work");
    check(!probe_store(code) && EC(probe_esr) == 0x25 && FSC(probe_esr) == 3 && probe_far == code,
          "memory: writing to code is denied");
    check(!probe_store((uintptr_t)&constant_word) && FSC(probe_esr) == 3, "memory: writing to constants is denied");
    check(!probe_exec(data) && EC(probe_esr) == 0x21 && FSC(probe_esr) == 3, "memory: running data is denied");
    check(!probe_exec((uintptr_t)&constant_word) && FSC(probe_esr) == 3, "memory: running constants is denied");
    check(!probe_load(0) && FSC(probe_esr) == 1, "memory: null pointer access faults");
    check(!probe_load(RAM_BASE) && !probe_load(V2P(code)), "memory: the kernel has left the low addresses");
    check(!probe_store((uintptr_t)__boot_guard) && FSC(probe_esr) == 1 &&
          !probe_store((uintptr_t)__fault_guard) && FSC(probe_esr) == 1, "memory: stack guard pages are unmapped");
    uint64_t page = P2V(pmm_alloc());
    bool ok = probe_store(page);
    vmm_unmap(page);
    ok = ok && !probe_store(page) && FSC(probe_esr) == 1;
    vmm_map(page, VM_RODATA);
    ok = ok && probe_load(page) && !probe_store(page) && FSC(probe_esr) == 3;
    vmm_map(page, VM_DATA);
    ok = ok && probe_store(page);
    pmm_free(V2P(page));
    check(ok, "memory: unmap, remap and permission changes take effect at once");
}

static void test_user_mapping(void) {
    if (!(read_sysreg(id_aa64mmfr1_el1) >> 20 & 0xf)) { kprintf("SKIP: CPU has no PAN\n"); return; }
    size_t tables = 0;
    uint64_t root = uvm_create(), page = pmm_alloc(), pa = 0, va = USER_HEAP_BASE, word = 0;
    bool ok = root && page && uvm_map(root, va, page, VM_DATA, &tables) == 0;
    /* Tagged per process (bit 11), and never executable by the kernel (bit 53). QEMU flushes
     * its TLB on every process switch, so a missing tag would only show on real hardware. */
    ok = ok && (uvm_entry(root, va) >> 11 & 1) && (uvm_entry(root, va) >> 53 & 1);
    uint64_t flags = irq_save();
    uvm_activate(root | 200UL << 48);
    ok = ok && !probe_load(va) && FSC(probe_esr) == 3 && !probe_store(va) && !probe_exec(va);
    uvm_activate(uvm_none());
    irq_restore(flags);
    ok = ok && uvm_copy_out(root, va + PAGE_SIZE - 8, "12345678", 8) && uvm_copy_in(root, &word, va + PAGE_SIZE - 8, 8) && word;
    ok = ok && !uvm_copy_out(root, va + PAGE_SIZE - 4, &word, 8) && uvm_lookup(root, va, true, &pa) && pa == page;
    uvm_destroy(root, 200);
    check(ok, "isolation: the kernel itself cannot touch user memory by accident");
}

static void test_timer(void) {
    uint64_t freq = read_sysreg(cntfrq_el0), start_tick = ticks();
    while (ticks() == start_tick) { }
    uint64_t t0 = ticks(), i0 = timer_irqs(), c0 = read_sysreg(cntvct_el0);
    while (read_sysreg(cntvct_el0) - c0 < freq / 2) { }
    uint64_t dt = ticks() - t0, di = timer_irqs() - i0;
    kprintf("      half a second: %lu ticks, %lu interrupts\n", dt, di);
    check(dt >= 49 && dt <= 51, "timer: 100 Hz clock is within 2 percent");
    check(di >= 25 && di <= 51, "timer: ticks come from repeated interrupts");
    t0 = ticks();
    thread_sleep(10);
    dt = ticks() - t0;
    check(dt >= 10 && dt <= 20, "timer: sleeping 10 ticks wakes on time");
}

static volatile uint64_t spins[2];
static volatile bool stop;
static void spinner(void *arg) { while (!stop) (*(volatile uint64_t *)arg)++; }
static volatile uint64_t bad_regs, reg_rounds;
static void reg_worker(void *arg) {
    uint64_t end = ticks() + 40;
    while (ticks() < end) {
        uint64_t bad = reg_spin((uintptr_t)arg, 200000);
        uint64_t flags = irq_save();
        bad_regs += bad;
        reg_rounds++;
        irq_restore(flags);
    }
}
static void yield_worker(void *arg) {
    for (int i = 0; i < 1000; i++) {
        uint64_t bad = reg_yield((uintptr_t)arg);
        uint64_t flags = irq_save();
        bad_regs += bad;
        reg_rounds++;
        irq_restore(flags);
    }
}
static volatile int order[4], order_n;
static void stepper(void *arg) {
    for (int i = 0; i < 2; i++) { order[order_n++] = (int)(uintptr_t)arg; thread_yield(); }
}
static void quick(void *arg) { (*(volatile uint64_t *)arg)++; }

/* Always yields just before the tick, to stay out of reach of preemption. */
static void greedy(void *arg) {
    uint64_t most = read_sysreg(cntfrq_el0) / TICK_HZ * 8 / 10;
    (void)arg;
    while (!stop) {
        uint64_t start = read_sysreg(cntvct_el0), tick = ticks();
        while (read_sysreg(cntvct_el0) - start < most && ticks() == tick) { }
        if (ticks() == tick) thread_yield();    /* otherwise it was preempted: line up again */
    }
}
static volatile bool woke;
static void late_sleeper(void *arg) { (void)arg; thread_sleep(UINT64_MAX); woke = true; }

static void test_sched(void) {
    size_t before = pmm_free_count();
    stop = false;
    spins[0] = spins[1] = 0;
    int a = thread_create("spin-a", spinner, (void *)&spins[0]);
    int b = thread_create("spin-b", spinner, (void *)&spins[1]);
    thread_sleep(20);
    uint64_t s0 = spins[0], s1 = spins[1];
    struct thread_info ia = {0}, ib = {0};
    sched_info(a, &ia);
    sched_info(b, &ib);
    stop = true;
    thread_join(a);
    thread_join(b);
    check(s0 && s1 && ia.switches >= 3 && ib.switches >= 3, "threads: two that never yield both make progress");

    stop = false;
    a = thread_create("greedy", greedy, NULL);
    b = thread_create("victim", spinner, (void *)&spins[1]);
    thread_sleep(60);
    sched_info(a, &ia);
    sched_info(b, &ib);
    stop = true;
    thread_join(a);
    thread_join(b);
    kprintf("      yielding just before each tick: %lu ms, the other thread: %lu ms\n", ia.cpu_us / 1000, ib.cpu_us / 1000);
    check(ib.cpu_us * 2 > ia.cpu_us, "threads: yielding just before the tick does not starve others");

    /* Interrupted after it starts its call but before it is asleep: it must not sleep. */
    woke = false;
    uint64_t masked = irq_save();
    a = thread_create("late", late_sleeper, NULL);
    thread_interrupt(a);
    irq_restore(masked);
    thread_sleep(5);
    check(woke, "threads: a kill just before a sleep is not lost");
    thread_interrupt(a);                    /* lets the join finish if the check failed */
    thread_join(a);

    bad_regs = reg_rounds = 0;
    a = thread_create("regs-a", reg_worker, (void *)0x1111111100000000UL);
    b = thread_create("regs-b", reg_worker, (void *)0x2222222200000000UL);
    thread_join(a);
    thread_join(b);
    check(reg_rounds > 1 && !bad_regs, "threads: registers survive preemption");

    bad_regs = reg_rounds = 0;
    a = thread_create("yield-a", yield_worker, (void *)0x3333333300000000UL);
    b = thread_create("yield-b", yield_worker, (void *)0x4444444400000000UL);
    thread_join(a);
    thread_join(b);
    check(reg_rounds == 2000 && !bad_regs, "threads: registers survive a voluntary yield");

    /* Interrupts stay masked while both are created, so they start in a known order. */
    order_n = 0;
    uint64_t flags = irq_save();
    a = thread_create("step-a", stepper, (void *)1);
    b = thread_create("step-b", stepper, (void *)2);
    irq_restore(flags);
    thread_join(a);
    thread_join(b);
    int count[3] = {0};
    for (int i = 0; i < order_n && i < 4; i++) count[order[i]]++;
    check(order_n == 4 && count[1] == 2 && count[2] == 2, "threads: yielding threads all finish");

    volatile uint64_t runs = 0;
    bool ok = true;
    for (int i = 0; i < 100 && ok; i++) {
        int id = thread_create("quick", quick, (void *)&runs);
        ok = id > 1;
        if (ok) thread_join(id);
    }
    check(ok && runs == 100, "threads: 100 can be created and joined in turn");

    int ids[MAX_THREADS], n = 0, id, unused = 0;
    struct thread_info slot;
    for (int i = 0; i < MAX_THREADS; i++) unused += !sched_info(i, &slot);
    stop = false;
    while (n < MAX_THREADS && (id = thread_create("fill", spinner, (void *)&spins[0])) >= 0) ids[n++] = id;
    stop = true;
    for (int i = 0; i < n; i++) thread_join(ids[i]);
    check(n == unused && n > 0, "threads: a full thread table is reported, not overrun");
    check(pmm_free_count() == before, "threads: finished threads give back all their memory");
}

static void test_second_cpu(void) {
    /* PSCI CPU_ON at our own entry point: core 1 must park without touching memory. */
    extern char _start[];
    writable_word = 0x5afe;
    uint64_t state = psci_call(0xc4000004u, 1, 0, 0);
    if (state == 0) { check(true, "second CPU: already parked"); return; }
    if (state != 1) { kprintf("SKIP: second CPU: machine has one core\n"); return; }
    uint64_t rc = psci_call(0xc4000003u, 1, V2P((uintptr_t)_start), 0);
    thread_sleep(5);
    check(rc == 0 && psci_call(0xc4000004u, 1, 0, 0) == 0 && writable_word == 0x5afe,
          "second CPU: starts, parks and leaves kernel memory alone");
}

/* ---- processes ---- */
static int run(const char *name, const char *arg) {
    int pid = proc_spawn(name, arg, 0);
    return pid < 0 ? pid : proc_wait((uint64_t)pid, 0);
}
static void settle(void) {                  /* let the reaper collect orphans */
    for (int i = 0; i < 100 && proc_count(); i++) thread_sleep(1);
}
static void test_process_attacks(void) {
    static const char *const attacks[] = {
        "read-kernel", "write-kernel", "jump-kernel", "read-device", "write-code", "write-constant", "run-data",
        "run-stack", "null", "stack-overflow", "privileged-read", "mask-interrupts", "change-tables", "hypervisor-call",
        "undefined", "breakpoint", "floating-point", "read-timer", "wait-instruction", "cache-op", "kernel-stack-pointer",
        "misaligned-jump", "use-after-unmap", "debug-channel",
    };
    size_t before = pmm_free_count();
    int stopped = 0, total = (int)(sizeof attacks / sizeof *attacks);
    for (int i = 0; i < total; i++) {
        int status = run("probe", attacks[i]);
        if (status == STATUS_FAULT) stopped++;
        else kprintf("FAIL: attack '%s' ended with status %d\n", attacks[i], status);
    }
    check(stopped == total, "isolation: every hostile program was stopped, the kernel kept running");
    check(pmm_free_count() == before, "isolation: stopped programs give back all their memory");
}
static void test_process_calls(void) {
    static const struct { const char *arg, *what; } cases[] = {
        {"clean-start", "a new program sees no leftover registers or memory"},
        {"bad-pointers", "bad pointers are refused"},
        {"bad-calls", "unknown calls and bad arguments are refused"},
        {"registers", "registers survive preemption and system calls"},
        {"heap", "memory can be mapped, used and released"},
        {"handles", "handles can be closed, and children inherit them"},
        {"memory-limit", "a program cannot exceed its memory limit"},
        {"children", "start, wait and kill work on children only"},
        {"process-limit", "a full process table is reported"},
        {"accounting", "time, memory and call counts are recorded"},
        {"random-calls", "20,000 random system calls do no harm"},
    };
    size_t before = pmm_free_count();
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        int status = run("probe", cases[i].arg);
        if (status) kprintf("      status %d\n", status);
        check(status == 0, cases[i].what);
    }
    settle();
    check(proc_count() == 0 && pmm_free_count() == before, "calls: nothing is left behind, including orphans");
}
static void test_process_control(void) {
    size_t before = pmm_free_count();
    /* Two copies store different values at the same address and check them for a while. */
    int a = proc_spawn("probe", "isolated-A", 0), b = proc_spawn("probe", "isolated-B", 0);
    int sa = proc_wait((uint64_t)a, 0), sb = proc_wait((uint64_t)b, 0);
    check(a > 0 && b > 0 && !sa && !sb, "processes: two copies cannot see each other's memory");

    a = proc_spawn("spin", "", 0);
    uint64_t t0 = ticks();
    thread_sleep(10);
    bool on_time = ticks() - t0 <= 20;
    proc_kill((uint64_t)a, 0);
    check(a > 0 && on_time && proc_wait((uint64_t)a, 0) == STATUS_KILLED, "processes: an endless loop cannot hog the CPU and can be killed");

    a = proc_spawn("probe", "sleep-forever", 0);
    thread_sleep(3);
    proc_kill((uint64_t)a, 0);
    check(proc_wait((uint64_t)a, 0) == STATUS_KILLED, "processes: a sleeping program can be killed");
    check(run("missing", "") == E_NOENT && proc_wait(999999, 0) == E_CHILD, "processes: unknown names and pids are reported");

    bool ok = true;
    for (int i = 0; i < 200 && ok; i++) ok = run("probe", "exit-7") == 7;
    check(ok && pmm_free_count() == before, "processes: 200 runs in a row leak nothing");

    /* Pids must stay positive and unique when they run out. */
    uint64_t saved = proc_next_pid;
    a = proc_spawn("probe", "sleep-forever", 0);
    proc_next_pid = INT32_MAX;
    b = proc_spawn("probe", "exit-7", 0);
    proc_next_pid = (uint64_t)a;            /* as if every pid below a had been used again */
    int c = proc_spawn("probe", "exit-7", 0);
    ok = a > 0 && b == INT32_MAX && c > 0 && c != a && proc_wait((uint64_t)b, 0) == 7 && proc_wait((uint64_t)c, 0) == 7;
    proc_next_pid = 1UL + INT32_MAX;
    b = proc_spawn("probe", "exit-7", 0);
    ok = ok && b > 0 && proc_wait((uint64_t)b, 0) == 7;
    proc_kill((uint64_t)a, 0);
    ok = ok && proc_wait((uint64_t)a, 0) == STATUS_KILLED;
    proc_next_pid = saved + 10;
    check(ok && pmm_free_count() == before, "processes: pids wrap safely and are never shared");

    /* Fail each allocation of a start-up in turn; every failure must clean up fully. */
    int n = 0, pid = 0;
    ok = true;
    for (; n < 64 && ok; n++) {
        pmm_fail_after = n;
        pid = proc_spawn("probe", "exit-7", 0);
        pmm_fail_after = -1;
        if (pid > 0) break;
        ok = pid == E_NOMEM && pmm_free_count() == before && proc_count() == 0;
    }
    ok = ok && n > 5 && pid > 0 && proc_wait((uint64_t)pid, 0) == 7;
    kprintf("      start-up survived failure of each of its %d allocations\n", n);
    check(ok && pmm_free_count() == before, "processes: running out of memory while starting is handled");
}
__attribute__((noinline)) static uint64_t recurse(volatile uint64_t *prev) {
    volatile uint64_t block[32];
    block[0] = *prev + 1;
    if (block[0] == ~0UL) return 0;         /* never true in practice; the stack ends first */
    return recurse(block) + block[0];
}
void crash_overflow(void) {
    volatile uint64_t zero = 0;
    kprintf("%lu\n", recurse(&zero));
}

void selftest_app(void);                    /* selftest_app.c */
void selftest_block(void (*check)(bool ok, const char *name));     /* selftest_block.c */
int selftest_run(void) {
    passed = failed = 0;
    selftest_block(check);
    test_pmm();
    test_vmm();
    test_user_mapping();
    test_timer();
    test_sched();
    test_second_cpu();
    test_process_attacks();
    test_process_calls();
    test_process_control();
    selftest_ipc();
    selftest_perm(check);
    perm_audit_pause(true);                 /* it would change the free space that is counted here */
    test_storage(check);
    perm_audit_pause(false);
    selftest_gfx(check);
    selftest_app();
    selftest_net(check);
#ifdef INJECT_TEST_FAILURE
    check(false, "injected failure (proves the runner notices)");
#endif
    kprintf("SELFTEST: %d passed, %d failed\n", passed, failed);
    return failed;
}
