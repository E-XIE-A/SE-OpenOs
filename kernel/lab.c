/* Work for the virtual laboratory (lab/README.md), started only by a boot argument:
 *   test=lab-measure          times and memory use, then every self-test
 *   test=lab-stress-SEED-N    N random actions; everything is counted again every EPOCH of them
 *   test=lab-shortage-SEED-N  the same with memory failing most of the time
 *   test=lab-save-SEED-N      checks the files saved before, then saves N more
 * The runner looks for "LAB-" lines. Nothing here runs in a normal start. */
#include "blk.h"
#include "file.h"
#include "fs.h"

#define EPOCH 40
static int failures;
static uint64_t rng;
static uint64_t next(void) {                /* splitmix64 */
    uint64_t z = (rng += 0x9e3779b97f4a7c15UL);
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9UL;
    z = (z ^ z >> 27) * 0x94d049bb133111ebUL;
    return z ^ z >> 31;
}
static uint64_t below(uint64_t n) { return next() % n; }
static void expect(bool ok, const char *what, long value) {
    if (ok) return;
    failures++;
    kprintf("LAB-FAIL: %s (%ld)\n", what, value);
}
static void build(char *arg, const char *word, uint64_t a, uint64_t b) {    /* "word a b" */
    while (*word) *arg++ = *word++;
    for (int k = 0; k < 2; k++) {
        char digits[20];
        int n = 0;
        uint64_t v = k ? b : a;
        *arg++ = ' ';
        do digits[n++] = (char)('0' + v % 10); while (v /= 10);
        while (n) *arg++ = digits[--n];
    }
    *arg = '\0';
}
static int run(const char *name, const char *arg) {
    int pid = proc_spawn(name, arg, 0);
    return pid < 0 ? pid : proc_wait((uint64_t)pid, 0);
}
static int thread_count(void) {
    struct thread_info t;
    int n = 0;
    for (int i = 0; i < MAX_THREADS; i++) n += sched_info(i, &t);
    return n;
}

/* ---- measuring ---- */
static uint64_t now_us(void) { return read_sysreg(cntvct_el0) * 1000 / (read_sysreg(cntfrq_el0) / 1000); }
static void took(const char *what, uint64_t since) { kprintf("LAB-TIME: %s %lu\n", what, now_us() - since); }
static void yielder(void *arg) { (void)arg; for (int i = 0; i < 5000; i++) thread_yield(); }
static void measure(void) {
    uint64_t t = now_us();
    kprintf("LAB-TIME: boot %lu\n", t);
    kprintf("LAB-SIZE: pages_total %lu\nLAB-SIZE: pages_used %lu\n", pmm_total(), pmm_total() - pmm_free_count());
    kprintf("LAB-SIZE: kernel_kib %lu\n", (uint64_t)(__kernel_end - __kernel_start) / 1024);
    for (int i = 0; i < 20000; i++) pmm_free(pmm_alloc());
    took("20000 pages", t);
    t = now_us();
    int a = thread_create("yield-a", yielder, NULL), b = thread_create("yield-b", yielder, NULL);
    thread_join(a);
    thread_join(b);
    took("10000 switches", t);
    t = now_us();
    for (int i = 0; i < 100; i++) expect(run("lab_work", "exit") == 0, "a program that only exits", i);
    took("100 programs", t);
    t = now_us();
    expect(run("lab_work", "calls 200000") == 0, "system calls", 0);
    took("200000 calls", t);
    t = now_us();
    for (int i = 0; i < 20; i++) {
        char arg[ARG_MAX];
        build(arg, "stream", (uint64_t)i, 0);
        expect(run("lab_work", arg) == 0, "a pipe", i);
    }
    took("20 pipes", t);
    t = now_us();
    expect(selftest_run() == 0, "self-tests", 0);
    took("selftest", t);
}

/* ---- stress ---- */
static struct job { int pid; bool killed, shell, endless; } jobs[MAX_PROCS];
static struct { unsigned long started, clean, lacked, killed, refused, short_starts, epochs; } count;
static bool shortage, scarce_now;

static struct job *free_job(void) {
    for (int i = 0; i < MAX_PROCS; i++) if (!jobs[i].pid) return &jobs[i];
    return NULL;
}
static void collect(struct job *j) {
    int status = proc_wait((uint64_t)j->pid, 0);
    if (status == 0) count.clean++;
    else if (status == 100) count.lacked++;                         /* lab_work's SHORT */
    else if (status == STATUS_KILLED) { count.killed++; expect(j->killed, "a program was killed, but not by us", j->pid); }
    else if (j->shell && status > 0 && status < STATUS_FAULT) count.lacked++;   /* no room for one of its programs */
    else expect(false, "a program broke a promise: status", status);
    j->pid = 0;
}
static void kill(struct job *j) { j->killed = true; proc_kill((uint64_t)j->pid, 0); }
static bool ends(struct job *j, int limit) {
    for (int i = 0; i < limit && !proc_finished((uint64_t)j->pid); i++) thread_sleep(1);
    return proc_finished((uint64_t)j->pid);
}
static struct job *start(const char *name, const char *arg) {
    struct job *j = free_job();
    int pid = j ? proc_spawn(name, arg, 0) : E_AGAIN;
    if (pid > 0) { *j = (struct job){ pid, false, streq(name, "sh"), streq(name, "probe") }; count.started++; return j; }
    count.refused++;
    expect(pid == E_AGAIN || (pid == E_NOMEM && scarce_now), "a program could not be started: error", pid);
    return NULL;
}
static void start_mix(void) {
    char arg[ARG_MAX];
    build(arg, "mix", next() >> 32, 3 + below(12));
    start("lab_work", arg);
}
/* Take all memory but a few pages, let the others struggle, and give it back. */
static void fill_memory(void) {
    uint64_t list = 0, page, leave = below(60);
    scarce_now = true;
    while (pmm_free_count() > leave && (page = pmm_alloc())) { *(uint64_t *)P2V(page) = list; list = page; }
    for (uint64_t i = below(4); i; i--) start_mix();
    thread_sleep(below(8));
    while (list) {
        page = list;
        list = *(uint64_t *)P2V(page);
        if (pmm_free(page) != PMM_OK) { expect(false, "a page was given to two owners", (long)page); break; }
    }
    scarce_now = false;
}
static void fail_memory(void) {             /* the allocation after a few more fails, and all after it */
    scarce_now = true;
    pmm_fail_after = (int64_t)below(50);
    for (uint64_t i = 1 + below(4); i; i--) start_mix();
    thread_sleep(below(6));
    count.short_starts += pmm_fail_after == 0;
    pmm_fail_after = -1;
    scarce_now = false;
}
static void fill_table(void) {
    while (start("lab_work", "nap 100000")) { }
    expect(proc_count() == MAX_PROCS, "processes in a full table", proc_count());
    thread_sleep(below(3));
    for (int i = 0; i < MAX_PROCS; i++) if (jobs[i].pid) kill(&jobs[i]);
    for (int i = 0; i < MAX_PROCS; i++) if (jobs[i].pid) {
        if (ends(&jobs[i], 3000)) collect(&jobs[i]); else { expect(false, "a killed program never ended", jobs[i].pid); jobs[i].pid = 0; }
    }
}
static void ctrl_keys(void) {               /* a job in front, stopped with the keyboard */
    struct job *j = start("sh", "cat | cat | upper");
    if (!j) return;
    proc_foreground((uint64_t)j->pid);
    thread_sleep(below(6));
    j->killed = true;
    /* Ctrl+C before the shell has started its programs only gives it an empty line, so its
     * programs may start after that. Ctrl+\ must then stop the shell and everything below it. */
    input_push(3);
    if (!ends(j, 20)) { proc_foreground((uint64_t)j->pid); input_push(28); }
    proc_foreground(0);
    if (ends(j, 3000)) collect(j); else expect(false, "Ctrl+\\ did not stop a pipeline", j->pid);
}
static void act(void) {
    struct job *j = &jobs[below(MAX_PROCS)];
    uint64_t what = below(100);
    if (shortage && what < 60) { if (what < 40) fail_memory(); else fill_memory(); }
    else if (what < 35) start_mix();
    else if (what < 43) { if (j->pid) kill(j); }
    else if (what < 65) { if (j->pid && proc_finished((uint64_t)j->pid)) collect(j); }
    else if (what < 75) thread_sleep(below(12));
    else if (what < 82) fail_memory();
    else if (what < 88) fill_memory();
    else if (what < 91) fill_table();
    else if (what < 95) ctrl_keys();
    else if (what < 98) start("sh", "echo one two three | cat | upper | wc");
    else start("probe", "sleep-forever");
}

struct books { size_t pages; int threads; uint64_t blocks, inodes; };
static struct books read_books(void) {
    struct fs_usage u;
    storage_lock(true);
    fs_usage(&u);
    storage_unlock();
    return (struct books){ pmm_free_count(), thread_count(), u.free_blocks, u.free_inodes };
}
static bool lab_folder(bool make) {
    storage_lock(true);
    int rc = make ? fs_mkdir("/lab") : fs_remove("/lab");
    storage_unlock();
    return rc == 0;
}
/* Stop everything and count what is left. */
static void close_epoch(const struct books *before, bool disk) {
    for (int i = 0; i < MAX_PROCS; i++) {
        if (!jobs[i].pid) continue;
        if (jobs[i].endless || !below(5)) kill(&jobs[i]);
        if (ends(&jobs[i], 6000)) collect(&jobs[i]);
        else { expect(false, "a program never ended", jobs[i].pid); jobs[i].pid = 0; }
    }
    for (int i = 0; i < 1000 && proc_count(); i++) thread_sleep(1);     /* orphans finish by themselves */
    expect(proc_count() == 0, "processes left over", proc_count());
    expect(files_open() == 0, "files left open", files_open());
    if (disk) {
        int status = run("lab_work", "sweep");
        expect(status == 0, "a file is not what was written: status", status);
        expect(lab_folder(false), "the folder of the test files could not be removed", 0);
        lab_folder(true);
        lab_folder(false);
    }
    struct books after = read_books();
    expect(after.pages == before->pages, "memory pages lost", (long)(before->pages - after.pages));
    expect(after.threads == before->threads, "threads left over", after.threads - before->threads);
    expect(after.blocks == before->blocks, "disk blocks lost", (long)(before->blocks - after.blocks));
    expect(after.inodes == before->inodes, "file slots lost", (long)(before->inodes - after.inodes));
    if (disk) expect(lab_folder(true), "the folder of the test files could not be made", 0);
    count.epochs++;
}
static void stress(uint64_t seed, uint64_t steps) {
    bool disk = storage_ready() && !blk_read_only();
    rng = seed;
    if (disk) { expect(run("lab_work", "sweep") >= 0, "sweep", 0); lab_folder(false); lab_folder(true); lab_folder(false); }
    struct books before = read_books();
    if (disk) expect(lab_folder(true), "the folder of the test files could not be made", 0);
    for (uint64_t i = 1; i <= steps && !failures; i++) {
        act();
        if (i % EPOCH && i != steps) continue;
        close_epoch(&before, disk);
        kprintf("LAB-EPOCH: step %lu of %lu, %lu pages free, %lu ticks\n", i, steps, pmm_free_count(), ticks());
    }
    if (disk && !failures) {                /* leave files behind for the host to check */
        for (int i = 0; i < 4; i++) start_mix();
        for (int i = 0; i < MAX_PROCS; i++) if (jobs[i].pid) collect(&jobs[i]);
        expect(run("lab_work", "keep") == 0, "a file is not what was written", 0);
        expect(storage_sync() == 0, "the last sync", 0);
    }
    kprintf("LAB-COUNT: started %lu, clean %lu, short %lu, killed %lu, refused %lu, shortages %lu, epochs %lu\n",
            count.started, count.clean, count.lacked, count.killed, count.refused, count.short_starts, count.epochs);
}

static bool word(const char **s, const char *w) {
    const char *p = *s;
    while (*w) if (*p++ != *w++) return false;
    *s = p;
    return true;
}
static bool numbers(const char *s, uint64_t *a, uint64_t *b) {      /* "A-B" */
    uint64_t *to[] = {a, b};
    for (int i = 0; i < 2; i++) {
        if (*s < '0' || *s > '9') return false;
        for (*to[i] = 0; *s >= '0' && *s <= '9'; s++) {
            if (*to[i] > 100000000000UL) return false;
            *to[i] = *to[i] * 10 + (uint64_t)(*s - '0');
        }
        if (!i && *s++ != '-') return false;
    }
    return !*s;
}
bool lab_boot_test(const char *mode) {
    uint64_t a = 0, b = 0;
    const char *s = mode;
    if (!word(&s, "test=lab-")) return false;
    if (streq(s, "measure")) measure();
    else if (word(&s, "stress-") && numbers(s, &a, &b)) stress(a, b);
    else if (word(&s, "shortage-") && numbers(s, &a, &b)) { shortage = true; stress(a, b); }
    else if (word(&s, "save-") && numbers(s, &a, &b)) {
        char arg[ARG_MAX];
        build(arg, "save", a, b);
        int status = run("lab_work", arg);
        expect(status == 0 || status == 100, "saved files: status", status);
        expect(files_open() == 0 && proc_count() == 0, "files or programs left over", files_open());
        kprintf("LAB-SAVE: status %d\n", status);
        storage_sync();
    } else return false;
    kprintf("LAB-RESULT: %s\n", failures ? "FAIL" : "PASS");
    return true;
}
