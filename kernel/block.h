/* Copying and filling in large steps. Pictures, pages and disk blocks all go through here, and an
 * emulator pays for every single instruction: 64 bytes in a round instead of one make a window open
 * several times sooner. A step only uses addresses that are multiples of its own size, so this also
 * works on a screen that the processor treats as a device. Shared by the kernel and the programs. */
#ifndef SE_OPENOS_BLOCK_H
#define SE_OPENOS_BLOCK_H
#include <stddef.h>
#include <stdint.h>

typedef uint64_t __attribute__((may_alias)) block_eight;
typedef uint32_t __attribute__((may_alias)) block_four;

/* The two places must not overlap. */
static inline void block_copy(void *to, const void *from, size_t n) {
    uint8_t *d = (uint8_t *)to;
    const uint8_t *s = (const uint8_t *)from;
    uintptr_t apart = (uintptr_t)d ^ (uintptr_t)s;
    if (n >= 16 && !(apart & 7)) {
        for (; (uintptr_t)d & 7; n--) *d++ = *s++;
        for (; n >= 64; n -= 64, d += 64, s += 64) {
            const block_eight *f = (const block_eight *)(const void *)s;
            block_eight *t = (block_eight *)(void *)d;
            uint64_t a = f[0], b = f[1], c = f[2], e = f[3], g = f[4], h = f[5], i = f[6], j = f[7];
            t[0] = a; t[1] = b; t[2] = c; t[3] = e; t[4] = g; t[5] = h; t[6] = i; t[7] = j;
        }
        for (; n >= 8; n -= 8, d += 8, s += 8) *(block_eight *)(void *)d = *(const block_eight *)(const void *)s;
    } else if (n >= 16 && !(apart & 3)) {   /* pictures, one point to the side of each other */
        for (; (uintptr_t)d & 3; n--) *d++ = *s++;
        for (; n >= 32; n -= 32, d += 32, s += 32) {
            const block_four *f = (const block_four *)(const void *)s;
            block_four *t = (block_four *)(void *)d;
            uint32_t a = f[0], b = f[1], c = f[2], e = f[3], g = f[4], h = f[5], i = f[6], j = f[7];
            t[0] = a; t[1] = b; t[2] = c; t[3] = e; t[4] = g; t[5] = h; t[6] = i; t[7] = j;
        }
        for (; n >= 4; n -= 4, d += 4, s += 4) *(block_four *)(void *)d = *(const block_four *)(const void *)s;
    }
    while (n--) *d++ = *s++;
}
static inline void block_fill(void *to, uint8_t value, size_t n) {
    uint8_t *d = (uint8_t *)to;
    uint64_t word = 0x0101010101010101UL * value;
    if (n >= 16) {
        for (; (uintptr_t)d & 7; n--) *d++ = value;
        for (; n >= 64; n -= 64, d += 64) {
            block_eight *t = (block_eight *)(void *)d;
            t[0] = word; t[1] = word; t[2] = word; t[3] = word; t[4] = word; t[5] = word; t[6] = word; t[7] = word;
        }
        for (; n >= 8; n -= 8, d += 8) *(block_eight *)(void *)d = word;
    }
    while (n--) *d++ = value;
}
/* A row of a picture: count points of one colour. */
static inline void block_points(uint32_t *to, uint32_t colour, size_t count) {
    uint64_t word = (uint64_t)colour << 32 | colour;
    if (count && (uintptr_t)to & 4) { *to++ = colour; count--; }
    for (; count >= 16; count -= 16, to += 16) {
        block_eight *t = (block_eight *)(void *)to;
        t[0] = word; t[1] = word; t[2] = word; t[3] = word; t[4] = word; t[5] = word; t[6] = word; t[7] = word;
    }
    for (; count; count--) *to++ = colour;
}
#endif
