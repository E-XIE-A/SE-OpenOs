/* The calendar: from seconds since 1970 to a date. There are no time zones: it is the time of the machine's clock. */
#ifndef OPENOS_TOOL_DATE_H
#define OPENOS_TOOL_DATE_H
#include "../openos.h"
struct tool_date { unsigned year, month, day, weekday, hour, minute, second; };     /* month from 0, day from 1, weekday from 0 = Monday */
static inline bool tool_leap(uint64_t year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }
static inline struct tool_date tool_date(uint64_t s) {
    static const uint8_t length[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint64_t day = s / 86400, year = 1970, m = 0;
    unsigned weekday = (unsigned)((day + 3) % 7);               /* 1970 began on a Thursday */
    for (uint64_t n; day >= (n = tool_leap(year) ? 366 : 365); year++) day -= n;
    for (uint64_t n; day >= (n = length[m] + (uint64_t)(m == 1 && tool_leap(year))); m++) day -= n;
    return (struct tool_date){ (unsigned)year, (unsigned)m, (unsigned)day + 1, weekday, (unsigned)(s / 3600 % 24), (unsigned)(s / 60 % 60), (unsigned)(s % 60) };
}
static const char *const tool_weekdays[7] = { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
static const char *const tool_months[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
#endif
