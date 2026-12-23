/* Service manager. Starts a fixed list of services and restarts one that fails, waiting twice
 * as long each time. A service that fails MAX_FAILURES times in a row is given up.
 * "init test" does the same quickly, checks the outcome and stops. */
#include "openos.h"
#define MAX_FAILURES 5
#define STABLE_TICKS 1000                   /* running this long clears the failure count */
enum status { WAITING, UP, DONE, GAVE_UP };
static struct service {
    const char *name, *program, *arg;
    enum status status;
    int64_t pid, started, retry_at;
    uint64_t starts, failures;
} services[] = {
    { .name = "steady", .program = "service", .arg = "steady" },
    { .name = "one-time", .program = "service", .arg = "once" },
    { .name = "crash-test", .program = "service", .arg = "crash" },
};
#define COUNT (sizeof services / sizeof *services)
static int64_t first_delay = 50;

static void report(const struct service *s) {
    static const char *const words[] = {"will restart", "running", "finished", "GAVE UP"};
    print("[init] "); print(s->name); print(": "); print(words[s->status]);
    print(", starts "); print_number(s->starts);
    print(", failures in a row "); print_number(s->failures);
    print("\n");
}
static void failed(struct service *s) {
    s->pid = 0;
    s->status = ++s->failures >= MAX_FAILURES ? GAVE_UP : WAITING;
    s->retry_at = sys_ticks() + (first_delay << (s->failures - 1));
    report(s);
}
static void step(struct service *s) {
    if (s->status == WAITING && sys_ticks() >= s->retry_at) {
        s->pid = sys_spawn(s->program, s->arg);
        s->started = sys_ticks();
        if (s->pid < 0) { failed(s); return; }
        s->starts++;
        s->status = UP;
        report(s);
    } else if (s->status == UP) {
        int64_t status = sys_wait_now(s->pid);
        if (status == E_AGAIN) return;
        if (sys_ticks() - s->started >= STABLE_TICKS) s->failures = 0;
        if (status) { failed(s); return; }
        s->pid = 0;
        s->status = DONE;
        report(s);
    }
}
static int check(void) {                    /* after everything has settled */
    int64_t pid = services[0].pid;
    int rc = 0;
    if (services[0].status != UP || services[0].starts != 1 || sys_wait_now(pid) != E_AGAIN) rc = 1;
    if (services[1].status != DONE || services[1].starts != 1 || services[1].failures) rc = 2;
    if (services[2].status != GAVE_UP || services[2].starts != MAX_FAILURES) rc = 3;
    /* 2 + 4 + 8 + 16 ticks of waiting between the five starts */
    if (services[2].started < 30) rc = 4;
    sys_kill(pid);
    sys_wait(pid);
    return rc;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    bool test = same(arg, "test");
    int64_t begin = sys_ticks();
    if (test) first_delay = 2;
    for (;;) {
        bool settled = true;
        for (size_t i = 0; i < COUNT; i++) {
            step(&services[i]);
            if (services[i].status == WAITING || (i && services[i].status == UP)) settled = false;
        }
        if (test && settled) { services[2].started -= begin; return check(); }
        if (test && sys_ticks() - begin > 1000) return 5;
        sys_sleep(test ? 1 : 10);
    }
}
