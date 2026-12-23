/* Per-process handle tables. Only the owning process changes its own table. */
#include "file.h"

static int64_t console_out(void *obj, const char *buf, size_t n) {
    (void)obj;
    console_write(buf, n);
    return (int64_t)n;
}
const struct handle_ops console_ops = { .read = console_in, .write = console_out };

struct handle *handle_get(struct process *p, uint64_t h) {
    struct handle *t = process_handles(p);
    return h < MAX_HANDLES && t[h].ops ? &t[h] : NULL;
}
int handle_install(struct process *p, const struct handle_ops *ops, void *obj) {
    struct handle *t = process_handles(p);
    for (int i = 0; i < MAX_HANDLES; i++)
        if (!t[i].ops) { t[i] = (struct handle){ ops, obj }; return i; }
    return E_LIMIT;
}
int handle_close(struct process *p, uint64_t h) {
    struct handle *slot = handle_get(p, h);
    if (!slot) return E_BADH;
    struct handle old = *slot;
    *slot = (struct handle){ 0 };
    if (old.ops->release) old.ops->release(old.obj);
    return old.ops == &file_ops && !storage_ready() ? E_IO : 0;     /* closed, but the contents may be lost */
}
void handle_close_all(struct process *p) {
    for (uint64_t i = 0; i < MAX_HANDLES; i++) handle_close(p, i);
}
void handle_inherit(struct process *child, struct process *parent, uint64_t in, uint64_t out) {
    struct handle *to = process_handles(child);
    for (int i = 0; i < 2; i++) {
        uint64_t from = i ? out : in;
        if (from == ~0UL) from = (uint64_t)i;
        struct handle *h = parent ? handle_get(parent, from) : NULL;
        to[i] = h ? *h : parent ? (struct handle){ 0 } : (struct handle){ &console_ops, NULL };
        if (to[i].ops && to[i].ops->retain) to[i].ops->retain(to[i].obj);
    }
}
