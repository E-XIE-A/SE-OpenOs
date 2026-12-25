/* The compiler may call these for larger structs. Linked only into programs that need them. */
#include <stddef.h>
#include <stdint.h>
#include "../../block.h"
void *memcpy(void *to, const void *from, size_t n) { block_copy(to, from, n); return to; }
void *memmove(void *to, const void *from, size_t n) {
    uint8_t *d = to;
    const uint8_t *s = from;
    if ((uintptr_t)d + n <= (uintptr_t)s || (uintptr_t)s + n <= (uintptr_t)d) return memcpy(to, from, n);
    if ((uintptr_t)d <= (uintptr_t)s) for (size_t i = 0; i < n; i++) d[i] = s[i];
    else while (n--) d[n] = s[n];
    return to;
}
void *memset(void *to, int value, size_t n) { block_fill(to, (uint8_t)value, n); return to; }
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}
