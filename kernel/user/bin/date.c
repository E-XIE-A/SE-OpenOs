/* The date and time in UTC, from the clock of the QEMU board. The system knows no time zones. */
#include "../lib/tool.h"
static bool leap(uint64_t year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static const uint8_t length[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    static const char weekday[] = "ThuFriSatSunMonTueWed", month[] = "JanFebMarAprMayJunJulAugSepOctNovDec";     /* 1970 began on a Thursday */
    if (arg[0]) return tool_usage("date");
    uint64_t s = (uint64_t)sys_time(), day = s / 86400, year = 1970, m = 0;
    const char *name = weekday + day % 7 * 3;
    for (uint64_t n; day >= (n = leap(year) ? 366 : 365); year++) day -= n;
    for (uint64_t n; day >= (n = length[m] + (uint64_t)(m == 1 && leap(year))); m++) day -= n;
    tool_printf("%.3s %lu %.3s %lu %02lu:%02lu:%02lu UTC\n", name, day + 1, month + m * 3, year, s / 3600 % 24, s / 60 % 60, s % 60);
    return tool_done(0);
}
