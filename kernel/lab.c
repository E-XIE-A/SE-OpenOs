/* Work for the virtual laboratory (documentation/VIRTUAL-LAB.md), started only by a boot argument:
 *   test=lab-measure          times and memory use, then every self-test
 *   test=lab-stress-SEED-N    N random actions; everything is counted again every EPOCH of them
 *   test=lab-shortage-SEED-N  the same with memory failing most of the time
 *   test=lab-windows-SEED-N   the same with a user who opens, moves and closes windows
 *   test=lab-wild-SEED-N      a user who may also rename, delete and stop things
 *   test=lab-desk-SEED-N      N seconds of load while the host is the user, with a real keyboard and pointer
 *   test=lab-net-SEED-N-PORT  the network works too, with a partner on that port of the host (lab/net.py)
 *   test=lab-badnet-SEED-N-PORT  the same, but the network loses and damages packets, so connections may break
 *   test=lab-serve-SEED-N-PORT  N seconds of load while others call our programs; only connections to the outside may break
 *   test=lab-rights-SEED-N    N random actions, most of them programs that try what they may and what they may not
 *   test=lab-programs-SEED-N  every program file in /bad, N ticks each at most. Names say what must happen: see programs()
 *   test=lab-save-SEED-N      checks the files saved before, then saves N more
 * The runner looks for "LAB-" lines. Nothing here runs in a normal start.
 *
 * To add something: one line in actions[] for a new kind of load, one line in books[] for a new thing
 * that must come back to where it started. */
#include "lab.h"
#include "net.h"
#include "perm.h"
#include "user/lab_paths.h"

#define EPOCH 40
static int failures;
static uint64_t rng;
static uint64_t next(void) {                /* splitmix64 */
    uint64_t z = (rng += 0x9e3779b97f4a7c15UL);
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9UL;
    z = (z ^ z >> 27) * 0x94d049bb133111ebUL;
    return z ^ z >> 31;
}
uint64_t lab_below(uint64_t n) { return next() % n; }
#define below lab_below
void lab_expect(bool ok, const char *what, long value) {
    if (ok) return;
    if (failures++ < 10) kprintf("LAB-FAIL: %s (%ld)\n", what, value);
    if (failures == 1) lab_user_trace();
}
#define expect lab_expect
static char *add(char *arg, uint64_t v) {    /* " v" */
    char digits[20];
    int n = 0;
    *arg++ = ' ';
    do digits[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) *arg++ = digits[--n];
    *arg = '\0';
    return arg;
}
static char *build(char *arg, const char *word, uint64_t a, uint64_t b) {   /* "word a b" */
    while (*word) *arg++ = *word++;
    return add(add(arg, a), b);
}
static int run(const char *name, const char *arg) {
    int pid = proc_spawn(name, arg, 0);
    return pid < 0 ? pid : proc_wait((uint64_t)pid, 0);
}

/* ---- measuring ---- */
static uint64_t now_us(void) { return read_sysreg(cntvct_el0) * 1000 / (read_sysreg(cntfrq_el0) / 1000); }
static void took(const char *what, uint64_t since) { kprintf("LAB-TIME: %s %lu\n", what, now_us() - since); }
static void yielder(void *arg) { (void)arg; for (int i = 0; i < 5000; i++) thread_yield(); }
static void measure_desktop(void) {         /* a machine with everything: how long until something is on the screen */
    uint64_t t = now_us();
    for (int i = 0; i < 20; i++) expect(run("/bin/uptime", "") == 0, "a program from the disk", i);
    took("20 programs from the disk", t);
    t = now_us();
    for (int i = 0; i < 20; i++) {
        app_lock();
        app_damage((struct rect){ 0, 0, SCREEN_W, SCREEN_H });
        app_present();
        app_unlock();
    }
    took("20 pictures", t);
    t = now_us();
    for (int i = 0; i < 5; i++) {
        int pid = proc_spawn("files", "/bin", 0);
        for (int wait = 0; wait < 1000 && app_open_count < 2; wait++) thread_yield();
        expect(app_open_count == 2, "a window opens", i);
        proc_kill((uint64_t)pid, 0);
        proc_wait((uint64_t)pid, 0);
    }
    took("5 windows", t);
}
static void measure(void) {
    uint64_t t = now_us();
    kprintf("LAB-TIME: boot %lu\n", t);
    kprintf("LAB-SIZE: pages_total %lu\nLAB-SIZE: pages_used %lu\n", pmm_total(), pmm_total() - pmm_free_count());
    if (screen_active() && storage_ready()) { measure_desktop(); return; }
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

/* ---- programs that we have started ---- */
enum mode { STRESS, SHORTAGE, WINDOWS, WILD, DESK, NET, BADNET, SERVE, RIGHTS, MODES };
static enum mode mode;
static bool lossy;                          /* 127.0.0.1 loses packets in this epoch */
static uint64_t partner;                    /* port of lab/net.py on the host, 0 = there is none */
static bool disk;                           /* there is one that can be written; it may still fail later */
enum { WORK = 1, ANY = 2, FAULTS = 4, ENDLESS = 8, BROKEN = 16, OUTSIDE = 32, UNSIGNED = 64 };
static struct job { int pid; unsigned kind; bool killed, rough; } jobs[MAX_PROCS];
static struct { unsigned long started, clean, lacked, killed, refused, short_starts, from_disk, epochs; } count;
static bool scarce_now;                     /* memory is short on purpose */

static struct job *free_job(void) {
    for (int i = 0; i < MAX_PROCS; i++) if (!jobs[i].pid) return &jobs[i];
    return NULL;
}
static bool somebody_there(void) { return mode == WINDOWS || mode == WILD || mode == DESK; }
static bool anything_goes(void) { return mode == WILD || mode == DESK; }    /* the user may have deleted or stopped it */
/* What a program may end with. lab_work.c: 100 = no room, 102 = the disk went off, 103 = a file of ours has gone, 30 to 49 = it is not
 * what it was. lab_rights.c: 200 to 243 = the kernel allowed too much or too little. lab_net.c: 104 = a connection broke. On a good network, and inside this machine, that never happens by itself. */
static bool fine(const struct job *j, int status) {
    if (status == 0) { count.clean++; return true; }
    if (status == STATUS_KILLED) { count.killed++; return j->killed || anything_goes(); }
    if (status == STATUS_FAULT) return j->kind & (FAULTS | BROKEN);
    count.lacked++;
    if ((j->kind & (ANY | BROKEN)) || (status == 100 && j->kind & WORK)) return true;
    if (status == 104 && j->kind & WORK) return j->rough || anything_goes() || (j->kind & OUTSIDE ? mode != NET : lossy);
    if (disk && !storage_ready()) return true;      /* the disk stopped working while it ran */
    if (j->kind & WORK) return anything_goes() && (status == 103 || (status >= 30 && status < 50));
    return j->rough || anything_goes();
}
static void collect(struct job *j) {
    int status = proc_wait((uint64_t)j->pid, 0);
    bool ok = fine(j, status);
    if (!ok) kprintf("      pid %d, status %d\n", j->pid, status);
    expect(ok, status == STATUS_KILLED ? "a program was killed, but not by us" : "a program broke a promise: status", status);
    j->pid = 0;
}
static void kill(struct job *j) { j->killed = true; proc_kill((uint64_t)j->pid, 0); }
static bool ends(struct job *j, int limit) {
    for (int i = 1; i <= limit && !proc_finished((uint64_t)j->pid); i++) {
        thread_sleep(1);
        if (i % 2000 == 0) kprintf("LAB-WAIT: pid %d still runs\n", j->pid);       /* silence means that the machine hangs */
    }
    return proc_finished((uint64_t)j->pid);
}
static void finish(struct job *j, const char *what) {
    if (ends(j, mode == BADNET || mode == SERVE ? 40000 : 6000)) { collect(j); return; }        /* on a dead network every call takes 20 seconds */
    expect(false, what, j->pid);
    j->pid = 0;
}
static struct job *start_limited(const char *name, const char *arg, unsigned kind, const struct perm_set *limit) {
    struct job *j = free_job();
    int pid = !j ? E_AGAIN : limit ? proc_spawn_limited(name, arg, limit) : kind & UNSIGNED ? proc_spawn_unsigned(name, arg) : proc_spawn(name, arg, 0);
    if (pid > 0) {
        *j = (struct job){ pid, kind, false, scarce_now };
        count.started++;
        count.from_disk += name[0] == '/';
        return j;
    }
    count.refused++;
    bool from_disk = name[0] == '/', ok = pid == E_AGAIN || (pid == E_NOMEM && (scarce_now || pmm_free_count() < 1024)) ||
        (kind & BROKEN) || (from_disk && (!storage_ready() || anything_goes()));
    if (!ok) kprintf("      %s: error %d\n", name, pid);
    expect(ok, "a program could not be started: error", pid);
    return NULL;
}
static struct job *start(const char *name, const char *arg, unsigned kind) { return start_limited(name, arg, kind, NULL); }
static void scarce(bool on) {               /* whoever runs now may fail for want of memory */
    scarce_now = on;
    for (int i = 0; i < MAX_PROCS; i++) if (on && jobs[i].pid) jobs[i].rough = true;
}

/* ---- things to do ---- */
static void start_mix(void) {
    char arg[ARG_MAX];
    build(arg, "mix", next() >> 32, 3 + below(12));
    start("lab_work", arg, WORK);
}
static void start_pair(void) {              /* two programs that talk through 127.0.0.1 */
    char arg[ARG_MAX];
    build(arg, "pair", next() >> 32, 0);
    start("lab_net", arg, WORK);
}
static void start_talk(void) {              /* with the host, which QEMU shows us as 10.0.2.2 */
    char arg[ARG_MAX];
    if (!partner) { start_pair(); return; }
    add(add(build(arg, "talk", next() >> 32, 1 + below(5)), 0x0a000202), partner);
    start("lab_net", arg, WORK | OUTSIDE);
}
static void start_answer(void) {            /* somebody outside calls ports 7777 to 7779 */
    char arg[ARG_MAX];
    int answering = 0;
    for (int i = 0; i < MAX_PROCS; i++) answering += jobs[i].pid && jobs[i].kind & ENDLESS;
    if (answering >= 3) return;
    build(arg, "answer", next() >> 32, 7777 + below(3));
    start("lab_net", arg, WORK | ENDLESS | OUTSIDE);
}
/* A program with random permissions tries hundreds of things and compares the answers with its own idea of the rules. */
static void start_rights(void) {
    static const char *const paths[LAB_PATH_COUNT] = { LAB_PATHS };
    static const uint32_t room[] = { 0, 4, 16, 64, 10000, PERM_UNLIMITED };
    struct perm_set set;
    char arg[ARG_MAX];
    memset(&set, 0, sizeof set);
    set.bits = (uint32_t)(below(3) ? PERM_ALL & ~(1u << below(8)) : next() & PERM_ALL);
    set.open_files = (uint32_t)below(below(2) ? 5 : 25);
    set.disk_kib = room[below(sizeof room / sizeof *room)];
    set.path_count = (uint32_t)below(3);
    char *end = add(add(build(arg, "run", next() >> 32, below(3) ? 2 : 0), set.open_files), set.disk_kib);
    end = add(add(add(end, 1), set.bits), set.path_count);
    for (uint32_t i = 0; i < set.path_count; i++) {
        uint64_t at = below(LAB_PATH_COUNT), n = 0;
        for (; paths[at][n]; n++) set.path[i].path[n] = paths[at][n];
        set.path[i].rights = (uint32_t)(1 + below(3));
        end = add(add(end, at), set.path[i].rights);
    }
    start_limited("lab_rights", arg, WORK, &set);
}
static void fill_disk(void) {
    char arg[ARG_MAX];
    if (!disk) return;
    build(arg, "fill", next() >> 32, 0);
    start("lab_work", arg, WORK);
}
static void kill_one(void) { struct job *j = &jobs[below(MAX_PROCS)]; if (j->pid) kill(j); }
static void collect_one(void) { struct job *j = &jobs[below(MAX_PROCS)]; if (j->pid && proc_finished((uint64_t)j->pid)) collect(j); }
static void rest(void) { thread_sleep(below(12)); }
static void endless(void) { start("probe", "sleep-forever", ENDLESS); }
static void pipeline(void) { start("sh", "echo one two three | cat | upper | wc", ANY); }
/* Take all memory but a few pages, let the others struggle, and give it back. */
static void fill_memory(void) {
    uint64_t list = 0, page, leave = below(60);
    scarce(true);
    while (pmm_free_count() > leave && (page = pmm_alloc())) { *(uint64_t *)P2V(page) = list; list = page; }
    for (uint64_t i = below(4); i; i--) start_mix();
    thread_sleep(below(8));
    while (list) {
        page = list;
        list = *(uint64_t *)P2V(page);
        if (pmm_free(page) != PMM_OK) { expect(false, "a page was given to two owners", (long)page); break; }
    }
    scarce(false);
}
static void fail_memory(void) {             /* the allocation after a few more fails, and all after it */
    scarce(true);
    pmm_fail_after = (int64_t)below(50);
    for (uint64_t i = 1 + below(4); i; i--) start_mix();
    thread_sleep(below(6));
    count.short_starts += pmm_fail_after == 0;
    pmm_fail_after = -1;
    scarce(false);
}
static void fill_table(void) {
    while (start("lab_work", "nap 100000", WORK)) { }
    expect(proc_count() == MAX_PROCS, "processes in a full table", proc_count());
    thread_sleep(below(3));
    for (int i = 0; i < MAX_PROCS; i++) if (jobs[i].pid) kill(&jobs[i]);
    for (int i = 0; i < MAX_PROCS; i++) if (jobs[i].pid) finish(&jobs[i], "a killed program never ended");
}
static void ctrl_keys(void) {               /* a job in front, stopped with the keyboard */
    struct job *j = start("sh", "cat | cat | upper", ANY);
    if (!j) return;
    proc_foreground((uint64_t)j->pid);
    thread_sleep(below(6));
    j->killed = true;
    /* Ctrl+C before the shell has started its programs only gives it an empty line, so its
     * programs may start after that. Ctrl+\ must then stop the shell and everything below it. */
    input_push(3);
    if (!ends(j, 20)) { proc_foreground((uint64_t)j->pid); input_push(28); }
    proc_foreground(0);
    finish(j, "Ctrl+\\ did not stop a pipeline");
}
/* Programs from /bin, alone and in pipes. None of them changes anything but its own files in /work. */
static void disk_program(void) {
    static const struct { const char *name, *arg; unsigned kind; } list[] = {
        { "/bin/ls", "-l /bin", 0 }, { "/bin/sort", "/home/welcome", 0 }, { "/bin/grep", "disk /home/welcome", 0 }, { "/bin/calc", "(1+2)*3", 0 },
        { "/bin/hexdump", "/home/welcome", 0 }, { "/bin/tail", "/home/welcome", 0 }, { "/bin/date", "", 0 }, { "/bin/uptime", "", 0 },
        { "/bin/tooltest", "", 0 }, { "/bin/cp", "/bin/sort /work/a", ANY }, { "/bin/cp", "/bin/sort /work/b", ANY }, { "/bin/mv", "/work/a /work/b", ANY },
        { "/bin/rm", "-r /work/d", ANY }, { "/bin/cp", "-r /home /work/d", ANY }, { "/bin/mkdir", "/work/e", ANY },
        { "sh", "ls -l /bin | sort | tail | wc", ANY }, { "sh", "find / | grep o | head | wc", ANY }, { "sh", "cat /home/welcome | sort | uniq | wc", ANY },
        { "sh", "hexdump /bin/ls | head | wc; tooltest; calc 2*21", ANY },
    };
    if (!disk) { pipeline(); return; }
    unsigned i = (unsigned)below(sizeof list / sizeof *list);
    start(list[i].name, list[i].arg, list[i].kind);
}
/* A copy of a good program, most of the time with something wrong in it or under another name. Then it must not
 * start; if somebody insists (run-unsigned), it gets the console and nothing else. */
static long disk_blocks(void);
static void changed_program(void) {
    static uint8_t copy[65536];
    static const char *const from[] = { "hello", "probe", "lab_rights", "/bin/calc", "/bin/uptime", "/bin/date" };
    char path[NAME_MAX + 8] = "/work/p0";
    struct app_image good = {0};
    const char *name = from[below(sizeof from / sizeof *from)];
    if (!disk || disk_blocks() < 80) return;                                /* the last blocks belong to the audit log */
    bool built_in = name[0] != '/', own_name = below(2);
    if (built_in ? !app_builtin(name, &good) : app_image_read(name, &good) != 0) return;
    size_t size = good.size < sizeof copy ? good.size : sizeof copy, at = 0;
    memcpy(copy, good.data, size);
    for (uint64_t n = below(3) ? 1 + below(4) : 0; n; n--) copy[below(2) ? below(232) : below(size)] ^= (uint8_t)(1u << below(8));
    if (!below(3)) size = below(size);
    bool same = size == good.size;
    for (size_t i = 0; i < size && same; i++) same = copy[i] == good.data[i];
    if (!built_in) app_image_free(&good);
    path[7] = (char)('0' + below(4));
    const char *base = built_in ? name : name + 5;
    for (size_t i = 0; own_name && (path[6 + i] = base[i]); i++) { }
    void *f;
    if (file_open(path, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE, &f)) return;
    while (at < size) {
        int64_t n = file_ops.write(f, (const char *)copy + at, size - at < HANDLE_IO_MAX ? size - at : HANDLE_IO_MAX);
        if (n <= 0) break;
        at += (size_t)n;
    }
    file_ops.release(f);
    if (same && at == size && own_name && !built_in) { start(path, "exit-7", ANY); return; }     /* that is the program of this build */
    int pid = proc_spawn(path, "exit-7", 0);
    if (pid > 0) proc_wait((uint64_t)pid, 0);
    expect(pid < 0, "a changed program was started", pid);
    if (below(2)) return;
    if (same && at == size && name[0] == 'l') {                             /* this one can tell what it got: bits 8 = the console */
        char arg[ARG_MAX];
        add(add(add(add(add(build(arg, "run", next() >> 32, 0), 0), 0), 1), 8), 0);
        start(path, arg, WORK | UNSIGNED);
        return;
    }
    struct job *j = start(path, "exit-7", BROKEN | UNSIGNED);
    if (j && !ends(j, 20)) kill(j);
}
static void user(void) { for (uint64_t i = 1 + below(8); i; i--) { lab_user_act(mode == WILD); if (!below(3)) thread_sleep(below(4)); } }

static const struct { uint8_t weight[MODES]; void (*run)(void); } actions[] = {
    /* stress, shortage, windows, wild, desk, net, badnet, serve, rights */
    {{ 30, 14, 12,  8, 34, 12, 12, 10,  8 }, start_mix },
    {{  4,  2,  1,  1,  2,  2,  2,  2, 40 }, start_rights },
    {{  6,  4,  1,  1,  2, 12, 12, 16,  2 }, start_pair },
    {{  0,  0,  0,  0,  0, 26, 26, 14,  0 }, start_talk },
    {{  0,  0,  0,  0,  0,  8,  8, 30,  0 }, start_answer },
    {{  8,  3,  2,  2,  4,  4,  4,  0,  4 }, kill_one },      /* serve: whoever calls must not be cut off */
    {{ 15,  6,  8,  8, 16, 12, 12, 16, 20 }, collect_one },
    {{ 10,  4,  8,  6, 26, 20, 20, 60, 14 }, rest },
    {{  7, 40,  1,  1,  0,  3,  3,  1,  1 }, fail_memory },
    {{  6, 20,  1,  1,  0,  3,  3,  1,  1 }, fill_memory },
    {{  2,  1,  1,  1,  1,  1,  1,  0,  4 }, fill_disk },
    {{  3,  1,  0,  0,  0,  1,  1,  0,  0 }, fill_table },
    {{  4,  2,  1,  0,  0,  0,  0,  0,  0 }, ctrl_keys },
    {{  3,  1,  1,  1,  3,  0,  0,  0,  0 }, pipeline },
    {{  2,  1,  1,  1,  1,  0,  0,  0,  0 }, endless },
    {{  8,  6,  8,  6, 14,  3,  3,  3,  4 }, disk_program },
    {{  4,  2,  3,  2,  2,  1,  1,  0, 14 }, changed_program },
    {{  0,  0, 54, 64,  0,  0,  0,  0,  0 }, user },
};
static void act(void) {
    uint64_t total = 0, pick;
    for (unsigned i = 0; i < sizeof actions / sizeof *actions; i++) total += actions[i].weight[mode];
    pick = below(total);
    for (unsigned i = 0; i < sizeof actions / sizeof *actions; i++) {
        if (pick < actions[i].weight[mode]) { actions[i].run(); return; }
        pick -= actions[i].weight[mode];
    }
}

/* ---- the books: what must be back where it started when everything has ended ---- */
/* The audit log (perm_audit.c) writes to the disk by itself all the time, so what it uses counts as free. */
static struct fs_usage usage(void) {
    struct fs_usage u;
    struct file_stat s;
    struct dirent d;
    storage_lock(true);
    fs_usage(&u);
    if (!fs_stat("/audit", &s)) { u.free_inodes++; u.free_blocks++; }
    for (uint64_t i = 0; fs_list("/audit", i, &d) == 1; i++) { u.free_inodes++; u.free_blocks += (d.size + SEFS_BLOCK - 1) / SEFS_BLOCK; }
    storage_unlock();
    return u;
}
static long free_pages(void) { return (long)pmm_free_count(); }
static long processes(void) { return proc_count(); }
static long threads(void) {
    struct thread_info t;
    long n = 0;
    for (int i = 0; i < MAX_THREADS; i++) n += sched_info(i, &t);
    return n;
}
static long open_files(void) { return files_open(); }
static long windows(void) { return app_open_count; }
static long window_pages(void) { return (long)app_pages; }
static long disk_blocks(void) { return (long)usage().free_blocks; }
static long file_slots(void) { return (long)usage().free_inodes; }
static long sockets(void) {                 /* that a program holds: connections, listeners and UDP */
    struct net_entry e;
    long n = 0;
    for (uint64_t i = 0; i < NET_LISTENERS + NET_TCP_TABLE + NET_UDP_SOCKETS; i++) n += net_entry_at(i, &e) && e.handles;
    return n;
}
static long connection_memory(void) {       /* pages; they still belong to a connection for a while after its program has gone */
    long n = 0;
    uint64_t flags = irq_save();
    for (int i = 0; i < NET_TCP_TABLE; i++) n += net_conns[i].used && (net_conns[i].tx || net_conns[i].rx);
    irq_restore(flags);
    return n;
}
static const struct { const char *what; long (*now)(void); bool on_disk; } books[] = {
    { "programs left over", processes, false }, { "connections left open", sockets, false }, { "connections that never let go of their memory", connection_memory, false },
    { "memory pages lost", free_pages, false }, { "threads left over", threads, false },
    { "files left open", open_files, false }, { "windows left over", windows, false }, { "memory of windows lost", window_pages, false },
    { "disk blocks lost", disk_blocks, true }, { "file slots lost", file_slots, true },
};
#define BOOKS (sizeof books / sizeof *books)
static long before[BOOKS];

/* Folders for the files of a run. emptied: also delete the folder itself. */
static bool empty(const char *path) {
    struct dirent d;
    struct file_stat s;
    int rc = fs_stat(path, &s);
    if (rc) return rc == E_NOENT;
    while (s.type == FILE_DIRECTORY && (rc = fs_list(path, 0, &d)) == 1) {
        char below_it[PATH_MAX];
        size_t n = 0, k = 0;
        while (path[n] && n < sizeof below_it - 1) { below_it[n] = path[n]; n++; }
        below_it[n++] = '/';
        while (d.name[k] && n < sizeof below_it - 1) below_it[n++] = d.name[k++];
        below_it[n] = '\0';
        if (!empty(below_it)) return false;
    }
    return !rc && !fs_remove(path);
}
static void folders(bool make) {
    static const char *const list[] = { "/lab", "/work", "/r", "/r/a", "/r/a/b", "/r/ab", "/r/b" };
    static const char *const strays[] = { LAB_STRAYS, "/etc" };             /* /etc: the settings program writes there */
    storage_lock(true);
    bool ok = true;
    for (unsigned i = 0; i < sizeof strays / sizeof *strays && !make && ok; i++) ok = empty(strays[i]);
    for (unsigned i = 0; i < sizeof list / sizeof *list && ok; i++) ok = make ? fs_mkdir(list[i]) == 0 : empty(list[i]);
    if (make) fs_mkdir("/etc");
    bool alive = storage_ready();
    storage_unlock();
    expect(ok || !alive, make ? "the folders for the test files could not be made" : "the folders of the test files could not be removed", 0);
}
static void open_books(void) {
    if (disk) { folders(false); folders(true); folders(false); }            /* the root directory may need a block that is then kept */
    for (unsigned i = 0; i < BOOKS; i++) before[i] = books[i].now();
    if (disk) folders(true);
}
/* A user has started programs that never end, such as spin in a terminal: they are stopped. But a program
 * with a window that has lost its window must end by itself. */
static void stop_what_is_left(void) {
    static const char *const with_window[] = { "launcher", "terminal", "files", "editor", "monitor", "settings", "notices", "clock" };
    struct proc_row p;
    for (int round = 0; round < 20; round++) {
        int stuck = 0;
        for (int i = 0; i < MAX_PROCS; i++) {
            bool window = false;
            if (!proc_row(i, &p)) continue;
            for (unsigned k = 0; k < sizeof with_window / sizeof *with_window; k++) window = window || streq(p.name, with_window[k]);
            if (window) stuck++; else proc_kill(p.pid, 0);
            if (window && round == 19) { kprintf("      %s, pid %lu\n", p.name, p.pid); proc_kill(p.pid, 0); }
        }
        if (!stuck) return;
        thread_sleep(100);
    }
    expect(false, "a program without its window does not end", proc_count());
}
/* The log of the security events has been written to all the time, whatever else went wrong. */
static void audit_log(void) {
    uint64_t records, bad;
    perm_audit_flush();
    enum perm_audit_state state = perm_audit_verify_disk(&records, &bad);
    expect(perm_audit_verify_memory(), "the audit log in memory is broken", 0);
    expect(state == AUDIT_OK || state == AUDIT_NO_FILES || !storage_ready(), "the audit log on the disk is broken: state", state);
}
/* Stop everything and count what is left. */
static void close_books(void) {
    net_test_loss = 0;                      /* so that everybody can finish */
    if (screen_active() && somebody_there()) lab_user_close_all();
    for (int i = 0; i < MAX_PROCS; i++) {
        if (!jobs[i].pid) continue;
        if ((jobs[i].kind & ENDLESS) || (mode != SERVE && !below(5))) kill(&jobs[i]);
        finish(&jobs[i], "a program never ended");
    }
    if (somebody_there()) stop_what_is_left();
    for (int i = 0; i < 1000 && proc_count(); i++) thread_sleep(1);         /* orphans finish by themselves */
    for (int i = 0; i < 700 && connection_memory(); i++) {                  /* the last data has a minute to arrive (LEAVING_MS) */
        thread_sleep(TICK_HZ / 10);
        if (i % 100 == 99) kprintf("LAB-WAIT: %ld connections are still finishing\n", connection_memory());
    }
    bool alive = disk && storage_ready();
    if (alive) {
        int status = run("lab_work", "sweep");
        expect(status == 0 || anything_goes() || !storage_ready(), "a file is not what was written: status", status);
        folders(false);
        alive = storage_ready();
    }
    if (alive && !files_open()) {           /* the numbers in memory against those on the disk */
        struct fs_usage was = usage();
        expect(storage_remount() == 0, "the disk could not be mounted again", 0);
        struct fs_usage is = usage();
        expect(is.free_blocks == was.free_blocks, "free blocks in memory and on the disk differ by", (long)(is.free_blocks - was.free_blocks));
        expect(is.free_inodes == was.free_inodes, "free file slots in memory and on the disk differ by", (long)(is.free_inodes - was.free_inodes));
    }
    for (unsigned i = 0; i < BOOKS; i++) {
        long now = books[i].now();
        if (!books[i].on_disk || (alive && !anything_goes())) expect(now == before[i], books[i].what, now - before[i]);
    }
    audit_log();
    if (screen_active()) lab_user_picture();
    if (alive) folders(true);
    count.epochs++;
}
static void leave_files(void) {             /* for the host to check */
    for (int i = 0; i < 4; i++) start_mix();
    for (int i = 0; i < MAX_PROCS; i++) if (jobs[i].pid) finish(&jobs[i], "a program never ended");
    if (!storage_ready()) return;
    expect(run("lab_work", "keep") == 0, "a file is not what was written", 0);
    expect(storage_sync() == 0, "the last sync", 0);
}
static void stress(uint64_t seed, uint64_t steps) {
    rng = seed;
    disk = storage_ready() && !blk_read_only();
    open_books();
    if (mode == DESK || mode == SERVE) {    /* here steps are seconds */
        kprintf("LAB-USER: go\n");
        input_stop = false;                 /* whoever calls us may be done earlier: Ctrl+C at the console */
        for (uint64_t end = ticks() + steps * TICK_HZ; ticks() < end && !failures && !(mode == SERVE && input_stop);) act();
        kprintf("LAB-USER: stop\n");
        char line[64];
        do input_line(line, sizeof line); while (!streq(line, "done"));     /* whatever was typed at the console comes first */
        kprintf("LAB-USER: done\n");
        close_books();
    }
    else for (uint64_t i = 1; i <= steps && !failures; i++) {
        /* 127.0.0.1 loses packets in one epoch of three. More than this would break good connections. */
        if (i % EPOCH == 1) lossy = (net_test_loss = below(3) ? 0 : 1 + (unsigned)below(12));
        act();
        if (i % EPOCH && i != steps) continue;
        close_books();
        kprintf("LAB-EPOCH: step %lu of %lu, %lu pages free, %lu ticks\n", i, steps, pmm_free_count(), ticks());
    }
    if (disk && storage_ready() && !failures) leave_files();
    kprintf("LAB-COUNT: started %lu, clean %lu, short %lu, killed %lu, refused %lu, shortages %lu, from disk %lu, epochs %lu, user %lu, windows %lu\n",
            count.started, count.clean, count.lacked, count.killed, count.refused, count.short_starts, count.from_disk, count.epochs, lab_user_acts, lab_user_opened);
}

/* ---- program files from outside ----
 * The host has put them in /bad. The first letters of a name say what must happen:
 *   ok-FILES-KIB-1-BITS-...  signed: starts, and has the rights that the rest of the name says (lab_rights.c)
 *   no-                      a wrong signature: never starts, whoever asks
 *   anything else            neither signed nor of this build: starts only for somebody who insists, with the console only */
static void programs(uint64_t seed, uint64_t limit) {
    static const char *const words[] = { "", "x", "exit-7", "1+1", "/home/welcome", "-r" };
    struct dirent d;
    unsigned long refused = 0, stopped = 0, ended = 0, killed = 0, welcome = 0;
    rng = seed;
    mode = RIGHTS;
    disk = storage_ready() && !blk_read_only();
    open_books();
    for (uint64_t i = 0; !failures; i++) {
        storage_lock(true);
        int rc = fs_list("/bad", i, &d);
        storage_unlock();
        if (rc != 1) { expect(rc == 0, "the list of programs", rc); break; }
        char path[PATH_MAX] = "/bad/", arg[ARG_MAX] = "";
        for (size_t k = 0; d.name[k]; k++) path[5 + k] = d.name[k];
        bool good = d.name[0] == 'o' && d.name[1] == 'k', never = d.name[0] == 'n' && d.name[1] == 'o';
        if (good) {
            char *to = build(arg, "run", next() >> 32, 1);
            for (size_t k = 2; d.name[k]; k++) *to++ = d.name[k] == '-' ? ' ' : d.name[k];
            *to = '\0';
        } else {
            const char *w = words[below(sizeof words / sizeof *words)];
            for (size_t k = 0; w[k]; k++) { arg[k] = w[k]; arg[k + 1] = '\0'; }
        }
        int pid = proc_spawn(path, arg, 0);
        if (good != (pid > 0)) { kprintf("      %s: %d\n", d.name, pid); expect(false, good ? "a signed program does not start" : "a program was started that must not", pid); break; }
        if (!good) {
            refused++;
            pid = proc_spawn_unsigned(path, arg);
            if (pid > 0 && never) { kprintf("      %s\n", d.name); expect(false, "a program with a wrong signature was started", pid); break; }
            if (pid < 0) continue;
        }
        struct job j = { .pid = pid };
        bool in_time = ends(&j, good ? 6000 : (int)limit);
        if (!in_time) proc_kill((uint64_t)pid, 0);
        if (!ends(&j, 6000)) { expect(false, "a damaged program cannot be stopped", pid); break; }
        int status = proc_wait((uint64_t)pid, 0);
        if (good) { welcome++; if (status && status != 100) kprintf("      %s\n", d.name); expect(!status || status == 100, "a signed program did not get what it was signed for: status", status); continue; }
        if (status == STATUS_FAULT) stopped++; else if (in_time) ended++; else killed++;
        if (i % 16 == 15) close_books();
    }
    close_books();
    expect(!storage_ready() || run("/bin/tooltest", "") == 0, "a good program after all the bad ones", 0);
    kprintf("LAB-PROGRAMS: signed %lu, refused %lu, stopped by a fault %lu, ended %lu, killed %lu\n", welcome, refused, stopped, ended, killed);
}

/* ---- boot arguments ---- */
static bool word(const char **s, const char *w) {
    const char *p = *s;
    while (*w) if (*p++ != *w++) return false;
    *s = p;
    return true;
}
static bool numbers(const char *s, uint64_t *a, uint64_t *b) {      /* "A-B", or "A-B-PORT" */
    uint64_t *to[] = {a, b, &partner};
    for (int i = 0; i < 3; i++) {
        if (i == 2 && !*s) return true;
        if (*s < '0' || *s > '9') return false;
        for (*to[i] = 0; *s >= '0' && *s <= '9'; s++) {
            if (*to[i] > 100000000000UL) return false;
            *to[i] = *to[i] * 10 + (uint64_t)(*s - '0');
        }
        if (*s ? i == 2 || *s++ != '-' : !i) return false;
    }
    return true;
}
bool lab_boot_test(const char *arg) {
    static const char *const modes[MODES] = { "stress-", "shortage-", "windows-", "wild-", "desk-", "net-", "badnet-", "serve-", "rights-" };
    uint64_t a = 0, b = 0;
    const char *s = arg;
    bool known = false;
    if (!word(&s, "test=lab-")) return false;
    proc_laboratory = true;
    if (streq(s, "measure")) { measure(); known = true; }
    else if (word(&s, "programs-") && numbers(s, &a, &b)) { programs(a, b); known = true; }
    else if (word(&s, "save-") && numbers(s, &a, &b)) {
        char work[ARG_MAX];
        build(work, "save", a, b);
        int status = run("lab_work", work);
        expect(status == 0 || status == 100, "saved files: status", status);
        expect(files_open() == 0 && proc_count() == 0, "files or programs left over", files_open());
        kprintf("LAB-SAVE: status %d\n", status);
        storage_sync();
        known = true;
    }
    for (int i = 0; i < MODES && !known; i++)
        if (word(&s, modes[i]) && numbers(s, &a, &b)) { mode = (enum mode)i; stress(a, b); known = true; }
    if (known) perm_audit_flush();
    if (known) kprintf("LAB-RESULT: %s\n", failures ? "FAIL" : "PASS");
    return known;
}
