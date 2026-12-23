/* Serial diagnostic console. */
#include "kernel.h"
#include "file.h"
#include "perm.h"
#include "net.h"

static bool prefix(const char *s, const char *p) {
    while (*p) if (*s++ != *p++) return false;
    return true;
}
static void show_threads(void) {
    struct thread_info t;
    kprintf("ID  NAME        STATE       SWITCHES\n");
    for (int i = 0; i < MAX_THREADS; i++)
        if (sched_info(i, &t)) kprintf("%2d  %12s%12s%lu\n", t.id, t.name, t.state, t.switches);
}
static bool number(const char *s, uint64_t *out) {
    if (!*s) return false;
    for (*out = 0; *s; s++) {
        if (*s < '0' || *s > '9' || *out > 1000000000) return false;
        *out = *out * 10 + (uint64_t)(*s - '0');
    }
    return true;
}
static void show_status(int status) {
    if (status == STATUS_FAULT) kprintf("Stopped by a fault. The kernel is still running.\n");
    else if (status == STATUS_KILLED) kprintf("Killed.\n");
    else kprintf("Finished with status %d.\n", status);
}
/* Collect background programs that have ended, so their slots can be reused. */
static uint64_t background[MAX_PROCS];
static void note_background(uint64_t pid) {
    for (int i = 0; i < MAX_PROCS; i++) if (!background[i]) { background[i] = pid; return; }
}
static void collect_background(void) {
    for (int i = 0; i < MAX_PROCS; i++) {
        if (!background[i] || !proc_finished(background[i])) continue;
        kprintf("[pid %lu] ", background[i]);
        show_status(proc_wait(background[i], 0));
        background[i] = 0;
    }
}
/* run PROGRAM [ARGUMENT] [&] */
static void run_program(char *line, bool unsigned_too) {
    size_t n = 0;
    while (line[n]) n++;
    bool background = n && line[n - 1] == '&';
    if (background) line[--n] = '\0';
    while (n && line[n - 1] == ' ') line[--n] = '\0';
    char *arg = line;
    while (*arg && *arg != ' ') arg++;
    if (*arg) *arg++ = '\0';
    int pid = unsigned_too ? proc_spawn_unsigned(line, arg) : proc_spawn(line, arg, 0);
    if (pid == E_NOENT) { kprintf("No program called '%s'. Try 'programs'.\n", line); return; }
    if (pid == E_BADELF) { kprintf("%s: not a program this system can run\n", line); return; }
    if (pid == E_NOSIG) { kprintf("%s: not from this build, and not signed. 'run-unsigned' starts it with the console and nothing else.\n", line); return; }
    if (pid == E_BADSIG) { kprintf("%s: REFUSED. Its signature is wrong, or its key is not trusted. 'perms %s' says more.\n", line, line); return; }
    if (pid < 0) { kprintf("Could not start it (error %d).\n", pid); return; }
    if (background) { note_background((uint64_t)pid); kprintf("Started as pid %d.\n", pid); return; }
    proc_foreground((uint64_t)pid);         /* Ctrl+C now stops it */
    while (!proc_finished((uint64_t)pid)) thread_sleep(1);
    proc_foreground(0);
    show_status(proc_wait((uint64_t)pid, 0));
}
void console_run(void) {
    char line[64];
    kprintf("\nType 'help' for commands.\n");
    for (;;) {
        collect_background();
        kprintf("openos> ");
        input_line(line, sizeof line);
        if (!line[0]) continue;
        if (streq(line, "help")) {
            kprintf("help      this list\nversion   kernel version\nmem       memory use\n"
                    "ticks     time since boot\nthreads   running threads\nselftest  run every kernel test\n"
                    "log       kernel messages\ncrash     cause a real fault to see the report\noff       shut down\n");
            perm_help();
            file_help();
            net_command(NULL);
        } else if (streq(line, "version")) {
            kprintf("SE OpenOS Alpha " OPENOS_VERSION " (generic QEMU kernel, not iPhone firmware)\n");
        } else if (streq(line, "mem")) {
            uint64_t kib = PAGE_SIZE / 1024;
            kprintf("total %lu KiB, free %lu KiB, page size %lu KiB\n",
                    pmm_total() * kib, pmm_free_count() * kib, kib);
        } else if (streq(line, "ticks")) {
            uint64_t t = ticks();
            kprintf("%lu ticks, %lu.%02lu seconds\n", t, t / TICK_HZ, t % TICK_HZ);
        } else if (streq(line, "threads")) {
            show_threads();
        } else if (streq(line, "programs")) {
            proc_programs();
        } else if (streq(line, "ps")) {
            proc_list();
        } else if (prefix(line, "run ")) {
            run_program(line + 4, false);
        } else if (prefix(line, "run-unsigned ")) {
            run_program(line + 13, true);
        } else if (prefix(line, "kill ")) {
            uint64_t pid;
            if (!number(line + 5, &pid) || !pid || proc_kill(pid, 0)) kprintf("No such pid.\n");
            else thread_sleep(2);
        } else if (streq(line, "log")) {
            log_show();
        } else if (streq(line, "selftest")) {
            if (proc_count()) kprintf("Stop the running programs first ('ps', 'kill'): the tests count memory and processes.\n");
            else selftest_run();
        } else if (streq(line, "crash")) {
            *(volatile uint64_t *)8 = 1;
        } else if (streq(line, "off")) {
            perm_audit_flush();
            storage_sync();
            kprintf("Shutting down.\n");
            power_off();
        } else if (!perm_command(line) && !net_command(line) && !file_command(line)) {
            kprintf("%s: command not found\n", line);
        }
    }
}
