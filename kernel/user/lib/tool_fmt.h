/* printf-style formatting without floating point.
 * %d %i %u %x %X %o %c %s %p %%, with -, 0, +, width, precision, * and the sizes h hh l ll z. */
#ifndef OPENOS_TOOL_FMT_H
#define OPENOS_TOOL_FMT_H
#include <stdarg.h>
#include "tool_str.h"

struct tool_sink { void (*put)(void *to, const char *s, size_t n); void *to; size_t total; };

static inline void tool_sink_put(struct tool_sink *s, const char *p, size_t n) {
    if (n) s->put(s->to, p, n);
    s->total += n;
}
static inline void tool_sink_pad(struct tool_sink *s, char c, size_t n) {
    char run[16];
    tool_fill(run, (uint8_t)c, sizeof run);
    for (; n > sizeof run; n -= sizeof run) tool_sink_put(s, run, sizeof run);
    tool_sink_put(s, run, n);
}
static inline int tool_fmt_number(const char **f, va_list *args) {
    int v = 0;
    if (**f == '*') { ++*f; return va_arg(*args, int); }
    for (; tool_digit(**f); ++*f) if (v < 100000) v = v * 10 + (**f - '0');
    return v;
}
static inline void tool_format_to(struct tool_sink *s, const char *f, va_list *args) {
    while (*f) {
        const char *start = f;
        while (*f && *f != '%') f++;
        tool_sink_put(s, start, (size_t)(f - start));
        if (!*f) return;
        start = f++;
        bool left = false, zero = false, plus = false;
        for (;; f++) {
            if (*f == '-') left = true;
            else if (*f == '0') zero = true;
            else if (*f == '+') plus = true;
            else break;
        }
        int width = tool_fmt_number(&f, args), precision = -1, size = 0;
        if (width < 0) { left = true; width = width == INT32_MIN ? INT32_MAX : -width; }
        if (*f == '.') { f++; precision = tool_fmt_number(&f, args); }
        for (; *f == 'l' || *f == 'h' || *f == 'z'; f++) size += *f == 'h' ? -1 : *f == 'z' ? 2 : 1;

        char digits[24], sign = 0;
        const char *text = digits;
        size_t n = 0, zeros = 0;
        uint64_t v = 0;
        unsigned base = 10;
        bool number = true;
        switch (*f) {
        case 'd': case 'i': {
            int64_t i = size > 0 ? va_arg(*args, long) : va_arg(*args, int);
            if (size == -1) i = (int16_t)i;
            if (size <= -2) i = (int8_t)i;
            sign = i < 0 ? '-' : plus ? '+' : 0;
            v = i < 0 ? 0 - (uint64_t)i : (uint64_t)i;
            break;
        }
        case 'p': size = 1; base = 16; v = (uintptr_t)va_arg(*args, void *); break;
        case 'u': case 'x': case 'X': case 'o':
            v = size > 0 ? va_arg(*args, unsigned long) : va_arg(*args, unsigned);
            if (size == -1) v = (uint16_t)v;
            if (size <= -2) v = (uint8_t)v;
            base = *f == 'u' ? 10 : *f == 'o' ? 8 : 16;
            break;
        case 'c': digits[0] = (char)va_arg(*args, int); n = 1; number = false; break;
        case 's':
            text = va_arg(*args, const char *);
            if (!text) text = "(none)";
            while ((precision < 0 || n < (size_t)precision) && text[n]) n++;
            number = false;
            break;
        case '%': digits[0] = '%'; n = 1; number = false; break;
        case '\0': tool_sink_put(s, start, (size_t)(f - start)); return;
        default: tool_sink_put(s, start, (size_t)(f + 1 - start)); f++; continue;   /* shown as it is */
        }
        if (number) {
            size_t at = sizeof digits;
            const char *set = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            for (; v; v /= base) digits[--at] = set[v % base];
            n = sizeof digits - at;
            text = digits + at;
            size_t least = precision < 0 ? 1 : (size_t)precision;
            if (*f == 'p') sign = 'x';
            if (zero && !left && precision < 0) {
                size_t used = sign == 'x' ? 2 : sign ? 1 : 0;
                if ((size_t)width > used && (size_t)width - used > least) least = (size_t)width - used;
            }
            zeros = least > n ? least - n : 0;
        }
        const char *before = sign == 'x' ? "0x" : sign == '-' ? "-" : sign == '+' ? "+" : "";
        size_t used = tool_len(before) + zeros + n, pad = (size_t)width > used ? (size_t)width - used : 0;
        if (!left) tool_sink_pad(s, ' ', pad);
        tool_sink_put(s, before, tool_len(before));
        tool_sink_pad(s, '0', zeros);
        tool_sink_put(s, text, n);
        if (left) tool_sink_pad(s, ' ', pad);
        f++;
    }
}
struct tool_fmt_buf { char *at; size_t size, used; };
static inline void tool_fmt_store(void *to, const char *p, size_t n) {
    struct tool_fmt_buf *b = to;
    for (size_t i = 0; i < n && b->used + 1 < b->size; i++) b->at[b->used++] = p[i];
}
/* Like snprintf: never writes past size, always ends the text, returns the length it needed. */
static inline size_t tool_vformat(char *buf, size_t size, const char *f, va_list args) {
    struct tool_fmt_buf b = { buf, size, 0 };
    struct tool_sink s = { tool_fmt_store, &b, 0 };
    va_list copy;
    va_copy(copy, args);
    tool_format_to(&s, f, &copy);
    va_end(copy);
    if (size) buf[b.used] = '\0';
    return s.total;
}
static inline __attribute__((format(printf, 3, 4))) size_t tool_format(char *buf, size_t size, const char *f, ...) {
    va_list args;
    va_start(args, f);
    size_t n = tool_vformat(buf, size, f, args);
    va_end(args);
    return n;
}
#endif
