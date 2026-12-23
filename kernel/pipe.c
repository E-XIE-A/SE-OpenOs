/* Pipes: a bounded queue of bytes between processes. One page holds the state and the data. */
#include "handle.h"

struct pipe {
    uint64_t owner;                         /* pid charged for the page; 0 = the kernel */
    unsigned readers, writers;              /* open handles on each end */
    size_t start, count;
    char data[];
};
#define CAPACITY (PAGE_SIZE - sizeof(struct pipe))
_Static_assert(CAPACITY >= HANDLE_IO_MAX, "one write must always fit");

/* A thread that waits here still holds its own handle, so the pipe cannot go away under it. */
static int64_t pipe_read(void *obj, char *buf, size_t n) {
    struct pipe *p = obj;
    uint64_t flags = irq_save();
    while (!p->count && p->writers && !process_killed()) thread_block(&p->readers);
    if (n > p->count) n = p->count;
    for (size_t i = 0; i < n; i++) buf[i] = p->data[(p->start + i) % CAPACITY];
    p->start = (p->start + n) % CAPACITY;
    p->count -= n;
    if (n) thread_wake(&p->writers);
    irq_restore(flags);
    return (int64_t)n;                      /* 0: no data and no writers */
}
/* Waits for room for all n bytes, so writes of up to HANDLE_IO_MAX bytes are never mixed up. */
static int64_t pipe_write(void *obj, const char *buf, size_t n) {
    struct pipe *p = obj;
    uint64_t flags = irq_save();
    while (p->readers && CAPACITY - p->count < n && !process_killed()) thread_block(&p->writers);
    int64_t rc = (int64_t)n;
    if (!p->readers || CAPACITY - p->count < n) rc = E_PIPE;    /* nobody reads, or we were killed */
    else {
        for (size_t i = 0; i < n; i++) p->data[(p->start + p->count + i) % CAPACITY] = buf[i];
        p->count += n;
        thread_wake(&p->readers);
    }
    irq_restore(flags);
    return rc;
}
static void change(struct pipe *p, unsigned *end, int by) {
    uint64_t flags = irq_save();
    *end += (unsigned)by;
    bool unused = !p->readers && !p->writers;
    if (!*end) { thread_wake(&p->readers); thread_wake(&p->writers); }  /* end of file, or E_PIPE */
    if (unused) {
        process_pipes(p->owner, -1);
        if (pmm_free(V2P((uintptr_t)p)) != PMM_OK) panic("pipe freed twice");
    }
    irq_restore(flags);
}
static void retain_read(void *obj)   { struct pipe *p = obj; change(p, &p->readers, 1); }
static void release_read(void *obj)  { struct pipe *p = obj; change(p, &p->readers, -1); }
static void retain_write(void *obj)  { struct pipe *p = obj; change(p, &p->writers, 1); }
static void release_write(void *obj) { struct pipe *p = obj; change(p, &p->writers, -1); }
static const struct handle_ops read_ops = { .read = pipe_read, .retain = retain_read, .release = release_read };
static const struct handle_ops write_ops = { .write = pipe_write, .retain = retain_write, .release = release_write };

int pipe_create(uint64_t owner, struct handle ends[2]) {
    int rc = process_pipes(owner, 1);
    if (rc) return rc;
    uint64_t pa = pmm_alloc();
    if (!pa) { process_pipes(owner, -1); return E_NOMEM; }
    struct pipe *p = (struct pipe *)P2V(pa);
    p->owner = owner;
    p->readers = p->writers = 1;
    ends[0] = (struct handle){ &read_ops, p };
    ends[1] = (struct handle){ &write_ops, p };
    return 0;
}
bool pipe_ready(const struct handle *h, bool *ready) {
    if (h->ops != &read_ops) return false;
    const struct pipe *p = h->obj;
    *ready = p->count || !p->writers;       /* the end can be read too */
    return true;
}
int64_t sys_pipe(struct process *p, uint64_t pid, uint64_t root, uint64_t out) {
    struct handle end[2];
    int32_t h[2];
    int rc = pipe_create(pid, end);
    if (rc) return rc;
    h[0] = handle_install(p, end[0].ops, end[0].obj);
    h[1] = h[0] < 0 ? E_LIMIT : handle_install(p, end[1].ops, end[1].obj);
    if (h[1] >= 0 && uvm_copy_out(root, out, h, sizeof h)) return 0;
    /* An end that got no handle is released directly; the others through their handle. */
    if (h[1] < 0) end[1].ops->release(end[1].obj); else handle_close(p, (uint64_t)h[1]);
    if (h[0] < 0) end[0].ops->release(end[0].obj); else handle_close(p, (uint64_t)h[0]);
    return h[1] < 0 ? E_LIMIT : E_FAULT;
}
