/* Host test for kernel/gfx.c with extreme coordinates (Linux). From the project root:
 *   gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -Ikernel tests/fuzz_gfx.c kernel/gfx.c kernel/font.c -o /tmp/fuzz_gfx
 *   /tmp/fuzz_gfx
 * Every picture is its own heap block, so one pixel outside it stops the run. The result is also
 * compared with a slow drawing that asks "is this pixel in the shape?" for each pixel in turn.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfx.h"

static uint32_t seed = 1;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static int coord(void) {                    /* mostly near the picture, often absurd */
    static const int odd[] = { INT_MIN, INT_MIN + 1, INT_MAX, INT_MAX - 1, 0, -1, 1, 1 << 30, -(1 << 30), LINE_LIMIT, -LINE_LIMIT - 1, 65536 };
    switch (rnd() % 4) {
    case 0: return odd[rnd() % (sizeof odd / sizeof *odd)];
    case 1: return (int)rnd();
    default: return (int)(rnd() % 160) - 50;
    }
}
static struct rect box(void) { return (struct rect){ coord(), coord(), coord(), coord() }; }
static bool in(struct rect r, int64_t x, int64_t y) {
    return r.w > 0 && r.h > 0 && x >= r.x && y >= r.y && x < (int64_t)r.x + r.w && y < (int64_t)r.y + r.h;
}
#define FAIL(...) do { printf("FAIL: " __VA_ARGS__); printf(" (round %d)\n", k); return 1; } while (0)

static int near_line(void) {                /* clipping a line must not move the part that stays */
    static uint32_t big[400 * 400], small[60 * 50];
    for (int k = 0; k < 20000; k++) {
        struct surface a, b;
        gfx_surface(&a, big, 400, 400, 400, NULL);
        gfx_surface(&b, small, 60, 50, 60, NULL);
        memset(big, 0, sizeof big);
        memset(small, 0, sizeof small);
        int p[4];
        for (int i = 0; i < 4; i++) p[i] = (int)(rnd() % 400);
        gfx_line(&a, p[0], p[1], p[2], p[3], 7);
        gfx_line(&b, p[0] - 170, p[1] - 180, p[2] - 170, p[3] - 180, 7);
        if (a.px[p[1] * 400 + p[0]] != 7 || a.px[p[3] * 400 + p[2]] != 7) FAIL("an end of a line is missing");
        for (int y = 0; y < 50; y++) for (int x = 0; x < 60; x++)
            if (small[y * 60 + x] != big[(y + 180) * 400 + x + 170]) FAIL("a clipped line differs at %d,%d", x, y);
    }
    return 0;
}

int main(void) {
    long drawn = 0;
    if (near_line()) return 1;
    for (int k = 0; k < 400000; k++) {
        int w = 1 + (int)(rnd() % 40), h = 1 + (int)(rnd() % 40), stride = w + (int)(rnd() % 3);
        size_t bytes = (size_t)(stride * (h - 1) + w) * 4;      /* nothing after the last pixel */
        uint32_t *px = malloc(bytes), *was = malloc(bytes), *from = malloc((size_t)w * (size_t)h * 4);
        for (size_t i = 0; i < bytes / 4; i++) was[i] = px[i] = rnd() & 0xffffff;
        for (int i = 0; i < w * h; i++) from[i] = rnd() & 0xffffff;
        struct dirty dirty = { 0 };
        struct surface s, src;
        gfx_surface(&s, px, w, h, stride, &dirty);
        gfx_surface(&src, from, w, h, w, NULL);
        struct rect clip = { 0, 0, w, h };
        if (rnd() % 2) { clip = box(); gfx_clip(&s, clip); }
        struct rect r = box(), t = box();
        int x = coord(), y = coord(), scale = coord();
        uint32_t color = rnd() & 0xffffff;
        int what = (int)(rnd() % 7);
        if (what == 0) gfx_fill(&s, r, color);
        if (what == 1) gfx_blend(&s, r, color, rnd() % 300);
        if (what == 2) gfx_line(&s, r.x, r.y, r.w, r.h, color);
        if (what == 3) gfx_round(&s, r, x, color);
        if (what == 4) gfx_blit(&s, x, y, &src, t);
        if (what == 5) gfx_text(&s, x, y, "SE\x01\xff~", color, scale);
        if (what == 6) gfx_glyph(&s, x, y, (char)rnd(), color, scale);
        if (dirty.n > DIRTY_MAX) FAIL("too many changed areas");
        for (int i = 0; i < dirty.n; i++) {
            struct rect d = dirty.r[i];
            if (d.x < 0 || d.y < 0 || d.w <= 0 || d.h <= 0 || d.x + d.w > w || d.y + d.h > h) FAIL("a changed area leaves the picture");
        }
        for (int j = 0; j < h; j++) for (int i = 0; i < stride && j * stride + i < (int)(bytes / 4); i++) {
            uint32_t now = px[j * stride + i], old = was[j * stride + i];
            bool may = i < w && in(clip, i, j), reported = false;
            for (int d = 0; d < dirty.n; d++) reported |= in(dirty.r[d], i, j);
            if (now != old && (!may || !reported)) FAIL("shape %d changed %d,%d, which is %s", what, i, j, may ? "not reported" : "clipped");
            if (what == 0 && now != (may && in(r, i, j) ? color : old)) FAIL("fill is wrong at %d,%d", i, j);
            if (what == 3 && now != old && !in(r, i, j)) FAIL("rounded box leaves its box at %d,%d", i, j);
            if (what == 4) {
                int64_t sx = (int64_t)i - x + t.x, sy = (int64_t)j - y + t.y;
                bool hit = may && in(t, sx, sy) && sx >= 0 && sy >= 0 && sx < w && sy < h;
                if (now != (hit ? from[sy * w + sx] : old)) FAIL("copy is wrong at %d,%d", i, j);
            }
            drawn += now != old;
        }
        free(px);
        free(was);
        free(from);
    }
    if (drawn < 100000) { printf("FAIL: only %ld pixels were ever drawn\n", drawn); return 1; }
    printf("gfx: 400000 shapes and 20000 lines, %ld pixels changed, none out of place\n", drawn);
    return 0;
}
