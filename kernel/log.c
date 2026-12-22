/* Kernel log: the last LOG_ENTRIES messages, each with a number and the time in ticks. */
#include "kernel.h"

#define LOG_ENTRIES 128u
static struct log_entry entries[LOG_ENTRIES];
static uint64_t next_number = 1;

static void put(char *text, size_t *n, char c) {
    if (*n < LOG_TEXT - 1) text[(*n)++] = c >= 32 && c < 127 ? c : '.';
}
static void put_number(char *text, size_t *n, uint64_t v, unsigned base) {
    char digits[20];
    int i = 0;
    do digits[i++] = "0123456789abcdef"[v % base]; while (v /= base);
    while (i) put(text, n, digits[--i]);
}
/* Supports %s %d %lu %lx. Safe in interrupt handlers. */
void klog(const char *fmt, ...) {
    uint64_t flags = irq_save();
    struct log_entry *e = &entries[next_number % LOG_ENTRIES];
    *e = (struct log_entry){ .number = next_number++, .ticks = ticks() };
    size_t n = 0;
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(e->text, &n, *fmt); continue; }
        if (*++fmt == 'l') fmt++;
        if (*fmt == 's') for (const char *s = va_arg(ap, const char *); *s; s++) put(e->text, &n, *s);
        else if (*fmt == 'u' || *fmt == 'x') put_number(e->text, &n, va_arg(ap, unsigned long), *fmt == 'x' ? 16 : 10);
        else if (*fmt == 'd') {
            int v = va_arg(ap, int);
            if (v < 0) put(e->text, &n, '-');
            put_number(e->text, &n, v < 0 ? 0 - (uint64_t)v : (uint64_t)v, 10);
        } else break;
    }
    va_end(ap);
    irq_restore(flags);
}
/* Copies the oldest message numbered `from` or later. Returns the number to ask for next, 0 = no more. */
uint64_t log_read(uint64_t from, struct log_entry *out) {
    uint64_t flags = irq_save(), next = 0;
    uint64_t oldest = next_number > LOG_ENTRIES ? next_number - LOG_ENTRIES : 1;
    if (from < oldest) from = oldest;
    if (from < next_number) { *out = entries[from % LOG_ENTRIES]; next = from + 1; }
    irq_restore(flags);
    return next;
}
void log_show(void) {
    struct log_entry e;
    for (uint64_t n = 0; (n = log_read(n, &e));) kprintf("[%4lu.%02lu] %s\n", e.ticks / TICK_HZ, e.ticks % TICK_HZ, e.text);
}
int64_t sys_log_read(uint64_t root, uint64_t from, uint64_t out) {
    struct log_entry e;
    uint64_t next = log_read(from, &e);
    return next && !uvm_copy_out(root, out, &e, sizeof e) ? E_FAULT : (int64_t)next;
}
