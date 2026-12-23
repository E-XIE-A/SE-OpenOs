/* There is no clock to ask, and this program does not pretend that there is one. */
#include "../lib/tool.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    uint64_t s = (uint64_t)sys_ticks() / 100;
    tool_printf("The date is unknown: this system has no real clock.\nIt started %lu days %02lu:%02lu:%02lu ago.\n",
                s / 86400, s / 3600 % 24, s / 60 % 60, s % 60);
    return tool_done(0);
}
