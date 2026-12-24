/* Kernel test program. The argument picks one attack or check.
 * Attacks must never return; checks return 0, or a number naming the step that failed. */
#include "openos.h"
#define KERNEL 0xfffffff040200000UL
#define STEP(n, ok) do { if (!(ok)) return n; } while (0)
extern uint64_t reg_check(uint64_t seed, uint64_t loops);
extern char _start[];
static const uint64_t constant = 7;
static volatile uint64_t data = 1, bss[600];

__attribute__((noinline)) static uint64_t deep(volatile uint64_t *p) {
    volatile uint64_t block[64];
    block[0] = *p + 1;
    if (block[0] == ~0UL) return 0;
    return deep(block) + block[0];
}
static int attack(const char *a) {
    volatile uint64_t local = 0xd65f03c0;                       /* "ret" */
    if (same(a, "read-kernel")) return (int)*(volatile uint64_t *)KERNEL;
    if (same(a, "write-kernel")) *(volatile uint64_t *)(KERNEL + 0x40000) = 0;
    if (same(a, "jump-kernel")) ((void (*)(void))KERNEL)();
    if (same(a, "read-device")) return (int)*(volatile uint32_t *)0x09000000UL;
    if (same(a, "write-code")) *(volatile uint32_t *)(uintptr_t)_start = 0;
    if (same(a, "write-constant")) *(volatile uint64_t *)(uintptr_t)&constant = 0;
    if (same(a, "run-data")) { data = 0xd65f03c0; ((void (*)(void))(uintptr_t)&data)(); }
    if (same(a, "run-stack")) ((void (*)(void))(uintptr_t)&local)();
    if (same(a, "null")) *(volatile uint64_t *)8 = 1;
    if (same(a, "stack-overflow")) {                            /* say where the guard page is: the fault must be there */
        static char text[] = "guard page at 0x???????0000\n";
        uint64_t guard = ((uintptr_t)a & ~(USER_PAGE - 1)) - 4 * USER_PAGE;
        for (int i = 0; i < 7; i++) text[16 + i] = "0123456789abcdef"[guard >> (40 - 4 * i) & 15];
        print(text);
        return (int)deep(&local);
    }
    uint64_t v = 0;
    if (same(a, "privileged-read")) __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
    if (same(a, "mask-interrupts")) __asm__ volatile("msr daifset, #2");
    if (same(a, "change-tables")) __asm__ volatile("msr ttbr0_el1, xzr");
    if (same(a, "hypervisor-call")) __asm__ volatile("mov x0, #8\n movk x0, #0x8400, lsl #16\n hvc #0" ::: "x0");
    if (same(a, "undefined")) __asm__ volatile("udf #0");
    if (same(a, "breakpoint")) __asm__ volatile("brk #0");
    if (same(a, "floating-point")) __asm__ volatile(".inst 0x1e602000");    /* fcmp d0, d0 */
    if (same(a, "read-timer")) __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    if (same(a, "wait-instruction")) __asm__ volatile("wfi");
    if (same(a, "cache-op")) __asm__ volatile("dc civac, %0" :: "r"(&local));
    /* Aim the stack at the kernel, make a system call (which must still work), then push. */
    if (same(a, "kernel-stack-pointer")) __asm__ volatile("mov sp, %0\n mov x8, #2\n svc #0\n cbz x0, 1f\n str x0, [sp]\n1:" :: "r"(KERNEL + 0x40000) : "x0", "x8");
    if (same(a, "debug-channel")) __asm__ volatile("mrs %0, mdccsr_el0" : "=r"(v));
    if (same(a, "misaligned-jump")) __asm__ volatile("br %0" :: "r"((uintptr_t)_start + 2));
    if (same(a, "use-after-unmap")) {
        int64_t p = sys_map(1);
        *(volatile uint64_t *)p = 1;
        sys_unmap(p, 1);
        return (int)*(volatile uint64_t *)p;
    }
    return -1;                                                  /* not an attack */
}

static int bad_pointers(void) {
    char ok[] = "";
    int64_t page = sys_map(1), edge = page + (int64_t)USER_PAGE - 4;
    STEP(1, page > 0);
    STEP(2, sys_write((void *)KERNEL, 8) == E_FAULT);
    STEP(3, sys_write(NULL, 1) == E_FAULT);
    STEP(4, sys_write((void *)~0UL, 8) == E_FAULT);
    STEP(5, sys_write((void *)0x1000000000UL, 8) == E_FAULT);   /* one past the user half */
    STEP(6, sys_write((void *)(uintptr_t)edge, 8) == E_FAULT);  /* runs off the end of a page */
    STEP(7, sys_info((void *)KERNEL) == E_FAULT);
    STEP(8, sys_info((void *)(uintptr_t)&constant) == E_FAULT); /* read-only target */
    STEP(9, sys_info((void *)(uintptr_t)_start) == E_FAULT);
    STEP(10, sys_info((void *)(uintptr_t)edge) == E_FAULT);
    STEP(11, sys_spawn((void *)KERNEL, ok) == E_FAULT);
    STEP(12, sys_spawn("hello", (void *)KERNEL) == E_FAULT);
    for (int i = 0; i < 4; i++) ((char *)(uintptr_t)edge)[i] = 'x';
    STEP(13, sys_spawn((void *)(uintptr_t)edge, ok) == E_FAULT);    /* no end before the page ends */
    STEP(14, constant == 7);
    return 0;
}
static int bad_calls(void) {
    static char longname[ARG_MAX + 1];      /* one more than fits, for names and arguments */
    for (int i = 0; i < ARG_MAX; i++) longname[i] = 'a';
    STEP(1, syscall(SYS_COUNT, 0, 0) == E_NOSYS);
    STEP(2, syscall(~0UL, 0, 0) == E_NOSYS);
    STEP(3, sys_map(0) == E_INVAL && sys_map(~0UL) == E_NOMEM && sys_map(1UL << 50) == E_NOMEM);
    STEP(4, sys_unmap(0, 1) == E_INVAL && sys_unmap((int64_t)KERNEL, 1) == E_INVAL);
    STEP(5, sys_unmap((int64_t)(uintptr_t)_start & ~0x3fffL, 1) == E_INVAL);
    int64_t p = sys_map(2);
    STEP(6, sys_unmap(p + 1, 1) == E_INVAL && sys_unmap(p, 0) == E_INVAL && sys_unmap(p, ~0UL) == E_INVAL && sys_unmap(p, 100) == E_INVAL);
    STEP(7, sys_spawn("nothing", "") == E_NOENT && sys_spawn(longname, "") == E_INVAL && sys_spawn("hello", longname) == E_INVAL);
    STEP(8, sys_write("", 0) == 0);
    STEP(9, sys_wait(sys_getpid()) == E_CHILD && sys_kill(sys_getpid()) == E_CHILD);
    return 0;
}
static int heap(void) {
    int64_t p = sys_map(8);
    STEP(1, p > 0);
    volatile uint64_t *w = (volatile uint64_t *)p;
    size_t words = 8 * USER_PAGE / 8;
    for (size_t i = 0; i < words; i++) { STEP(2, w[i] == 0); w[i] = i ^ 0x5555; }
    for (size_t i = 0; i < words; i++) STEP(3, w[i] == (i ^ 0x5555));
    STEP(4, sys_unmap(p, 8) == 0);
    int64_t q = sys_map(8);                                     /* likely the same physical pages */
    STEP(5, q > 0);
    for (size_t i = 0; i < words; i++) STEP(6, ((volatile uint64_t *)q)[i] == 0);
    /* Releasing memory must also release its addresses and page tables. */
    struct proc_info before, after;
    sys_info(&before);
    for (int i = 0; i < 20; i++) STEP(7, sys_map(256) == E_NOMEM);
    for (int i = 0; i < 3000; i++) { p = sys_map(1); STEP(8, p > 0 && sys_unmap(p, 1) == 0); }
    sys_info(&after);
    STEP(9, after.pages == before.pages);
    /* A block unmapped in two halves still leaves a gap before the next block. */
    p = sys_map(2);
    STEP(10, sys_unmap(p + (int64_t)USER_PAGE, 1) == 0 && sys_map(1) > p + (int64_t)USER_PAGE);
    STEP(11, *(volatile uint64_t *)p == 0);
    return 0;
}
static int handles(void) {
    char c;
    STEP(1, sys_close(0) == 0 && sys_read(0, &c, 1) == E_BADH && sys_read(8, &c, 1) == E_BADH && sys_hwrite(-1, "x", 1) == E_BADH);
    STEP(2, sys_close(8) == E_BADH && sys_close(-1) == E_BADH && sys_close(7) == E_BADH);
    STEP(3, sys_wait(sys_spawn("probe", "output-closed")) == 1);    /* open in a normal child */
    STEP(4, sys_close(1) == 0 && sys_write("x", 1) == E_BADH && sys_close(1) == E_BADH);
    STEP(5, sys_wait(sys_spawn("probe", "output-closed")) == 0);    /* a closed handle stays closed in a child */
    return 0;
}
static int memory_limit(void) {
    struct proc_info a, b;
    sys_info(&a);
    STEP(1, sys_map(a.limit_pages) == E_NOMEM);
    sys_info(&b);
    STEP(2, b.pages <= a.pages + 1);                            /* a failed map gives its pages back */
    int64_t got = 0;
    while (sys_map(1) > 0) got++;
    sys_info(&b);
    STEP(3, got > 200 && b.pages <= b.limit_pages && b.peak_pages <= b.limit_pages && b.pages >= b.limit_pages - 2);
    return 0;
}
static int children(void) {
    int64_t a = sys_spawn("probe", "exit-7"), b = sys_spawn("spin", "");
    STEP(1, a > 0 && b > a);
    STEP(2, sys_wait(a) == 7 && sys_wait(a) == E_CHILD);        /* a status is collected once */
    int64_t p = sys_spawn("probe", "exit-if-stranger");         /* a child may not touch b, its living sibling */
    STEP(3, sys_wait(p) == 0);
    STEP(4, sys_kill(b) == 0 && sys_wait(b) == STATUS_KILLED);
    int64_t c = sys_spawn("probe", "null");
    STEP(5, sys_wait(c) == STATUS_FAULT);
    STEP(6, sys_spawn("probe", "orphan-maker") > 0);            /* left running on purpose */
    return 0;
}
static int process_limit(void) {
    int64_t pid[64], n = 0, rc;
    while (n < 64 && (rc = sys_spawn("probe", "sleep-forever")) > 0) pid[n++] = rc;
    STEP(1, n >= 8 && n < 64 && rc == E_AGAIN);
    for (int64_t i = 0; i < n; i++) STEP(2, sys_kill(pid[i]) == 0);
    for (int64_t i = 0; i < n; i++) STEP(3, sys_wait(pid[i]) == STATUS_KILLED);
    return 0;
}
static int accounting(void) {
    struct proc_info a, b, c;
    sys_info(&a);
    STEP(1, a.pid == (uint64_t)sys_getpid() && a.parent == 0);
    int64_t end = sys_ticks() + 10;
    while (sys_ticks() < end) { }
    sys_info(&b);
    STEP(2, b.cpu_us - a.cpu_us > 20000 && b.syscalls > a.syscalls + 10);
    sys_sleep(20);
    sys_info(&c);
    STEP(3, c.cpu_us - b.cpu_us < 50000 && c.switches > b.switches); /* sleeping is not charged */
    int64_t p = sys_map(4);
    sys_info(&a);
    STEP(4, a.pages >= c.pages + 4 && a.pages <= c.pages + 5);
    sys_unmap(p, 4);
    sys_info(&b);
    STEP(5, b.pages == a.pages - 4 && b.peak_pages == a.pages);
    return 0;
}
static int random_calls(void) {
    uint64_t r = 88172645463325252UL;
    int64_t page = sys_map(1);
    static const uint64_t values[] = {0, 1, 2, 16383, 16384, KERNEL, ~0UL, 1UL << 63, 0x400000, 0x400000000UL, 0xff0000000UL, 256, 257};
    for (int i = 0; i < 20000; i++) {
        uint64_t arg[2];
        for (int k = 0; k < 2; k++) {
            r ^= r << 13; r ^= r >> 7; r ^= r << 17;
            arg[k] = r % 3 == 0 ? r : r % 3 == 1 ? values[(r >> 8) % 13] : (uint64_t)page + (r >> 8) % 20000;
        }
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        uint64_t nr = 1 + r % (SYS_COUNT + 2);
        if (nr == SYS_READ || nr == SYS_CLOSE) arg[0] |= 8;     /* keep our own output open */
        if (nr == SYS_NET_ACCEPT || nr == SYS_NET_RECEIVE) arg[0] |= 8;     /* these wait for ever if the handle is right */
        /* Skip long sleeps, console noise, and writes that could land on our own variables. */
        if (nr == SYS_SLEEP || nr == SYS_WRITE) continue;
        if (nr == SYS_PERM_DROP) arg[0] |= 256;                  /* refused: keep our permissions for the calls that follow */
        if (nr == SYS_INFO) arg[0] |= 1UL << 62;
        if (nr == SYS_UNMAP && arg[0] == (uint64_t)page) continue;
        syscall(nr, arg[0], arg[1]);
    }
    return sys_getpid() > 0 ? 0 : 1;
}

int main(const char *arg, uint64_t leftovers) {
    int rc = attack(arg);
    if (rc != -1) return 99;
    if (same(arg, "exit-7")) return 7;
    if (same(arg, "clean-start")) {
        for (int i = 0; i < 600; i++) if (bss[i]) return 1;
        for (const char *p = arg - 8192; p < arg - 4096; p++) if (*p) return 2;
        return leftovers ? 3 : 0;
    }
    if (same(arg, "bad-pointers")) return bad_pointers();
    if (same(arg, "bad-calls")) return bad_calls();
    if (same(arg, "registers")) {
        for (uint64_t i = 1; i <= 40; i++) if (reg_check(i << 32, 300000)) return 1;
        return 0;
    }
    if (same(arg, "heap")) return heap();
    if (same(arg, "handles")) return handles();
    if (same(arg, "output-closed")) return sys_write("", 0) == E_BADH ? 0 : 1;
    if (same(arg, "escape")) { print("escape:\x1b[31m\x9b\n"); return 0; }
    if (same(arg, "memory-limit")) return memory_limit();
    if (same(arg, "children")) return children();
    if (same(arg, "process-limit")) return process_limit();
    if (same(arg, "accounting")) return accounting();
    if (same(arg, "random-calls")) return random_calls();
    if (same(arg, "sleep-forever")) for (;;) sys_sleep(~0UL);
    if (same(arg, "exit-if-stranger")) {
        for (int64_t pid = 1; pid < sys_getpid(); pid++)
            if (sys_kill(pid) != E_CHILD || sys_wait(pid) != E_CHILD) return 1;
        return 0;
    }
    if (same(arg, "orphan-maker")) { sys_spawn("probe", "nap"); return 0; }
    if (same(arg, "nap")) { sys_sleep(5); return 0; }
    if (same(arg, "isolated-A") || same(arg, "isolated-B")) {
        uint64_t mine = (uint64_t)arg[9];
        data = mine;
        __asm__ volatile("msr tpidr_el0, %0" :: "r"(mine));
        for (int64_t end = sys_ticks() + 30; sys_ticks() < end;) {
            for (int i = 0; i < 100000; i++) if (data != mine) return 1;
            uint64_t t;
            __asm__ volatile("mrs %0, tpidr_el0" : "=r"(t));
            if (t != mine) return 2;
        }
        return 0;
    }
    print("Unknown probe.\n");
    return 98;
}
