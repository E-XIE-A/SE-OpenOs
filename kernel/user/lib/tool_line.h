/* Lines and whole files of any length, as far as memory allows. */
#ifndef OPENOS_TOOL_LINE_H
#define OPENOS_TOOL_LINE_H
#include "tool_heap.h"
#include "tool_io.h"

/* A buffer that grows by doubling, or by less when memory is short. The capacity never shrinks. */
static inline bool tool_reserve(void **p, size_t *room, size_t need) {
    if (need <= *room) return true;
    if (need > SIZE_MAX / 4) return false;
    /* Growing by only a few bytes each time would take for ever, so below 4 KiB it is time to give up. */
    for (size_t more = need < 64 ? 64 : need; more >= (need < 4096 ? 1 : 4096); more /= 2) {
        void *q = tool_resize(*p, need + more);
        if (!q) continue;
        *p = q;
        *room = need + more;
        return true;
    }
    return false;
}
struct tool_text { char *at; size_t n, room; bool ended; };     /* start with zeros; ended: the line had a line end */

static inline bool tool_text_add(struct tool_text *t, const char *p, size_t n) {
    if (n > SIZE_MAX - t->n || !tool_reserve((void **)&t->at, &t->room, t->n + n)) return false;
    tool_move(t->at + t->n, p, n);
    t->n += n;
    return true;
}
static inline void tool_text_free(struct tool_text *t) {
    tool_free(t->at);
    *t = (struct tool_text){0};
}
/* Replaces t by the next line, without its line end: 1, 0 at the end, or an error. */
static inline int64_t tool_line(struct tool_reader *r, struct tool_text *t) {
    t->n = 0;
    t->ended = false;
    while (!t->ended && tool_fill_reader(r)) {
        size_t from = r->at;
        while (r->at < r->have && r->buf[r->at] != '\n') r->at++;
        if (!tool_text_add(t, r->buf + from, r->at - from)) return E_NOMEM;
        if (r->at < r->have) { r->at++; t->ended = true; }
    }
    return r->error ? r->error : t->ended || t->n;
}
/* Adds everything that is left to t. */
static inline int64_t tool_rest(struct tool_reader *r, struct tool_text *t) {
    for (; tool_fill_reader(r); r->at = r->have) if (!tool_text_add(t, r->buf + r->at, r->have - r->at)) return E_NOMEM;
    return r->error;
}
/* Runs one function on every file that is named, or on standard input if none is.
 * The function returns 0, 1 to stop, or an error, which is reported. Exit status 0 or 2. */
typedef int64_t tool_on_file(struct tool_reader *r, const char *name, void *context);
static inline int tool_each_file(const char *program, char *const *names, int count, tool_on_file *run, void *context) {
    static struct tool_reader r;
    int status = 0;
    if (!count) {
        int64_t rc = run(tool_reader_init(&r, 0), NULL, context);
        if (rc < 0) { tool_complain(program, "input", rc); return 2; }
        return 0;
    }
    for (int i = 0; i < count; i++) {
        int64_t h = sys_open(names[i], OPEN_READ), rc = h;
        if (h >= 0) {
            rc = run(tool_reader_init(&r, h), names[i], context);
            sys_close(h);
        }
        if (rc < 0) { tool_complain(program, names[i], rc); status = 2; }
        if (rc > 0 || tool_out.error) break;
    }
    return status;
}
static inline int tool_usage(const char *text) {
    tool_printf("usage: %s\n", text);
    return tool_done(2);
}
#endif
