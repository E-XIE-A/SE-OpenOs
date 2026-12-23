/* Handles: how a process refers to anything it can read or write.
 * 0 is standard input and 1 is standard output; children inherit both. */
#ifndef SE_OPENOS_HANDLE_H
#define SE_OPENOS_HANDLE_H
#include "kernel.h"

#define MAX_HANDLES 8
/* buf is always kernel memory, at most HANDLE_IO_MAX bytes. All may block, except retain.
 * read returns 0 at the end; both return a negative error on failure. NULL = not supported. */
struct handle_ops {
    int64_t (*read)(void *obj, char *buf, size_t n);
    int64_t (*write)(void *obj, const char *buf, size_t n);
    void (*retain)(void *obj);              /* a second handle now refers to obj */
    void (*release)(void *obj);             /* one handle has gone */
};
struct handle { const struct handle_ops *ops; void *obj; };
#define HANDLE_IO_MAX 512

extern const struct handle_ops console_ops;
struct handle *process_handles(struct process *p);          /* proc.c: array of MAX_HANDLES */
int handle_install(struct process *p, const struct handle_ops *ops, void *obj);   /* takes over one reference; E_LIMIT if full */
struct handle *handle_get(struct process *p, uint64_t h);   /* NULL if not open */
int handle_close(struct process *p, uint64_t h);
void handle_close_all(struct process *p);
void handle_inherit(struct process *child, struct process *parent, uint64_t in, uint64_t out);  /* parent NULL = console; ~0 = same */
int64_t console_in(void *obj, char *buf, size_t n);                     /* input.c */
int pipe_create(uint64_t owner, struct handle ends[2]);                 /* pipe.c: read end, write end */
bool pipe_ready(const struct handle *h, bool *ready);                   /* false: not the reading end of a pipe */
int64_t sys_pipe(struct process *p, uint64_t pid, uint64_t root, uint64_t out);
#endif
