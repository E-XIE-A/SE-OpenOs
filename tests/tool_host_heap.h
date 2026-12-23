/* Replaces kernel/user/lib/tool_heap.h when programs are tested on Linux: with malloc, the memory
 * checker sees every block. The real heap has its own tests (tooltest). */
#ifndef OPENOS_TOOL_HEAP_H
#define OPENOS_TOOL_HEAP_H
#include <stdlib.h>
#include "tool_str.h"
bool host_memory_fails(void);                /* counts like a system call */
static inline void *tool_alloc(size_t n) { return n > 3u << 20 || host_memory_fails() ? NULL : malloc(n); }
static inline void tool_free(void *p) { free(p); }
static inline void *tool_resize(void *p, size_t n) { return n > 3u << 20 || host_memory_fails() ? NULL : realloc(p, n); }
#endif
