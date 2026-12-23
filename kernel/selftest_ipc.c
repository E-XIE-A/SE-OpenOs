/* Self-tests for pipes, console input, the kernel log and process limits. */
#include "handle.h"

static int run(const char *name, const char *arg) {
    int pid = proc_spawn(name, arg, 0);
    return pid < 0 ? pid : proc_wait((uint64_t)pid, 0);
}
static void settle(void) { for (int i = 0; i < 200 && proc_count(); i++) thread_sleep(1); }
static bool ends_soon(int pid) {            /* never hang on a program that should have ended */
    for (int i = 0; i < 1000 && !proc_finished((uint64_t)pid); i++) thread_sleep(1);
    return proc_finished((uint64_t)pid);
}
static int finish(int pid) {                /* its status, or -100 if it had to be stopped */
    if (pid < 0) return pid;
    bool ended = ends_soon(pid);
    if (!ended) proc_kill((uint64_t)pid, 0);
    int status = proc_wait((uint64_t)pid, 0);
    return ended ? status : -100;
}
static bool count_reaches(int n) {
    for (int i = 0; i < 1000 && proc_count() != n; i++) thread_sleep(1);
    return proc_count() == n;
}
static void type(const char *s) { while (*s) input_push(*s++); }
static bool line_is(const char *want) {     /* only called when a whole line is waiting */
    char buf[300];
    int64_t n = console_ops.read(NULL, buf, sizeof buf - 1);
    if (n < 0) return false;
    buf[n] = '\0';
    return streq(buf, want);
}

static void test_programs(void) {
    static const struct { const char *arg, *what; } cases[] = {
        {"large", "1 MiB arrives complete and in order"},
        {"partial", "partial reads, wrong ends and wrap-around work"},
        {"ends", "the end is seen when the last writer or reader has gone"},
        {"two-writers", "small writes from two programs are never mixed"},
        {"kill-blocked", "a blocked reader and a blocked writer can be killed"},
        {"handle-limit", "a full handle table is reported and leaks nothing"},
        {"pipe-limit", "one program can only create so many pipes"},
        {"inheritance", "a child gets handles 0 and 1 and nothing else"},
        {"pipeline", "four programs work as one pipeline"},
        {"bad-pointers", "bad pointers are refused and lose no data"},
        {"lists", "the process list and the log are correct"},
        {"tree-limit", "one family of programs cannot fill the process table"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        size_t before = pmm_free_count();
        int status = run("ipctest", cases[i].arg);
        settle();
        bool clean = pmm_free_count() == before && !proc_count();
        if (status || !clean) kprintf("      status %d, pages lost %ld, processes left %d\n", status, (long)(before - pmm_free_count()), proc_count());
        selftest_check(!status && clean, cases[i].what);
        if (!clean) for (uint64_t pid = 1; pid < 10000; pid++) proc_kill(pid, 0);   /* do not disturb the next test */
    }
}
static void test_kernel_pipe(void) {
    size_t before = pmm_free_count();
    struct handle e[2];
    pmm_fail_after = 0;
    bool ok = pipe_create(0, e) == E_NOMEM;
    pmm_fail_after = -1;
    ok = ok && pipe_create(0, e) == 0 && pmm_free_count() == before - 1;
    e[0].ops->retain(e[0].obj);
    e[0].ops->release(e[0].obj);
    ok = ok && e[1].ops->write(e[1].obj, "x", 1) == 1;     /* one reader is left */
    e[0].ops->release(e[0].obj);
    ok = ok && e[1].ops->write(e[1].obj, "x", 1) == E_PIPE && pmm_free_count() == before - 1;
    e[1].ops->release(e[1].obj);
    selftest_check(ok && pmm_free_count() == before, "pipes: references are counted and the page is given back once");
}
static int pasted;                          /* characters still to come; the last one ends the line, unless there is none */
static bool endless;
static int paste(void) { return pasted ? --pasted || endless ? 'q' : '\r' : -1; }
static void test_input(void) {
    char buf[8];
    type("ab\bcd\x7f\x7f\x7f\x7f\x7fok\x01\r");
    selftest_check(line_is("ok\n"), "input: backspace edits the line and stops at its start");
    type("first\rsecond\r");
    selftest_check(line_is("first\n") && line_is("second\n"), "input: lines typed ahead are kept apart");
    type("abc\x04\x04");
    bool ok = line_is("abc") && line_is("");
    kprintf("\n");
    selftest_check(ok, "input: Ctrl+D sends the line, or ends the input when it is empty");
    type("abcdef\r");
    ok = console_ops.read(NULL, buf, 4) == 4 && buf[3] == 'd';
    selftest_check(ok && line_is("ef\n"), "input: a short read leaves the rest of the line");
    int reader = proc_spawn("ipctest", "read-console", 0);
    proc_foreground((uint64_t)reader);
    pasted = 301;
    input_poll(paste);                                  /* faster than the program reads, and more than fits */
    ok = finish(reader) == 1;                           /* it got the end of the line */
    if (!ok) proc_kill((uint64_t)reader, 0);
    proc_foreground(0);
    selftest_check(ok, "input: pasted text is not cut while a program reads it");
    uint64_t start = ticks();
    pasted = 1000;
    endless = true;
    input_poll(paste);                                  /* far more than fits, nobody reads, and no line end */
    selftest_check(ticks() - start < 100, "input: text that nobody reads does not hold up what comes after it");
    char line[20];
    /* The queue is full of q. Take it with a small limit, then finish the line. */
    reader = proc_spawn("ipctest", "read-console", 0);
    proc_foreground((uint64_t)reader);
    for (int i = 0; i < 200 && !proc_finished((uint64_t)reader); i++) { type("\r"); thread_sleep(1); }
    ok = finish(reader) == 1;                           /* a long line, not "hello" */
    proc_foreground(0);
    type("\rhi\r");
    input_line(line, sizeof line);
    while (!line[0]) input_line(line, sizeof line);
    selftest_check(ok && streq(line, "hi"), "input: too much typing is dropped without harm");
    type("0123456789012345678901234567890123456789\rnext\r");
    input_line(line, sizeof line);
    ok = streq(line, "0123456789012345678");
    input_line(line, sizeof line);
    selftest_check(ok && streq(line, "next"), "input: a line that is too long is cut to fit");
    reader = proc_spawn("ipctest", "read-console", 0);  /* it is stopped after we typed most of a long line */
    proc_foreground((uint64_t)reader);
    for (int i = 0; i < 100; i++) input_push('a');
    thread_sleep(3);
    proc_kill((uint64_t)reader, 0);
    ok = finish(reader) == STATUS_KILLED;
    proc_foreground(0);
    type("\rreal\r");
    input_line(line, sizeof line);
    ok = ok && line[0] == 'a' && !line[sizeof line - 1];
    input_line(line, sizeof line);
    selftest_check(ok && streq(line, "real"), "input: the end of a too long line never becomes a second command");
    while (!streq(line, "real")) input_line(line, sizeof line);
    reader = proc_spawn("ipctest", "read-little", 0);
    proc_foreground((uint64_t)reader);
    type("abcdef\r");
    ok = finish(reader) == 0;
    type("mine\r");
    selftest_check(ok && line_is("mine\n"), "input: the rest of a half-read line is not given to the next reader");
}
static void test_jobs(void) {
    size_t before = pmm_free_count();
    int reader = proc_spawn("ipctest", "read-console", 0);
    thread_sleep(3);
    type("mine\r");
    thread_sleep(3);
    bool ok = !proc_finished((uint64_t)reader) && line_is("mine\n");
    type("hello\r");
    thread_sleep(3);
    ok = ok && !proc_finished((uint64_t)reader) && proc_foreground((uint64_t)reader) == 0;
    ok = finish(reader) == 0 && ok && !proc_foreground_active();
    selftest_check(ok, "jobs: a background reader waits and takes nothing until it is in front");

    int shell = proc_spawn("ipctest", "shell", 0);
    proc_foreground((uint64_t)shell);
    thread_sleep(6);
    type("hello\rhello\rhello\r");
    selftest_check(finish(shell) == 0 && !proc_foreground_active(), "jobs: a shell lends the console and gets it back");

    int spy = proc_spawn("ipctest", "grab-console", 0);
    selftest_check(finish(spy) == 0, "jobs: a background program cannot take the console");

    int eof = proc_spawn("ipctest", "read-eof", 0);
    proc_foreground((uint64_t)eof);
    type("\x04");
    selftest_check(finish(eof) == 0, "jobs: Ctrl+D reaches a program as end of file");

    int other = proc_spawn("ipctest", "sleep-forever", 0), family = proc_spawn("ipctest", "family", 0);
    proc_foreground((uint64_t)family);
    ok = count_reaches(4);
    input_push(3);
    ok = finish(family) == STATUS_KILLED && ok;
    ok = count_reaches(1) && ok && !proc_finished((uint64_t)other);
    selftest_check(ok, "jobs: Ctrl+C stops a program and all its descendants, and nothing else");

    int stubborn = proc_spawn("ipctest", "stubborn", 0);
    proc_foreground((uint64_t)stubborn);
    ok = count_reaches(3);
    input_push(3);
    thread_sleep(3);
    ok = ok && !proc_finished((uint64_t)stubborn);
    input_push(28);
    ok = finish(stubborn) == STATUS_KILLED && ok;
    selftest_check(count_reaches(1) && ok, "jobs: Ctrl+\\ stops even a program that ignores Ctrl+C");
    proc_kill((uint64_t)other, 0);
    proc_wait((uint64_t)other, 0);
    settle();
    proc_foreground(0);
    selftest_check(!proc_count() && pmm_free_count() == before, "jobs: nothing is left behind");
}
static void test_reserve(void) {
    size_t before = pmm_free_count();
    int a = proc_spawn("ipctest", "fork-storm", 0), b = proc_spawn("ipctest", "fork-storm", 0);
    for (int i = 0; i < 1000 && proc_count() < MAX_PROCS - PROC_RESERVED; i++) thread_sleep(1);
    thread_sleep(10);
    int full = proc_count(), status = run("probe", "exit-7");
    proc_foreground((uint64_t)a);
    input_push(3);
    proc_foreground((uint64_t)b);
    input_push(3);
    proc_foreground(0);
    int sa = finish(a), sb = finish(b);
    settle();
    selftest_check(full == MAX_PROCS - PROC_RESERVED && status == 7, "limits: the console can start a program during two fork storms");
    selftest_check(sa == STATUS_KILLED && sb == STATUS_KILLED && !proc_count() && pmm_free_count() == before,
                   "limits: a fork storm can be stopped with one key");
}
static void test_log(void) {
    static struct log_entry e, last;        /* static: saves kernel stack */
    klog("test %s %d %lu %lx%s", "text", -5, 18446744073709551615UL, 0xbeefUL, "\n");
    for (uint64_t n = 0; (n = log_read(n, &e));) last = e;
    selftest_check(streq(last.text, "test text -5 18446744073709551615 beef.") && ticks() - last.ticks < 100, "log: messages are formatted and stamped");
    uint64_t first = last.number;
    for (int i = 0; i < 300; i++) klog("line %d with a long tail: %s%s", i, "0123456789012345678901234567890123456789", "0123456789012345678901234567890123456789");
    int count = 0;
    bool ok = true;
    uint64_t expect = 0;
    for (uint64_t n = 0; (n = log_read(n, &e)); count++) {
        ok = ok && (!expect || e.number == expect) && !e.text[LOG_TEXT - 1];
        expect = e.number + 1;
    }
    selftest_check(ok && count == 128 && expect == first + 301, "log: old messages make way in order, long ones are cut");
    run("probe", "null");
    for (uint64_t n = 0; (n = log_read(n, &e));) last = e;
    selftest_check(last.text[0] == 'f' && last.text[7] == 'p', "log: a program fault is recorded");
}
static void test_shell_and_init(void) {
    size_t before = pmm_free_count();
    selftest_check(run("sh", "echo hello | cat | upper | wc") == 0, "shell: a four-stage pipeline succeeds");
    selftest_check(run("sh", "spin | nothing") == 127 && run("sh", "echo a | | wc") == 2 && run("sh", "probe exit-7") == 7,
                   "shell: missing programs, bad syntax and exit status are reported");
    int sh = proc_spawn("sh", "", 0);           /* as many background programs as fit beside it */
    proc_foreground((uint64_t)sh);
    for (int i = 1; i < PROC_TREE_LIMIT; i++) type("sleep 999 &\r");
    bool ok = count_reaches(PROC_TREE_LIMIT);
    thread_sleep(5);
    struct proc_row row;
    for (int i = 0; i < MAX_PROCS; i++) if (proc_row(i, &row) && row.pid != (uint64_t)sh) proc_kill(row.pid, 0);
    for (int i = 0; i < 100 && proc_count() > 1; i++) { type("\r"); thread_sleep(2); }
    ok = ok && proc_count() == 1;
    type("exit\r");
    selftest_check(finish(sh) == 0 && ok, "shell: every background program is collected when it ends");
    proc_foreground(0);
    settle();
    selftest_check(run("init", "test") == 0, "services: a crashing one is restarted, slowed down and given up");
    settle();
    selftest_check(!proc_count() && pmm_free_count() == before, "shell and services: nothing is left behind");
}
void selftest_ipc(void) {
    test_kernel_pipe();
    test_programs();
    test_input();
    test_jobs();
    test_reserve();
    test_log();
    test_shell_and_init();
}
