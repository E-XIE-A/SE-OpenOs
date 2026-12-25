/* The date and time, from the clock of the board. The system knows no time zones: it is UTC, or the time
 * of the place if the board was set to that. */
#include "../lib/tool.h"
#include "../lib/tool_date.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (arg[0]) return tool_usage("date");
    struct tool_date d = tool_date((uint64_t)sys_time());
    tool_printf("%.3s %u %.3s %u %02u:%02u:%02u%s\n", tool_weekdays[d.weekday], d.day, tool_months[d.month], d.year, d.hour, d.minute, d.second, sys_time_is_local() ? "" : " UTC");
    return tool_done(0);
}
