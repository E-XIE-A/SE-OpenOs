/* Checks the library on the real system. "tooltest" runs everything and "tooltest all-memory" uses up
 * the memory limit; the other words cause one kind of damage, which the heap must notice. */
#include "../lib/tool.h"
#define CHECK(n, ok) do { if (!(ok)) { tool_printf("tooltest: check %d failed\n", n); return tool_done(1); } } while (0)

static uint64_t seed = 88172645463325252u;
static uint64_t next(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static bool holds(const uint8_t *p, size_t n, uint8_t value) {
    for (size_t i = 0; i < n; i++) if (p[i] != value) return false;
    return true;
}
static bool heap_random(int rounds) {       /* blocks never overlap and keep their contents */
    static struct { uint8_t *p; size_t n; uint8_t value; } b[64];
    for (int i = 0; i < rounds; i++) {
        size_t k = next() % 64, n = next() % 8 ? next() % 300 : next() % 40000;
        uint8_t value = (uint8_t)next();
        if (b[k].p && !holds(b[k].p, b[k].n, b[k].value)) return false;
        if (b[k].p && next() % 2) {
            uint8_t *q = tool_resize(b[k].p, n);
            if (!q || !holds(q, n < b[k].n ? n : b[k].n, b[k].value)) return false;
            b[k].p = q;
        } else {
            tool_free(b[k].p);
            if (!(b[k].p = tool_alloc(n)) || (uintptr_t)b[k].p % 16) return false;
        }
        b[k].n = n;
        b[k].value = value;
        tool_fill(b[k].p, value, n);
        if (i % 64 == 0) tool_heap_check();
    }
    for (int k = 0; k < 64; k++) { tool_free(b[k].p); b[k].p = NULL; }
    tool_heap_check();
    return !tool_heap.blocks && !tool_heap.bytes && tool_heap.pages <= TOOL_AREA_PAGES;
}
static bool all_memory(void) {
    struct proc_info before, after;
    void **list = NULL;
    uint64_t got = 0;
    tool_free(tool_alloc(1));
    sys_info(&before);
    for (void **p; (p = tool_alloc(50000)); got++) { *p = list; list = p; }
    if (got < 40 || got > 90) return false; /* 4 MiB less the program itself */
    while (list) { void **p = list; list = *p; tool_free(p); }
    tool_heap_check();
    sys_info(&after);
    return !tool_heap.blocks && after.pages <= before.pages + 2 && heap_random(500);   /* page tables stay */
}
static int by_high(const void *a, const void *b, void *context) {      /* ignores the low half */
    (void)context;
    uint32_t x = *(const uint32_t *)a >> 16, y = *(const uint32_t *)b >> 16;
    return x < y ? -1 : x > y;
}
static int damage(const char *how) {
    uint8_t *p = tool_alloc(48), *q = tool_alloc(48);     /* a multiple of 16: no padding hides anything */
    if (!p || !q) return 1;
    if (same(how, "over")) { p[48] = 0; tool_free(p); }
    else if (same(how, "header")) { ((volatile uint8_t *)p)[-20] ^= 1; tool_free(p); }
    else if (same(how, "next-header")) { ((volatile uint8_t *)q)[-32] ^= 1; tool_free(p); }
    else if (same(how, "twice")) { tool_free(p); tool_free(p); }
    else if (same(how, "wild")) tool_free(&p);
    else if (same(how, "inside")) { tool_fill(p, 0, 40); tool_free(p + 32); }
    else if (same(how, "null-page")) tool_free((void *)8);
    else if (same(how, "after")) { tool_free(p); ((volatile uint8_t *)p)[20] = 7; tool_alloc(48); }
    else return tool_usage("tooltest [all-memory | over | header | next-header | twice | wild | inside | null-page | after]");
    print("NOT NOTICED\n");
    return 1;
}
int main(const char *arg, uint64_t leftovers) {
    char text[64];
    CHECK(1, !leftovers);
    if (same(arg, "all-memory")) { CHECK(2, all_memory()); tool_printf("tooltest: memory passed\n"); return tool_done(0); }
    if (*arg) return damage(arg);
    CHECK(3, tool_format(text, sizeof text, "%5d|%-5s|%05ld|%x|%.2s|%c%%", -42, "ab", -7L, 0xbeefu, "xyz", '!') == 28);
    CHECK(4, same(text, "  -42|ab   |-0007|beef|xy|!%"));
    CHECK(5, tool_format(text, 4, "%s", "abcdef") == 6 && same(text, "abc"));
    CHECK(6, !tool_alloc(SIZE_MAX) && !tool_alloc(SIZE_MAX / 2) && !tool_alloc(100ul << 20));
    CHECK(7, heap_random(4000));
    static uint32_t value[2000];
    static const void *item[2000], *spare[2000];
    for (uint32_t i = 0; i < 2000; i++) { value[i] = (uint32_t)(next() % 50) << 16 | i; item[i] = &value[i]; }
    tool_sort(item, spare, 2000, by_high, NULL);
    for (int i = 1; i < 2000; i++) CHECK(8, *(const uint32_t *)item[i - 1] < *(const uint32_t *)item[i]);   /* equal ones stay in order */
    tool_printf("tooltest: library passed\n");
    return tool_done(0);
}
