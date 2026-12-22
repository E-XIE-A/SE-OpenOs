/* Lists processes. A star marks the job that owns the console input. */
#include "openos.h"
static void column(uint64_t v, int width) {
    uint64_t limit = 10;
    for (int i = 1; i < width; i++, limit *= 10) if (v < limit) print(" ");
    print_number(v);
}
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    struct proc_entry e;
    int64_t rc;
    print("  PID PARENT    JOB  MEM KiB   CPU ms  NAME\n");
    for (uint64_t i = 0; (rc = sys_procs(i, &e)) != E_INVAL; i++) {
        if (rc) continue;
        column(e.pid, 5);
        column(e.parent, 7);
        column(e.job, 7);
        column(e.pages * USER_PAGE / 1024, 9);
        column(e.cpu_us / 1000, 9);
        print("  ");
        print(e.name);
        print(e.finished ? " (finished)\n" : e.foreground ? " *\n" : "\n");
    }
    return 0;
}
