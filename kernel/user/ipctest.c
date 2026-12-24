/* Tests for pipes, spawn handles, jobs and process limits. The argument picks one check.
 * Checks return 0, or a number naming the step that failed. */
#include "openos.h"
#define KERNEL 0xfffffff040200000UL
#define STEP(n, ok) do { if (!(ok)) return n; } while (0)
#define TOTAL (1024 * 1024)
#define SELF "ipctest"
static const int32_t constant[2] = {5, 5};
static char big[40000];

static char pattern(uint64_t i) { return (char)(i * 7 + (i >> 8) * 13 + (i >> 16)); }
static int64_t open_handles(void) {         /* a close that works means it was open */
    int64_t n = 0;
    for (int64_t h = 0; h < 16; h++) n += sys_close(h) == 0;
    return n;
}
static bool ended(int64_t pid, int64_t want) { return sys_wait(pid) == want; }

static int send_all(void) {                 /* odd sizes, so that chunks never line up */
    uint64_t at = 0, size = 1;
    while (at < TOTAL) {
        uint64_t n = size < TOTAL - at ? size : TOTAL - at;
        for (uint64_t i = 0; i < n; i++) big[i] = pattern(at + i);
        STEP(1, write_all(1, big, n));
        at += n;
        size = size * 3 % 9973 + 1;
    }
    return 0;
}
static int large(void) {
    int32_t p[2];
    STEP(1, sys_pipe(p) == 0);
    int64_t child = sys_spawn_io(SELF, "send-all", -1, p[1]);
    STEP(2, child > 0 && sys_close(p[1]) == 0);
    uint64_t at = 0, size = 1;
    for (int64_t n; (n = sys_read(p[0], big, size)); at += (uint64_t)n) {
        STEP(3, n > 0 && (uint64_t)n <= size);
        for (int64_t i = 0; i < n; i++) STEP(4, big[i] == pattern(at + (uint64_t)i));
        size = size * 5 % 1021 + 1;
    }
    STEP(5, at == TOTAL && ended(child, 0));
    return 0;
}
static int partial(void) {
    int32_t p[2];
    char b[16];
    STEP(1, sys_pipe(p) == 0 && p[0] == 2 && p[1] == 3);
    STEP(2, sys_hwrite(p[1], "0123456789", 10) == 10);
    STEP(3, sys_read(p[0], b, 4) == 4 && b[0] == '0' && b[3] == '3');
    STEP(4, sys_read(p[0], b, 0) == 0);
    STEP(5, sys_read(p[0], b, 4) == 4 && b[0] == '4');
    STEP(6, sys_read(p[0], b, 16) == 2 && b[0] == '8' && b[1] == '9');  /* what there is, without waiting */
    STEP(7, sys_read(p[1], b, 1) == E_BADH && sys_hwrite(p[0], b, 1) == E_BADH);   /* wrong end */
    /* Go round the buffer several times with a size that does not divide it. */
    for (uint64_t i = 0; i < 300; i++) {
        for (uint64_t k = 0; k < 500; k++) big[k] = pattern(i * 500 + k);
        STEP(8, sys_hwrite(p[1], big, 500) == 500 && sys_read(p[0], big + 1000, 500) == 500);
        for (uint64_t k = 0; k < 500; k++) STEP(9, big[1000 + k] == pattern(i * 500 + k));
    }
    return 0;
}
static int ends(void) {
    int32_t p[2];
    char b[8];
    STEP(1, sys_pipe(p) == 0 && sys_hwrite(p[1], "abc", 3) == 3 && sys_close(p[1]) == 0);
    STEP(2, sys_read(p[0], b, 8) == 3 && sys_read(p[0], b, 8) == 0 && sys_read(p[0], b, 8) == 0);
    STEP(3, sys_close(p[0]) == 0 && sys_close(p[0]) == E_BADH && sys_close(p[1]) == E_BADH);
    STEP(4, sys_pipe(p) == 0 && sys_hwrite(p[1], "abc", 3) == 3 && sys_close(p[0]) == 0);
    STEP(5, sys_hwrite(p[1], "x", 1) == E_PIPE && sys_close(p[1]) == 0);
    /* The end comes only when the last writer has gone, wherever it is. */
    STEP(6, sys_pipe(p) == 0);
    int64_t t = sys_ticks(), child = sys_spawn_io(SELF, "nap", -1, p[1]);
    STEP(7, child > 0 && sys_close(p[1]) == 0 && sys_read(p[0], b, 8) == 0 && sys_ticks() - t >= 10);
    STEP(8, ended(child, 0) && sys_close(p[0]) == 0);
    /* A blocked writer is told when the last reader goes. */
    STEP(9, sys_pipe(p) == 0);
    child = sys_spawn_io(SELF, "fill-until-epipe", -1, p[1]);
    sys_close(p[1]);
    sys_sleep(5);
    STEP(10, sys_wait_now(child) == E_AGAIN && sys_close(p[0]) == 0 && ended(child, 0));
    return 0;
}
static int two_writers(void) {
    int32_t p[2];
    STEP(1, sys_pipe(p) == 0);
    int64_t a = sys_spawn_io(SELF, "records-a", -1, p[1]), b = sys_spawn_io(SELF, "records-b", -1, p[1]);
    sys_close(p[1]);
    size_t have = 0, count[2] = {0};
    for (int64_t n; (n = sys_read(p[0], big + have, 400 - have)) > 0;) {
        if ((have += (size_t)n) < 400) continue;
        for (int i = 1; i < 400; i++) STEP(2, big[i] == big[0]);
        count[big[0] == 'b']++;
        have = 0;
    }
    STEP(3, !have && count[0] == 300 && count[1] == 300 && ended(a, 0) && ended(b, 0));
    return 0;
}
static int kill_blocked(void) {
    int32_t p[2];
    char b[8];
    STEP(1, sys_pipe(p) == 0);
    int64_t reader = sys_spawn_io("cat", "", p[0], -1);
    sys_sleep(3);
    STEP(2, sys_wait_now(reader) == E_AGAIN && sys_kill(reader) == 0 && ended(reader, STATUS_KILLED));
    int64_t writer = sys_spawn_io(SELF, "fill-until-epipe", -1, p[1]);
    static struct proc_entry e;             /* give it time to fill the pipe and get stuck */
    for (int i = 0; i < 1000 && e.syscalls < 160; i++) {
        sys_sleep(1);
        for (uint64_t k = 0; sys_procs(k, &e) != E_INVAL && e.pid != (uint64_t)writer; k++) { }
    }
    sys_sleep(2);
    STEP(3, sys_wait_now(writer) == E_AGAIN && sys_kill(writer) == 0 && ended(writer, STATUS_KILLED));
    STEP(4, sys_close(p[1]) == 0);          /* our own ends still work: everything written, then the end */
    uint64_t got = 0;
    for (int64_t n; (n = sys_read(p[0], big, 512)); got += (uint64_t)n) STEP(5, n > 0);
    STEP(6, got > USER_PAGE - 1024 && got < USER_PAGE && sys_read(p[0], b, 1) == 0);
    return 0;
}
static int handle_limit(void) {
    int32_t p[2], spare[2] = {-7, -7};
    int n = 0;
    int64_t rc;
    while ((rc = sys_pipe(p)) == 0 && n < 20) n++;
    STEP(1, n == 3 && rc == E_LIMIT);       /* 8 handles, two are standard */
    STEP(2, sys_close(4) == 0 && sys_pipe(spare) == E_LIMIT && spare[0] == -7);
    STEP(3, sys_close(4) == E_BADH);        /* the failed call left nothing behind */
    STEP(4, sys_close(5) == 0 && sys_pipe(spare) == 0 && spare[0] == 4 && spare[1] == 5);
    for (int i = 0; i < 2000; i++) STEP(5, sys_close(4) == 0 && sys_close(5) == 0 && sys_pipe(spare) == 0);
    return 0;
}
static int pipe_limit(void) {               /* pipes parked in children still count */
    int32_t p[2];
    int64_t pid[20], rc;
    int n = 0;
    while (n < 20 && (rc = sys_pipe(p)) == 0) {
        pid[n++] = sys_spawn_io(SELF, "sleep-forever", p[0], p[1]);
        STEP(1, pid[n - 1] > 0);
        sys_close(p[0]);
        sys_close(p[1]);
    }
    STEP(2, n == 8 && rc == E_LIMIT);
    sys_kill(pid[0]);
    STEP(3, ended(pid[0], STATUS_KILLED) && sys_pipe(p) == 0);  /* its pipe is gone, so there is room */
    for (int i = 1; i < n; i++) { sys_kill(pid[i]); STEP(4, ended(pid[i], STATUS_KILLED)); }
    return 0;
}
static int inheritance(void) {
    int32_t a[2], b[2];
    char c[8];
    STEP(1, sys_pipe(a) == 0 && sys_pipe(b) == 0);
    int64_t child = sys_spawn_io(SELF, "two-handles", a[0], b[1]);  /* has 0 and 1, nothing else */
    STEP(2, ended(child, 2));
    /* -1 means ours, and a grandchild inherits what its parent was given. */
    child = sys_spawn_io(SELF, "spawn-echo", -1, b[1]);
    STEP(3, ended(child, 0) && sys_read(b[0], c, 8) == 5 && c[0] == 'd' && c[4] == '\n');
    STEP(4, sys_spawn_io("echo", "", 7, -1) == E_BADH && sys_spawn_io("echo", "", -1, 99) == E_BADH);
    STEP(5, sys_spawn_io("echo", "", a[1], -1) == E_BADH && sys_spawn_io("echo", "", -1, a[0]) == E_BADH);
    STEP(6, sys_spawn_io("echo", "", -2, -1) == E_BADH && sys_spawn_io("nothing", "", a[0], b[1]) == E_NOENT);
    STEP(7, sys_close(b[1]) == 0 && sys_read(b[0], c, 8) == 0);     /* no copy was left anywhere */
    return 0;
}
static int pipeline(void) {                 /* echo | cat | upper | wc, and the same without wc */
    for (int with_wc = 0; with_wc < 2; with_wc++) {
        const char *const names[] = {"echo", "cat", "upper", with_wc ? "wc" : "cat"};
        int32_t p[2];
        int64_t in = -1, pid[4];
        for (int i = 0; i < 4; i++) {
            STEP(1, sys_pipe(p) == 0);
            pid[i] = sys_spawn_io(names[i], i ? "" : "one two  three", in, p[1]);
            STEP(2, pid[i] > 0);
            if (in >= 0) sys_close(in);
            sys_close(p[1]);
            in = p[0];
        }
        char out[32];
        const char *want = with_wc ? "1 3 15\n" : "ONE TWO  THREE\n";
        size_t n = 0;
        for (int64_t rc; (rc = sys_read(in, out + n, sizeof out - 1 - n)) > 0;) n += (size_t)rc;
        out[n] = '\0';
        STEP(3, same(out, want) && sys_close(in) == 0);
        for (int i = 0; i < 4; i++) STEP(4, ended(pid[i], 0));
    }
    return 0;
}
static int bad_pointers(void) {
    int32_t p[2];
    struct proc_entry e;
    int64_t page = sys_map(1), edge = page + (int64_t)USER_PAGE - 4;
    for (int i = 0; i < 20; i++) {          /* more often than there are handles or pipes */
        STEP(1, sys_pipe((void *)KERNEL) == E_FAULT && sys_pipe(NULL) == E_FAULT);
        STEP(2, sys_pipe((int32_t *)(uintptr_t)constant) == E_FAULT && sys_pipe((void *)edge) == E_FAULT);
    }
    STEP(3, constant[0] == 5 && sys_pipe(p) == 0 && p[0] == 2 && p[1] == 3);
    STEP(4, sys_hwrite(p[1], (void *)KERNEL, 8) == E_FAULT && sys_hwrite(p[1], NULL, 1) == E_FAULT);
    STEP(5, sys_hwrite(p[1], "data", 4) == 4);
    STEP(6, sys_read(p[0], (void *)KERNEL, 4) == E_FAULT && sys_read(p[0], (void *)(uintptr_t)constant, 4) == E_FAULT);
    STEP(7, sys_read(p[0], (void *)(edge + 2), 4) == E_FAULT);
    STEP(8, sys_read(p[0], big, 8) == 4 && big[0] == 'd');      /* a refused read takes no data */
    STEP(9, sys_procs(0, (void *)KERNEL) != 0 && sys_procs(~0UL, &e) == E_INVAL);
    int64_t rc = 0;
    for (uint64_t i = 0; rc != E_INVAL; i++) { rc = sys_procs(i, (void *)KERNEL); STEP(10, rc < 0); }
    STEP(11, sys_log_read(0, (void *)KERNEL) == E_FAULT && sys_log_read(~0UL, (void *)KERNEL) == 0);
    return 0;
}
static int lists(void) {                    /* procs and log_read tell the truth */
    struct proc_entry e;
    struct log_entry l;
    int64_t rc, child = sys_spawn(SELF, "sleep-forever"), found = 0, last = 0;
    for (uint64_t i = 0; (rc = sys_procs(i, &e)) != E_INVAL; i++) {
        if (rc) continue;
        if (e.pid == (uint64_t)sys_getpid()) found += same(e.name, SELF) && !e.finished && e.pages > 4;
        if (e.pid == (uint64_t)child) found += e.parent == (uint64_t)sys_getpid() && !e.finished;
    }
    STEP(1, found == 2);
    sys_kill(child);
    STEP(2, ended(child, STATUS_KILLED));
    bool seen = false;
    for (int64_t n = 0; (n = sys_log_read((uint64_t)n, &l)) > 0; last = n) {
        STEP(3, l.number + 1 == (uint64_t)n && n > last && l.ticks <= (uint64_t)sys_ticks());
        seen = l.text[0] == 'k' && l.text[6] == 'i';   /* "kill: ipctest, ..." */
    }
    STEP(4, seen);                          /* the newest message is that kill */
    return 0;
}
static int fork_storm(void) {               /* children start children until nothing more fits */
    int64_t rc;
    while ((rc = sys_spawn(SELF, "fork-storm")) > 0) { }
    if (rc != E_AGAIN) return 1;
    for (;;) sys_sleep(100);
}
static int tree_limit(void) {
    int64_t pid[64], rc;
    int n = 0;
    while (n < 64 && (rc = sys_spawn(SELF, "sleep-forever")) > 0) pid[n++] = rc;
    STEP(1, n == 11 && rc == E_AGAIN);      /* 12 with ourselves */
    STEP(2, sys_kill(pid[0]) == 0 && ended(pid[0], STATUS_KILLED));
    STEP(3, (pid[0] = sys_spawn(SELF, "orphan-maker")) > 0);    /* its orphan still counts */
    STEP(4, ended(pid[0], E_AGAIN & 0xff));
    for (int i = 1; i < n; i++) { sys_kill(pid[i]); STEP(5, ended(pid[i], STATUS_KILLED)); }
    int32_t p[2];                           /* this orphan lives until we close the pipe */
    STEP(6, sys_pipe(p) == 0 && (pid[0] = sys_spawn_io(SELF, "orphan-cat", p[0], -1)) > 0 && ended(pid[0], 0));
    n = 0;
    while (n < 64 && (rc = sys_spawn(SELF, "sleep-forever")) > 0) pid[n++] = rc;
    STEP(7, n == 10 && rc == E_AGAIN);
    for (int i = 0; i < n; i++) { sys_kill(pid[i]); STEP(8, ended(pid[i], STATUS_KILLED)); }
    return 0;
}
static int read_console(void) {             /* expects the line "hello" */
    char b[16];
    return sys_read(0, b, sizeof b) == 6 && b[0] == 'h' && b[4] == 'o' && b[5] == '\n' ? 0 : 1;
}
static int family(const char *kind) {       /* a child and a grandchild, for Ctrl+C */
    if (sys_spawn(SELF, kind) < 0) return 1;
    for (;;) sys_sleep(100);
}

int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (same(arg, "large")) return large();
    if (same(arg, "send-all")) return send_all();
    if (same(arg, "partial")) return partial();
    if (same(arg, "ends")) return ends();
    if (same(arg, "nap")) { sys_sleep(10); return 0; }
    if (same(arg, "fill-until-epipe")) {
        int64_t rc;
        while ((rc = sys_write(big, 100)) == 100) { }
        return rc == E_PIPE ? 0 : 1;
    }
    if (same(arg, "two-writers")) return two_writers();
    if (same(arg, "records-a") || same(arg, "records-b")) {
        for (int i = 0; i < 400; i++) big[i] = arg[8];
        for (int i = 0; i < 300; i++) if (sys_write(big, 400) != 400) return 1;
        return 0;
    }
    if (same(arg, "kill-blocked")) return kill_blocked();
    if (same(arg, "handle-limit")) return handle_limit();
    if (same(arg, "pipe-limit")) return pipe_limit();
    if (same(arg, "inheritance")) return inheritance();
    if (same(arg, "two-handles")) return (int)open_handles();
    if (same(arg, "spawn-echo")) return (int)sys_wait(sys_spawn("echo", "deep"));
    if (same(arg, "pipeline")) return pipeline();
    if (same(arg, "bad-pointers")) return bad_pointers();
    if (same(arg, "lists")) return lists();
    if (same(arg, "tree-limit")) return tree_limit();
    if (same(arg, "fork-storm")) return fork_storm();
    if (same(arg, "orphan-maker")) { int64_t rc = sys_spawn(SELF, "nap"); return rc > 0 ? 0 : (int)rc; }
    if (same(arg, "orphan-cat")) return sys_spawn("cat", "") > 0 ? 0 : 1;
    if (same(arg, "sleep-forever")) for (;;) sys_sleep(~0UL);
    if (same(arg, "read-console")) return read_console();
    if (same(arg, "read-little")) { char b[2]; return sys_read(0, b, 2) == 2 ? 0 : 1; }
    if (same(arg, "read-eof")) { char b[4]; return sys_read(0, b, 4) == 0 ? 0 : 1; }
    if (same(arg, "grab-console")) return sys_foreground(sys_getpid()) == E_INVAL ? 0 : 1;
    if (same(arg, "family")) return family("family-2");
    if (same(arg, "family-2")) return family("sleep-forever");
    if (same(arg, "stubborn")) { sys_foreground(0); return family("sleep-forever"); }
    /* A shell-like parent whose background child must not take its input. */
    if (same(arg, "shell")) {
        sys_foreground(0);
        int64_t child = sys_spawn(SELF, "read-console");
        sys_sleep(3);
        STEP(1, read_console() == 0);       /* first line is ours */
        sys_sleep(5);                       /* time enough for the child to steal the next line */
        STEP(2, sys_wait_now(child) == E_AGAIN && sys_foreground(999999) == E_CHILD);   /* nobody has that number */
        STEP(3, sys_foreground(child) == 0 && ended(child, 0));     /* second line is the child's */
        STEP(4, read_console() == 0);       /* and the console came back to us */
        return 0;
    }
    print("Unknown test.\n");
    return 98;
}
