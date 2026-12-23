/* A small shell: PROGRAM [ARGUMENT] [| PROGRAM ...] [&]. "sh LINE" runs one line. */
#include "openos.h"
#define MAX_STAGES 6
#define MAX_JOBS 16                         /* at least as many as the kernel lets us start */
static int64_t jobs[MAX_JOBS];

static void say(const char *who, const char *what) { print("sh: "); print(who); print(what); print("\n"); }
static char *trim(char *s) {
    while (*s == ' ') s++;
    size_t n = 0;
    while (s[n]) n++;
    while (n && s[n - 1] == ' ') s[--n] = '\0';
    return s;
}
static char *split(char *s, char at) {      /* ends s at the character; the rest, or NULL */
    while (*s && *s != at) s++;
    if (!*s) return NULL;
    *s = '\0';
    return s + 1;
}
static void show(const char *name, int64_t status) {
    if (status == STATUS_FAULT) say(name, ": stopped by a fault");
    else if (status == STATUS_KILLED) say(name, ": killed");
    else if (status) { print("sh: "); print(name); print(": status "); print_number((uint64_t)status); print("\n"); }
}
static void show_error(const char *name, int64_t rc) {
    say(name, rc == E_NOENT ? ": no such program" : rc == E_AGAIN ? ": too many programs running"
            : rc == E_INVAL ? ": name or argument too long" : ": cannot start");
}
static void collect(void) {                 /* background jobs that have ended */
    for (int i = 0; i < MAX_JOBS; i++) {
        int64_t status = jobs[i] ? sys_wait_now(jobs[i]) : E_AGAIN;
        if (status == E_AGAIN) continue;
        print("[pid "); print_number((uint64_t)jobs[i]); print("] ended\n");
        show("background program", status);
        jobs[i] = 0;
    }
}
static void remember(int64_t pid) {
    for (int i = 0; i < MAX_JOBS; i++) if (!jobs[i]) { jobs[i] = pid; return; }
}
static bool builtin(const char *name, const char *arg, int *status) {
    uint64_t n;
    if (same(name, "help")) {
        print("PROGRAM [ARGUMENT] [| PROGRAM ...] [&]\n"
              "Programs: echo cat upper wc ps sleep log hello counter spin init sh\n"
              "Built in: help, kill PID (programs started here), exit\n"
              "Ctrl+C stops a program, Ctrl+D ends input, Ctrl+\\ returns to the kernel console.\n");
        *status = 0;
    } else if (same(name, "kill")) {
        *status = !parse_number(arg, &n) || !n || sys_kill((int64_t)n) ? 1 : 0;
        if (*status) say("kill", ": not a program started here");
        else sys_sleep(2);
    } else return false;
    return true;
}
static int run_line(char *line) {
    const char *name[MAX_STAGES], *arg[MAX_STAGES];
    char *next = trim(line);
    int64_t pid[MAX_STAGES];
    int count = 0, started = 0, status = 0;
    size_t n = 0;
    while (next[n]) n++;
    if (!n) return 0;
    bool background = next[n - 1] == '&';
    if (background) next[n - 1] = '\0';
    while (next) {
        char *stage = next;
        next = split(stage, '|');
        stage = trim(stage);
        if (!*stage || count == MAX_STAGES) { say("syntax", *stage ? ": too many stages" : ": a program name is missing"); return 2; }
        char *rest = split(stage, ' ');
        name[count] = stage;
        arg[count++] = rest ? trim(rest) : "";
    }
    if (count == 1 && !background && builtin(name[0], arg[0], &status)) return status;

    int64_t in = -1, rc = 0;
    for (int i = 0; i < count && rc >= 0; i++) {
        int32_t ends[2] = {-1, -1};
        if (i < count - 1 && (rc = sys_pipe(ends))) { say(name[i], ": cannot make a pipe"); break; }
        rc = pid[i] = sys_spawn_io(name[i], arg[i], in, ends[1]);
        if (in >= 0) sys_close(in);         /* the children have their own copies */
        if (ends[1] >= 0) sys_close(ends[1]);
        in = ends[0];
        if (rc < 0) { show_error(name[i], rc); break; }
        started++;
        if (!background) sys_foreground(pid[i]);    /* refused if we are not in front ourselves: fine */
    }
    if (in >= 0) sys_close(in);
    if (rc < 0) for (int i = 0; i < started; i++) sys_kill(pid[i]);
    if (background && rc >= 0) {
        for (int i = 0; i < started; i++) remember(pid[i]);
        print("[pid "); print_number((uint64_t)pid[started - 1]); print("] started\n");
        return 0;
    }
    for (int i = 0; i < started; i++) {
        status = (int)sys_wait(pid[i]);
        if (rc >= 0) show(name[i], status);
    }
    sys_foreground(sys_getpid());
    return rc < 0 ? 127 : status;
}
/* One line from handle 0, which may be the console or a pipe. False at the end of input. */
static bool get_line(char *out, size_t size) {
    static char buf[256];
    static int64_t have, at;
    for (size_t n = 0;;) {
        if (at == have) { at = 0; have = sys_read(0, buf, sizeof buf); }
        if (have <= 0) { have = 0; out[n] = '\0'; return n > 0; }
        char c = buf[at++];
        if (c == '\n') { out[n] = '\0'; return true; }
        if (n < size - 1) out[n++] = c;
    }
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static char line[512];
    sys_foreground(0);                      /* we run jobs: Ctrl+C is for them, not for us */
    if (*arg) {
        size_t n = 0;
        for (; arg[n] && n < sizeof line - 1; n++) line[n] = arg[n];
        return run_line(line) & 0xff;
    }
    print("SE OpenOS shell. Type 'help'.\n");
    for (;;) {
        collect();
        print("sh> ");
        if (!get_line(line, sizeof line)) break;
        if (same(trim(line), "exit")) return 0;
        run_line(line);
    }
    print("\n");
    return 0;
}
