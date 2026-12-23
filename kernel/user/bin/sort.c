/* Sorts lines by their bytes. -n: by the whole number at the start first, -r: backwards, -u: drop
 * repeated lines. Everything is held in memory: 800 KB of short lines fit, 3 MB do not. */
#include "../lib/tool.h"
#define USAGE "sort [-n] [-r] [-u] [FILE ...]"
static struct tool_text all;                /* each line as its length in 4 bytes, then its bytes */
static size_t count;
static bool numeric, backwards, once;

static int64_t load(struct tool_reader *r, const char *name, void *context) {
    static struct tool_text line;
    int64_t rc;
    (void)name;
    (void)context;
    while ((rc = tool_line(r, &line)) == 1) {
        uint32_t n = (uint32_t)line.n;
        if (!tool_text_add(&all, (const char *)&n, sizeof n) || !tool_text_add(&all, line.at, line.n)) { rc = E_NOMEM; break; }
        count++;
    }
    tool_text_free(&line);
    return rc;
}
static uint32_t size_of(const char *line) { uint32_t n; tool_move(&n, line, sizeof n); return n; }
/* -1, 0, 1. Numbers of any length: more digits is more, then the digits decide. */
static int number_order(const char *a, size_t an, const char *b, size_t bn) {
    struct { const char *p; size_t n; bool minus; } x[2] = {{ a, an, false }, { b, bn, false }};
    for (int i = 0; i < 2; i++) {
        while (x[i].n && tool_blank(*x[i].p)) { x[i].p++; x[i].n--; }
        if (x[i].n && (*x[i].p == '-' || *x[i].p == '+')) { x[i].minus = *x[i].p == '-'; x[i].p++; x[i].n--; }
        while (x[i].n && *x[i].p == '0') { x[i].p++; x[i].n--; }
        size_t digits = 0;
        while (digits < x[i].n && tool_digit(x[i].p[digits])) digits++;
        if (!(x[i].n = digits)) x[i].minus = false;     /* no number counts as 0 */
    }
    if (x[0].minus != x[1].minus) return x[0].minus ? -1 : 1;
    int o = x[0].n != x[1].n ? (x[0].n < x[1].n ? -1 : 1) : tool_compare_bytes(x[0].p, x[1].p, x[0].n);
    return x[0].minus ? -o : o;
}
static int order(const void *pa, const void *pb, void *context) {
    const char *a = (const char *)pa + 4, *b = (const char *)pb + 4;
    size_t an = size_of(pa), bn = size_of(pb);
    int o = numeric ? number_order(a, an, b, bn) : 0;
    (void)context;
    if (!o) o = tool_compare_bytes(a, b, an < bn ? an : bn);
    if (!o) o = an == bn ? 0 : an < bn ? -1 : 1;
    return backwards ? -o : o;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) {
        if (o == 'n') numeric = true;
        else if (o == 'r') backwards = true;
        else if (o == 'u') once = true;
        else return tool_usage(USAGE);
    }
    int status = tool_each_file("sort", a.word + a.at, a.count - a.at, load, NULL);
    const void **lines = tool_alloc(2 * count * sizeof *lines);
    if (status) { }                         /* part of the input is missing: print nothing that looks complete */
    else if (!lines) { tool_complain("sort", "input", E_NOMEM); status = 2; }
    else {
        size_t at = 0;
        for (size_t i = 0; i < count; i++) { lines[i] = all.at + at; at += 4 + size_of(lines[i]); }
        tool_sort(lines, lines + count, count, order, NULL);
        for (size_t i = 0; i < count && !tool_out.error; i++) {
            if (once && i && !order(lines[i - 1], lines[i], NULL)) continue;
            tool_put(&tool_out, (const char *)lines[i] + 4, size_of(lines[i]));
            tool_put(&tool_out, "\n", 1);
        }
    }
    tool_free(lines);
    tool_text_free(&all);
    return tool_done(status);
}
