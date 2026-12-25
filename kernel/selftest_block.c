/* The fast ways to copy, fill, compare and sum (block.h, fs.c, app_window.c) against the simplest way to do
 * the same: at every place in memory they treat differently, with watched bytes around. */
#include "app.h"
#include "block.h"
#include "fs.h"

#define ROOM 224u
static uint8_t from[ROOM], to[ROOM];
static unsigned longer(unsigned n) { return n < 72 ? n + 1 : n + 13; }
static void prepare(void) { for (unsigned i = 0; i < ROOM; i++) { from[i] = (uint8_t)(i * 37 + 11); to[i] = 0xee; } }

static bool copies(void) {
    for (unsigned a = 0; a < 9; a++) for (unsigned b = 0; b < 9; b++) for (unsigned n = 0; n <= 200; n = longer(n)) {
        prepare();
        block_copy(to + 8 + a, from + b, n);
        for (unsigned i = 0; i < ROOM; i++) if (to[i] != (i >= 8 + a && i < 8 + a + n ? from[b + i - 8 - a] : 0xee)) return false;
    }
    return true;
}
static bool fills(void) {
    for (unsigned a = 0; a < 9; a++) for (unsigned n = 0; n <= 200; n = longer(n)) {
        prepare();
        block_fill(to + 8 + a, 0x5a, n);
        for (unsigned i = 0; i < ROOM; i++) if (to[i] != (i >= 8 + a && i < 8 + a + n ? 0x5a : 0xee)) return false;
    }
    static uint32_t row[64];
    for (unsigned a = 0; a < 3; a++) for (unsigned n = 0; n <= 56; n++) {
        for (unsigned i = 0; i < 64; i++) row[i] = 7;
        block_points(row + 2 + a, 0x123456, n);
        for (unsigned i = 0; i < 64; i++) if (row[i] != (i >= 2 + a && i < 2 + a + n ? 0x123456 : 7)) return false;
    }
    return true;
}
/* A row of a window: the same picture, or one with a few other points. The highest byte is never taken over. */
static bool rows(void) {
    static uint32_t old[48], new[48];
    uint32_t dice = 0x2545f491;
    for (int round = 0; round < 6000; round++) {
        int a = round & 1, b = round >> 1 & 1, n = (int)(dice >> 8 & 31) + 12, want_first = 1000, want_last = -1, first = 1000, last = -1;
        for (int i = 0; i < 48; i++) old[i] = new[i] = (uint32_t)i * 0x010203;
        for (int i = 0; i < n; i++) new[b + i] = old[a + i] | dice << 24;
        for (int k = round >> 2 & 3; k > 0; k--) {
            dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5;
            int at = (int)(dice >> 4) % n;
            new[b + at] ^= 1u << (dice & 31);           /* one bit; from 24 on it does not count */
        }
        for (int i = 0; i < n; i++) if ((new[b + i] ^ old[a + i]) & 0xffffff) { if (want_last < 0) want_first = 5 + i; want_last = 5 + i; }
        app_take_points(old + a, new + b, 5, n, &first, &last);
        for (int i = 0; i < 48; i++) if (old[i] != (i >= a && i < a + n ? new[b + i - a] & 0xffffff : (uint32_t)i * 0x010203)) return false;
        if (first != want_first || last != want_last) return false;
    }
    return true;
}
void selftest_block(void (*check)(bool ok, const char *name)) {
    check(copies(), "blocks: every copy, from every place to every place, is right and stays in its room");
    check(fills(), "blocks: every fill is right and stays in its room");
    check(rows(), "blocks: a window takes over exactly the points that changed");
    check(crc32_agrees(), "blocks: the processor's checksum is the same as the table's");
}
