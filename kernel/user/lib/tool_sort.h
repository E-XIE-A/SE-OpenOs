/* Sorting an array of pointers. Equal items keep their order; the time is n log n in every case. */
#ifndef OPENOS_TOOL_SORT_H
#define OPENOS_TOOL_SORT_H
#include "tool_str.h"

typedef int tool_order(const void *a, const void *b, void *context);
/* spare is room for n more pointers. */
static inline void tool_sort(const void **items, const void **spare, size_t n, tool_order *order, void *context) {
    const void **from = items, **to = spare;
    for (size_t run = 1; run < n; run = run > n / 2 ? n : run * 2) {
        for (size_t at = 0; at < n;) {
            size_t mid = n - at < run ? n : at + run, end = n - mid < run ? n : mid + run, a = at, b = mid;
            for (; at < end; at++) to[at] = b == end || (a < mid && order(from[a], from[b], context) <= 0) ? from[a++] : from[b++];
        }
        const void **swap = from;
        from = to;
        to = swap;
    }
    if (from != items) for (size_t i = 0; i < n; i++) items[i] = from[i];
}
#endif
