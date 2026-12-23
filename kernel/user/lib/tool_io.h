/* Buffered output and input. Messages about errors also go to standard output: a program has
 * no separate handle for them. */
#ifndef OPENOS_TOOL_IO_H
#define OPENOS_TOOL_IO_H
#include "tool_fmt.h"

struct tool_writer { int64_t handle, error; size_t used; char buf[1024]; };
static struct tool_writer tool_out __attribute__((unused)) = { .handle = 1 };

static inline bool tool_flush(struct tool_writer *w) {      /* false once anything has failed */
    size_t done = 0;
    while (!w->error && done < w->used) {
        int64_t n = sys_hwrite(w->handle, w->buf + done, w->used - done);
        if (n > 0) done += (size_t)n; else w->error = n ? n : E_IO;
    }
    w->used = 0;
    return !w->error;
}
static inline void tool_put(struct tool_writer *w, const char *p, size_t n) {
    while (n && !w->error) {
        size_t part = sizeof w->buf - w->used < n ? sizeof w->buf - w->used : n;
        tool_move(w->buf + w->used, p, part);
        w->used += part;
        p += part;
        n -= part;
        if (w->used == sizeof w->buf) tool_flush(w);
    }
}
static inline void tool_put_sink(void *to, const char *p, size_t n) { tool_put(to, p, n); }
static inline __attribute__((format(printf, 2, 3))) void tool_fprintf(struct tool_writer *w, const char *f, ...) {
    va_list args;
    struct tool_sink s = { tool_put_sink, w, 0 };
    va_start(args, f);
    tool_format_to(&s, f, &args);
    va_end(args);
}
#define tool_printf(...) tool_fprintf(&tool_out, __VA_ARGS__)
/* "program: name: reason", for names from outside: odd characters are shown as '?'. */
static inline void tool_complain(const char *program, const char *name, int64_t rc) {
    tool_printf("%s: ", program);
    for (; *name; name++) tool_put(&tool_out, *name >= 32 && *name < 127 ? name : "?", 1);
    tool_printf(": %s\n", tool_error(rc));
}
/* Call this last. If nobody wants the rest of the output, that is fine: "find / | head". */
static inline int tool_done(int status) {
    if (tool_flush(&tool_out) || tool_out.error == E_PIPE) return status;
    print("cannot write: ");                                /* this may fail too; the status still tells */
    print(tool_error(tool_out.error));
    print("\n");
    return status ? status : 1;
}

struct tool_reader { int64_t handle, error; size_t at, have; bool end; char buf[512]; };
static inline struct tool_reader *tool_reader_init(struct tool_reader *r, int64_t handle) {
    r->handle = handle;
    r->error = 0;
    r->at = r->have = 0;
    r->end = false;
    return r;
}
static inline bool tool_fill_reader(struct tool_reader *r) {    /* false at the end or after an error */
    if (r->at < r->have) return true;
    if (r->end) return false;
    int64_t n = sys_read(r->handle, r->buf, sizeof r->buf);
    if (n <= 0) { r->end = true; r->error = n; return false; }
    r->at = 0;
    r->have = (size_t)n;
    return true;
}
static inline int tool_getc(struct tool_reader *r) { return tool_fill_reader(r) ? (uint8_t)r->buf[r->at++] : -1; }
/* One typed answer without its line end; what does not fit is dropped. False at the end of input. */
static inline bool tool_ask(struct tool_reader *r, char *line, size_t size) {
    size_t n = 0;
    int c;
    tool_flush(&tool_out);
    while ((c = tool_getc(r)) >= 0 && c != '\n') if (n < size - 1) line[n++] = (char)c;
    line[n] = '\0';
    return c >= 0 || n;
}
#endif
