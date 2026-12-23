/* Self-tests for drawing, the terminal and the keyboard. They need no screen. */
#include "screen.h"

#define SIDE  24                            /* a small picture... */
#define FENCE 16                            /* ...with guard pixels on every side */
#define SPAN  (SIDE + 2 * FENCE)
#define UNTOUCHED 0x5a5a5a5au
static uint32_t canvas[SPAN * SPAN], other[SIDE * SIDE];
static struct dirty dirty;

static struct surface fresh(void) {
    struct surface s;
    for (int i = 0; i < SPAN * SPAN; i++) canvas[i] = UNTOUCHED;
    dirty.n = 0;
    gfx_surface(&s, canvas + FENCE * SPAN + FENCE, SIDE, SIDE, SPAN, &dirty);
    return s;
}
static bool in(struct rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
/* Count changed pixels. False if one lies outside allowed, or was not reported as dirty. */
static bool changed(struct rect allowed, int *count) {
    *count = 0;
    for (int i = 0; i < SPAN * SPAN; i++) {
        if (canvas[i] == UNTOUCHED) continue;
        int x = i % SPAN - FENCE, y = i / SPAN - FENCE;
        bool reported = false;
        for (int d = 0; d < dirty.n; d++) reported |= in(dirty.r[d], x, y);
        if (!in(allowed, x, y) || !reported) return false;
        ++*count;
    }
    return true;
}

static void test_drawing(void (*check)(bool, const char *)) {
    const struct rect all = { 0, 0, SIDE, SIDE };
    static const int edge[] = { -2147483647 - 1, -2147483647, -SIDE - 1, -1, 0, 1, SIDE - 1, SIDE, 2147483647 };
    const int n = sizeof edge / sizeof *edge;
    bool ok = true;
    int count;
    struct surface s, src;
    gfx_surface(&src, other, SIDE, SIDE, SIDE, NULL);
    for (int a = 0; a < n; a++) for (int b = 0; b < n; b++) for (int c = 0; c < n; c++) for (int what = 0; what < 6 && ok; what++) {
        struct rect r = { edge[a], edge[b], edge[c], edge[(a + b + c) % n] };
        s = fresh();
        if ((a + b) & 1) gfx_clip(&s, (struct rect){ edge[(a + what) % n], edge[(c + what) % n], 2147483647, 2147483647 });
        if (what == 0) gfx_fill(&s, r, 1);
        if (what == 1) gfx_blend(&s, r, 1, 200);
        if (what == 2) gfx_line(&s, r.x, r.y, r.w, r.h, 1);
        if (what == 3) gfx_round(&s, r, 9, 1);
        if (what == 4) gfx_blit(&s, r.x, r.y, &src, (struct rect){ r.w, r.h, r.x, r.y });
        if (what == 5) gfx_text(&s, r.x, r.y, "Ag", 1, 1 + c % 3);
        ok = changed(all, &count);
    }
    check(ok, "screen: extreme coordinates never draw outside the picture");

    s = fresh();
    gfx_clip(&s, (struct rect){ 10, 10, 5, 5 });
    gfx_fill(&s, all, 1);
    gfx_text(&s, 4, 4, "MMMM", 2, 2);
    gfx_line(&s, 0, 0, SIDE, SIDE, 3);
    ok = changed((struct rect){ 10, 10, 5, 5 }, &count) && count == 25;
    s = fresh();
    gfx_fill(&s, (struct rect){ -10, -10, 12, 13 }, 1);
    ok = ok && changed((struct rect){ 0, 0, 2, 3 }, &count) && count == 6;
    s = fresh();
    gfx_line(&s, -2147483647, 7, 2147483647, 7, 1);
    ok = ok && changed((struct rect){ 0, 7, SIDE, 1 }, &count) && count == SIDE;
    check(ok, "screen: shapes are clipped to exactly the right pixels");

    s = fresh();
    gfx_fill(&s, all, 0x204060);
    gfx_blend(&s, all, 0xe0c0a0, 0);
    ok = s.px[0] == 0x204060;
    gfx_blend(&s, all, 0xe0c0a0, 128);
    ok = ok && s.px[SPAN + 1] == 0x808080;
    gfx_blend(&s, all, 0xe0c0a0, 255);
    check(ok && s.px[5] == 0xe0c0a0, "screen: blending is exact at none, half and full");

    s = fresh();
    ok = true;
    for (int i = 0; i < 40; i++) gfx_fill(&s, (struct rect){ i * 7 % SIDE, i * 11 % SIDE, 1, 1 }, 1);     /* more than the list holds */
    ok = changed(all, &count) && dirty.n <= DIRTY_MAX;
    struct surface front;
    gfx_surface(&front, other, SIDE, SIDE, SIDE, NULL);
    gfx_fill(&front, all, UNTOUCHED);
    gfx_present(&front, &s);
    for (int i = 0; i < SIDE * SIDE; i++) ok = ok && other[i] == s.px[i / SIDE * SPAN + i % SIDE];
    check(ok && dirty.n == 0, "screen: every change reaches the front, then the list is empty");
}

static bool row_is(struct term *t, int row, const char *text) {
    struct cell c[TERM_COLS];
    term_row(t, row, c);
    for (int i = 0; i < t->cols; i++) if (c[i].ch != (*text ? (uint8_t)*text++ : ' ')) return false;
    return !*text;
}
static void type(struct term *t, const char *s) { while (*s) term_putc(t, *s++); }

static void test_terminal(void (*check)(bool, const char *)) {
    static struct cell cells[10 * 8 + 2];
    static bool wrapped[8];
    static struct term t;
    struct cell *grid = cells + 1;
    cells[0].ch = cells[10 * 8 + 1].ch = 77;
    term_init(&t, grid, wrapped, 10, 3, 8);
    type(&t, "ab\tc\nx\ry");
    bool ok = row_is(&t, 0, "ab      c") && row_is(&t, 1, "y") && row_is(&t, 2, "");
    term_init(&t, grid, wrapped, 10, 3, 8);
    type(&t, "0123456789");
    ok = ok && row_is(&t, 1, "");           /* a full row does not scroll until it must */
    type(&t, "AB\b \b\b \b\b \bZ");
    ok = ok && row_is(&t, 0, "012345678Z") && row_is(&t, 1, "");
    term_putc(&t, '\x1b');
    term_putc(&t, (char)200);
    check(ok && row_is(&t, 1, "\x3f?"), "terminal: tabs, long lines, backspace and odd bytes behave");

    term_init(&t, grid, wrapped, 10, 3, 8);
    for (int i = 0; i < 50; i++) { type(&t, "line "); term_putc(&t, (char)('0' + i / 10)); term_putc(&t, (char)('0' + i % 10)); if (i < 49) term_putc(&t, '\n'); }
    ok = row_is(&t, 0, "line 47") && row_is(&t, 2, "line 49");
    term_scroll(&t, 2);
    ok = ok && row_is(&t, 0, "line 45");
    type(&t, "\nmore");                     /* the view stays put while new lines arrive */
    ok = ok && row_is(&t, 0, "line 45");
    term_scroll(&t, 2147483647);
    ok = ok && t.back == 5 && row_is(&t, 0, "line 43");
    for (int i = 0; i < 20; i++) type(&t, "\nq");
    ok = ok && t.back == 5 && row_is(&t, 0, "q");
    term_scroll(&t, -2147483647);
    ok = ok && t.back == 0 && row_is(&t, 2, "q");
    check(ok && cells[0].ch == 77 && cells[10 * 8 + 1].ch == 77, "terminal: history scrolls, holds still and stops at its end");

    uint64_t flags = irq_save();            /* nothing else may print in between */
    kprintf("mirror %d", 42);
    struct term *c = console_term();
    int row = c->line < (uint64_t)c->rows ? (int)c->line : c->rows - 1;
    ok = row_is(c, row, "mirror 42");
    kprintf("\n");
    console_write("a\x1b[2Jb\n", 7);
    row = c->line < (uint64_t)c->rows ? (int)c->line : c->rows - 1;
    ok = ok && row_is(c, row - 1, "a.[2Jb");
    irq_restore(flags);
    check(ok, "terminal: everything printed is also stored for the screen");
}

static void test_keyboard(void (*check)(bool, const char *)) {
    struct keys k = {0};
    bool ok = key_event(&k, 30, 1) == 'a' && key_event(&k, 30, 0) == 0 && key_event(&k, 2, 1) == '1' && key_event(&k, 57, 1) == ' ';
    key_event(&k, 54, 1);                   /* right shift */
    ok = ok && key_event(&k, 30, 1) == 'A' && key_event(&k, 2, 1) == '!' && key_event(&k, 41, 2) == '~';
    key_event(&k, 58, 1);                   /* caps lock: undoes shift for letters only */
    ok = ok && key_event(&k, 30, 1) == 'a' && key_event(&k, 2, 1) == '!';
    key_event(&k, 54, 0);
    key_event(&k, 58, 0);
    ok = ok && key_event(&k, 30, 1) == 'A' && key_event(&k, 2, 1) == '1';
    key_event(&k, 58, 1);
    key_event(&k, 29, 1);                   /* control */
    ok = ok && key_event(&k, 46, 1) == 3 && key_event(&k, 43, 1) == 28 && key_event(&k, 28, 1) == '\r' && key_event(&k, 14, 1) == '\b';
    key_event(&k, 29, 0);
    check(ok && key_event(&k, 46, 1) == 'c', "keyboard: shift, caps lock, control, enter and backspace");
    ok = true;
    for (unsigned code = 58; code < 0x10000; code++) {
        int key = key_event(&k, code, 1);
        key_event(&k, code, 0);
        if (key && code != 96 && code != 104 && code != 109) ok = false;
    }
    check(ok, "keyboard: unknown key codes are ignored");

    static struct kbd_used used;
    uint16_t seen = 0xffff;                 /* counters wrap around */
    uint64_t mine = ~0ull;
    used.idx = 0xffff;
    ok = kbd_take(&used, &seen, &mine) == -1;
    used.ring[0xffff % KBD_QUEUE].id = 5;
    used.ring[0xffff % KBD_QUEUE].len = 8;
    used.idx = 0;
    ok = ok && kbd_take(&used, &seen, &mine) == 5 && seen == 0 && mine == ~(1ull << 5);
    static const uint32_t bad[][2] = { { 5, 8 } /* not lent out */, { KBD_QUEUE, 8 }, { 0xffffffff, 8 }, { KBD_QUEUE + 5, 8 }, { 6, 7 }, { 6, 0xffffffff } };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        used.ring[0].id = bad[i][0];
        used.ring[0].len = bad[i][1];
        used.idx = 1;
        ok = ok && kbd_take(&used, &seen, &mine) == -2 && seen == 0 && mine == ~(1ull << 5);
    }
    used.ring[0].id = 6;
    used.ring[0].len = 8;
    used.idx = KBD_QUEUE + 1;               /* more than there are buffers */
    check(ok && kbd_take(&used, &seen, &mine) == -2, "keyboard: a device that lies about its buffers is refused");
}

void selftest_gfx(void (*check)(bool ok, const char *name)) {
    test_drawing(check);
    test_terminal(check);
    test_keyboard(check);
}
