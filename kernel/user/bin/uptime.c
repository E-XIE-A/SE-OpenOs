/* Time since the system started. */
#include "../lib/tool.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    uint64_t t = (uint64_t)sys_ticks(), s = t / 100;
    tool_printf("up %lu days %02lu:%02lu:%02lu.%02lu\n", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60, t % 100);
    return tool_done(0);
}
