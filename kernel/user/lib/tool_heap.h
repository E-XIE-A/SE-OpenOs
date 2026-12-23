/* Allocate and free, on top of map and unmap.
 *
 * Memory comes in areas of whole pages. An area is a row of blocks, each with a checked header
 * and marker bytes after the part the program asked for. Free blocks are joined with their free
 * neighbours and filled with a pattern. A broken header, broken marker bytes, a pointer that was
 * never allocated, a second free or a write to freed memory ends the program with a message: it is
 * safer to stop than to go on with damaged data. */
#ifndef OPENOS_TOOL_HEAP_H
#define OPENOS_TOOL_HEAP_H
#include "tool_str.h"

#define TOOL_HEAP_STATUS 90                 /* exit status after damage */
#define TOOL_AREA_PAGES  4u
#define TOOL_FREED       0xdb
#define TOOL_MARK        0xa5
#define TOOL_MARK_MIN    8u

struct tool_block {
    size_t size, before;                    /* of this block and the one before it, headers included; before 0 = first */
    size_t want;                            /* bytes asked for; TOOL_IS_FREE and TOOL_IS_END are special */
    uint64_t check;
};
struct tool_links { struct tool_block *next, *last; };      /* in the body of a free block */
struct tool_area { struct tool_area *next, *last; size_t pages, reserved; };
#define TOOL_IS_FREE SIZE_MAX
#define TOOL_IS_END  (SIZE_MAX - 1)
#define TOOL_SMALLEST (sizeof(struct tool_block) + sizeof(struct tool_links))

static struct tool_heap {
    struct tool_block *free;
    struct tool_area *areas;
    size_t blocks, bytes, pages;            /* in use, asked for, mapped */
} tool_heap __attribute__((unused));

static inline __attribute__((noreturn)) void tool_exit(int status) {
    for (;;) syscall(SYS_EXIT, (uint64_t)status, 0);
}
static inline __attribute__((noreturn)) void tool_heap_stop(const char *why) {
    print("heap: ");
    print(why);
    print("; stopping\n");
    tool_exit(TOOL_HEAP_STATUS);
}
static inline uint64_t tool_block_sum(const struct tool_block *b) {
    uint64_t h = 0x9e3779b97f4a7c15u ^ (uintptr_t)b;
    h = (h ^ b->size) * 0xff51afd7ed558ccdu;
    h = (h ^ h >> 33 ^ b->before) * 0xc4ceb9fe1a85ec53u;
    h = (h ^ h >> 29 ^ b->want) * 0x9fb21c651e98df25u;
    return h ^ h >> 32;
}
static inline void tool_block_check(const struct tool_block *b) {
    if (b->check != tool_block_sum(b)) tool_heap_stop("a block header is damaged");
}
static inline void tool_block_set(struct tool_block *b, size_t size, size_t before, size_t want) {
    b->size = size;
    b->before = before;
    b->want = want;
    b->check = tool_block_sum(b);
}
static inline struct tool_block *tool_block_after(struct tool_block *b) { return (struct tool_block *)((char *)b + b->size); }
static inline struct tool_links *tool_block_links(struct tool_block *b) { return (struct tool_links *)(b + 1); }
static inline void tool_heap_unlink(struct tool_block *b) {
    struct tool_links *l = tool_block_links(b);
    if ((l->last ? tool_block_links(l->last)->next : tool_heap.free) != b || (l->next && tool_block_links(l->next)->last != b))
        tool_heap_stop("freed memory was changed");
    if (l->last) tool_block_links(l->last)->next = l->next; else tool_heap.free = l->next;
    if (l->next) tool_block_links(l->next)->last = l->last;
}
static inline void tool_heap_link(struct tool_block *b) {
    struct tool_links *l = tool_block_links(b);
    l->last = NULL;
    l->next = tool_heap.free;
    if (l->next) tool_block_links(l->next)->last = b;
    tool_heap.free = b;
}
static inline void tool_resize_before(struct tool_block *b) {   /* tell the next block how large this one is */
    struct tool_block *n = tool_block_after(b);
    tool_block_check(n);
    tool_block_set(n, n->size, b->size, n->want);
}
static inline bool tool_heap_grow(size_t need) {
    size_t extra = sizeof(struct tool_area) + sizeof(struct tool_block);
    if (need > SIZE_MAX - extra - USER_PAGE) return false;
    size_t pages = (need + extra + USER_PAGE - 1) / USER_PAGE;
    if (pages < TOOL_AREA_PAGES) pages = TOOL_AREA_PAGES;
    int64_t at = sys_map(pages);
    if (at < 0) {                           /* nearly out of memory: a smaller area may still fit */
        pages = (need + extra + USER_PAGE - 1) / USER_PAGE;
        if ((at = sys_map(pages)) < 0) return false;
    }
    struct tool_area *a = (struct tool_area *)(uintptr_t)at;
    a->next = tool_heap.areas;
    a->last = NULL;
    a->pages = pages;
    if (a->next) a->next->last = a;
    tool_heap.areas = a;
    tool_heap.pages += pages;
    struct tool_block *b = (struct tool_block *)(a + 1);
    tool_block_set(b, pages * USER_PAGE - extra, 0, TOOL_IS_FREE);
    tool_block_set(tool_block_after(b), sizeof *b, b->size, TOOL_IS_END);
    char *body = (char *)(b + 1);
    tool_fill(body + sizeof(struct tool_links), TOOL_FREED, b->size - TOOL_SMALLEST);
    tool_heap_link(b);
    return true;
}
/* NULL when there is no memory. The contents are not zeroed. */
static inline void *tool_alloc(size_t want) {
    if (want > SIZE_MAX / 2) return NULL;
    size_t size = (sizeof(struct tool_block) + want + TOOL_MARK_MIN + 15) & ~(size_t)15;
    if (size < TOOL_SMALLEST) size = TOOL_SMALLEST;
    struct tool_block *b = NULL;
    for (int tries = 0; !b && tries < 2; tries++) {
        for (b = tool_heap.free; b; b = tool_block_links(b)->next) {
            tool_block_check(b);
            if (b->want != TOOL_IS_FREE) tool_heap_stop("freed memory was changed");
            if (b->size >= size) break;
        }
        if (!b && (tries || !tool_heap_grow(size))) return NULL;
    }
    tool_heap_unlink(b);
    const uint8_t *body = (const uint8_t *)(b + 1);
    size_t whole = b->size, used = whole - size >= TOOL_SMALLEST ? size : whole;
    for (size_t i = sizeof(struct tool_links); i < used - sizeof *b; i++)
        if (body[i] != TOOL_FREED) tool_heap_stop("freed memory was changed");
    tool_block_set(b, used, b->before, want);
    if (used < whole) {
        struct tool_block *rest = tool_block_after(b);
        for (size_t i = 0; i < TOOL_SMALLEST; i++) if (((uint8_t *)rest)[i] != TOOL_FREED) tool_heap_stop("freed memory was changed");
        tool_block_set(rest, whole - used, used, TOOL_IS_FREE);
        tool_heap_link(rest);
        tool_resize_before(rest);
    }
    tool_fill((char *)(b + 1) + want, TOOL_MARK, used - sizeof *b - want);
    tool_heap.blocks++;
    tool_heap.bytes += want;
    return b + 1;
}
/* The block of a pointer from tool_alloc, after every check. */
static inline struct tool_block *tool_block_of(void *p) {
    struct tool_area *a = tool_heap.areas;
    uintptr_t at = (uintptr_t)p;
    while (a && (at < (uintptr_t)(a + 1) + sizeof(struct tool_block) || at >= (uintptr_t)a + a->pages * USER_PAGE)) a = a->next;
    if (!a || at % 16) tool_heap_stop("not a pointer from tool_alloc");
    struct tool_block *b = (struct tool_block *)p - 1;
    tool_block_check(b);
    if (b->want == TOOL_IS_FREE) tool_heap_stop("freed twice");
    if (b->want == TOOL_IS_END) tool_heap_stop("not a pointer from tool_alloc");
    const uint8_t *body = p;
    for (size_t i = b->want; i < b->size - sizeof *b; i++)
        if (body[i] != TOOL_MARK) tool_heap_stop("something was written past the end of a block");
    return b;
}
static inline void tool_free(void *p) {
    if (!p) return;
    struct tool_block *b = tool_block_of(p), *near = tool_block_after(b);
    tool_heap.blocks--;
    tool_heap.bytes -= b->want;
    size_t size = b->size;
    tool_block_check(near);
    tool_fill(p, TOOL_FREED, size - sizeof *b);
    if (near->want == TOOL_IS_FREE) {
        tool_heap_unlink(near);
        size += near->size;
        tool_fill(near, TOOL_FREED, TOOL_SMALLEST);
    }
    if (b->before) {
        near = (struct tool_block *)((char *)b - b->before);
        tool_block_check(near);
        if (near->want == TOOL_IS_FREE) {
            tool_heap_unlink(near);
            size += near->size;
            tool_fill(b, TOOL_FREED, sizeof *b);
            tool_fill(near + 1, TOOL_FREED, sizeof(struct tool_links));
            b = near;
        }
    }
    tool_block_set(b, size, b->before, TOOL_IS_FREE);
    near = tool_block_after(b);
    if (!b->before && near->want == TOOL_IS_END) {              /* the whole area is free */
        struct tool_area *a = (struct tool_area *)b - 1;
        if (a->next || a->last || a->pages > TOOL_AREA_PAGES) { /* but keep one small area */
            if (a->last) a->last->next = a->next; else tool_heap.areas = a->next;
            if (a->next) a->next->last = a->last;
            tool_heap.pages -= a->pages;
            if (sys_unmap((int64_t)(uintptr_t)a, a->pages)) tool_heap_stop("an area cannot be returned");
            return;
        }
    }
    tool_heap_link(b);
    tool_resize_before(b);
}
/* Keeps the contents. On failure the old block stays as it was. */
static inline void *tool_resize(void *p, size_t want) {
    if (!p) return tool_alloc(want);
    size_t old = tool_block_of(p)->want;
    void *q = tool_alloc(want);
    if (!q) return NULL;
    tool_move(q, p, old < want ? old : want);
    tool_free(p);
    return q;
}
/* Looks at every block. For tests, or when a program behaves strangely. */
static inline void tool_heap_check(void) {
    size_t blocks = 0, bytes = 0, unused = 0, listed = 0, pages = 0;
    for (struct tool_area *a = tool_heap.areas; a; a = a->next) {
        struct tool_block *b = (struct tool_block *)(a + 1);
        size_t before = 0;
        pages += a->pages;
        for (;; before = b->size, b = tool_block_after(b)) {
            tool_block_check(b);
            if (b->before != before) tool_heap_stop("blocks do not follow each other");
            if (b->want == TOOL_IS_END) break;
            if (b->want == TOOL_IS_FREE) { unused++; continue; }
            tool_block_of(b + 1);
            blocks++;
            bytes += b->want;
        }
        if ((uintptr_t)(b + 1) != (uintptr_t)a + a->pages * USER_PAGE) tool_heap_stop("blocks do not follow each other");
    }
    for (struct tool_block *b = tool_heap.free; b; b = tool_block_links(b)->next)
        if (++listed > unused) break;
    if (blocks != tool_heap.blocks || bytes != tool_heap.bytes || listed != unused || pages != tool_heap.pages) tool_heap_stop("the counts are wrong");
}
#endif
