/* Tests for windows, mostly hostile. The argument picks one check; selftest_app.c looks at the
 * result from the kernel's side. Checks return 0, or a number naming the step that failed. */
#include "app.h"
#define KERNEL 0xfffffff040200000UL
#define STEP(n, ok) do { if (!(ok)) return n; } while (0)
#define SELF_NAME "apptest"
#define W 200
#define H 100
#define PATTERN 0x123456u
static uint32_t px[W * H] __attribute__((aligned(16384)));
static const uint32_t constant = 7;

static int64_t window(int w, int h, unsigned flags) {
    struct app_window want = { .w = w, .h = h, .flags = flags, .title = "test" };
    return sys_app_open(&want);
}
static int64_t draw(int64_t win, const void *from, int stride, int x, int y, int w, int h) {
    struct app_pixels p = { (uintptr_t)from, stride, x, y, w, h, 0 };
    return sys_app_draw(win, &p);
}
static void fill(uint32_t v) { for (int i = 0; i < W * H; i++) px[i] = v; }
static int hold(void) {                     /* a well-behaved window that stays */
    int64_t win = window(W, H, APP_RESIZABLE);
    STEP(1, win > 0);
    fill(PATTERN);
    STEP(2, draw(win, px, W, 0, 0, W, H) == 0);
    for (;;) sys_sleep(1000);
}
static int sizes(void) {
    static const int bad[][2] = { { 0, 0 }, { -1, 100 }, { 100, -1 }, { APP_MIN_W - 1, 100 }, { 200, APP_MIN_H - 1 }, { APP_MAX_W + 1, 100 }, { 200, APP_MAX_H + 1 },
        { 2147483647, 2147483647 }, { 1 << 30, 4 }, { 65536, 65536 }, { -2147483647 - 1, -2147483647 - 1 }, { 1 << 16, 100 } };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) STEP(1, window(bad[i][0], bad[i][1], 0) == E_INVAL);
    STEP(2, window(W, H, 64) == E_INVAL);
    STEP(3, sys_app_open(NULL) == E_FAULT && sys_app_open((void *)KERNEL) == E_FAULT);
    int64_t win = window(APP_MAX_W, APP_MAX_H, 0);
    STEP(4, win > 0);
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) STEP(5, sys_app_size(win, bad[i][0], bad[i][1]) == E_INVAL);
    STEP(6, sys_app_size(win, W, H) == 0 && sys_app_close(win) == 0 && sys_app_close(win) == E_BADH);
    struct app_window w = { .w = W, .h = H };
    for (int i = 0; i < APP_TITLE_MAX; i++) w.title[i] = i & 1 ? (char)200 : '\n';       /* odd bytes and no end */
    win = sys_app_open(&w);
    STEP(7, win > 0 && sys_app_title(win, "\x1b[2J") == 0 && sys_app_title(win, (void *)KERNEL) == E_FAULT);
    return 0;
}
static int outside(void) {                  /* a neighbour holds a window; nothing here may reach it */
    static const int odd[] = { -2147483647 - 1, -2147483647, -65536, -W, -1, 0, 1, W - 1, W, 65536, 2147483647 };
    const int n = sizeof odd / sizeof *odd;
    int64_t win = window(W, H, 0);
    STEP(1, win > 0);
    fill(0xabcdef);
    for (int a = 0; a < n; a++) for (int b = 0; b < n; b++) for (int c = 0; c < n; c++) {
        int64_t rc = draw(win, px, W, odd[a], odd[b], odd[c], odd[(a + b + c) % n]);
        STEP(2, rc == 0 || rc == E_INVAL);
    }
    for (int64_t other = -2; other < 40; other++) {
        if (other == win) continue;
        STEP(3, draw(other, px, W, 0, 0, W, H) == E_BADH);
        STEP(4, sys_app_close(other) == E_BADH && sys_app_size(other, W, H) == E_BADH && sys_app_title(other, "mine") == E_BADH);
    }
    return 0;
}
static int partial(void) {                  /* the kernel counts the pixels */
    int64_t win = window(W, H, 0);
    STEP(1, win > 0);
    fill(0xff00ff00);                       /* the top byte must be dropped */
    STEP(2, draw(win, px, W, -5, -7, 10, 10) == 0);              /* 5 x 3 at the top left */
    STEP(3, draw(win, px, W, W - 4, H - 2, 1000, 1000) == 0);    /* 4 x 2 at the bottom right */
    px[20 * 50 + 30] = 0x777777;                                 /* another stride: row 20 of a picture 50 wide */
    STEP(4, draw(win, px, 50, 30, 20, 1, 1) == 0);
    for (;;) sys_sleep(1000);
}
static int pointers(void) {
    int64_t win = window(W, H, 0), end = sys_map(1) + (int64_t)USER_PAGE;
    struct app_event e;
    STEP(1, win > 0 && end > 0);
    STEP(2, draw(win, (void *)KERNEL, W, 0, 0, W, H) < 0 && draw(win, NULL, W, 0, 0, W, H) == E_FAULT);
    STEP(3, draw(win, (void *)~3UL, W, 0, 0, W, H) < 0 && draw(win, (void *)((1UL << 36) - 4), W, 0, 0, W, H) == E_FAULT);
    STEP(4, draw(win, (void *)(uintptr_t)(end - 400), W, 0, 0, W, 1) == E_FAULT);        /* runs off the end */
    STEP(5, draw(win, (char *)px + 1, W, 0, 0, W, H) == E_INVAL);
    STEP(6, draw(win, px, 0, 0, 0, W, H) == E_INVAL && draw(win, px, -W, 0, 0, W, H) == E_INVAL && draw(win, px, 2147483647, 0, 0, W, H) == E_INVAL);
    STEP(7, sys_app_draw(win, (void *)KERNEL) == E_FAULT);
    STEP(8, sys_app_event((void *)KERNEL, 0, -1) == E_FAULT && sys_app_event((void *)(uintptr_t)&constant, 0, -1) == E_FAULT);
    STEP(9, sys_app_event(&e, 0, -1) == 1 && e.type == APP_FOCUS);                       /* and the event was not lost */
    STEP(10, sys_app_notify((void *)KERNEL) == E_FAULT && sys_app_notes(0, (void *)KERNEL) <= 0);
    STEP(11, sys_app_look((void *)KERNEL, NULL) == E_FAULT && sys_app_look(NULL, (void *)KERNEL) == E_FAULT);
    return constant == 7 ? 0 : 12;
}
static int exhaust(void) {
    int64_t win[APP_PER_PROCESS];
    for (int i = 0; i < APP_PER_PROCESS; i++) STEP(1, (win[i] = window(W, H, 0)) > 0);
    STEP(2, window(W, H, 0) == E_LIMIT);
    STEP(3, sys_app_close(win[1]) == 0 && (win[1] = window(W, H, 0)) > 0);
    STEP(4, sys_app_size(win[0], APP_MAX_W, APP_MAX_H) == 0);    /* most of what one program may use */
    STEP(5, sys_app_size(win[1], APP_MAX_W, APP_MAX_H) == E_LIMIT);
    STEP(6, sys_app_size(win[0], W, H) == 0 && sys_app_size(win[1], APP_MAX_W, APP_MAX_H) == 0);
    return 0;
}
static int fill_table(void) {               /* takes every window it can get and stays */
    for (int i = 0; i < APP_PER_PROCESS; i++) window(APP_MAX_W / 2, APP_MAX_H / 2, 0);
    for (;;) sys_sleep(1000);
}
static int flood(void) {                    /* draws a full window as fast as it can, for ever */
    int64_t win = window(APP_MAX_W, APP_MAX_H, 0), p = sys_map(215);
    if (win < 0 || p < 0) return 1;
    for (uint32_t v = 1;; v++) {
        for (int i = 0; i < APP_MAX_W * APP_MAX_H; i += 64) ((uint32_t *)(uintptr_t)p)[i] = v;
        draw(win, (void *)(uintptr_t)p, APP_MAX_W, 0, 0, APP_MAX_W, APP_MAX_H);
        sys_app_title(win, v & 1 ? "one" : "two");
    }
}
static int die(void) {
    int64_t win = window(W, H, 0), p = sys_map(1);
    for (int i = 0; i < 20; i++) draw(win, (void *)(uintptr_t)p, W, 0, 0, W, H);         /* each stops halfway */
    *(volatile uint32_t *)8 = 1;
    return 1;
}
static bool next(struct app_event *e, uint32_t type) {
    for (;;) {
        if (sys_app_event(e, 300, -1) != 1) return false;
        if (e->type == type) return true;
    }
}
static int listen(void) {                   /* the kernel types this */
    static const uint32_t want[][2] = { { 'a', 0 }, { 'B', APP_SHIFT }, { 'c', APP_CTRL }, { 'm', APP_CTRL }, { '\n', 0 }, { '\b', 0 }, { '\t', APP_SHIFT }, { APP_KEY_UP, 0 },
        { APP_KEY_DELETE, 0 }, { APP_KEY_ESC, 0 } };
    struct app_event e;
    int64_t win = window(W, H, 0);
    STEP(1, win > 0);
    for (int i = 0; i < (int)(sizeof want / sizeof *want); i++) STEP(2 + i, next(&e, APP_KEY) && e.window == win && e.key == want[i][0] && e.mods == want[i][1]);
    STEP(20, next(&e, APP_POINTER) && e.x == 10 && e.y == 20 && e.buttons == 1);
    STEP(21, next(&e, APP_POINTER) && e.x == -300 && e.y == 5000 && e.buttons == 1);     /* held, so also from outside */
    STEP(22, next(&e, APP_POINTER) && e.buttons == 0);
    STEP(23, next(&e, APP_CLOSE));
    return 0;
}
static int rename_window(void) {            /* a long title, and a short one after a key */
    struct app_event e;
    int64_t win = window(W, H, 0);
    STEP(1, win > 0 && sys_app_title(win, "a title with many letters") == 0);
    STEP(2, next(&e, APP_KEY) && sys_app_title(win, "b") == 0);
    for (;;) sys_sleep(1000);
}
static int deaf(void) {                     /* reads nothing until it has been flooded */
    struct app_event e;
    STEP(1, window(W, H, APP_RESIZABLE) > 0);
    struct app_look go = {0};
    for (int i = 0; i < 1000 && go.speed != 5; i++) { sys_sleep(1); sys_app_look(NULL, &go); }
    int keys = 0, others = 0;
    bool close = false, size = false;
    while (sys_app_event(&e, 0, -1) == 1) {
        STEP(2, !close || e.type != APP_KEY);                   /* typing arrives before the close that came after it */
        if (e.type == APP_KEY) { STEP(3, e.key == 'a' + (uint32_t)keys % 26); keys++; }
        else others++;
        if (e.type == APP_CLOSE) close = true;
        if (e.type == APP_RESIZE) { size = true; STEP(4, e.x == W + 160 && e.y == H + 60); }
        STEP(5, others < 100);
    }
    STEP(6, keys == 32 && close && size);
    return 0;
}
static int second(void) {                   /* a later window must not take the keyboard */
    struct app_event e;
    STEP(1, window(W, H, 0) > 0);
    do STEP(2, next(&e, APP_FOCUS)); while (e.x);
    STEP(3, window(W, H, 0) > 0);
    for (;;) sys_sleep(1000);
}
static int waits(void) {
    struct app_event e;
    int32_t p[2];
    STEP(1, sys_app_event(&e, APP_FOREVER, -1) == E_BADH);      /* no window: nothing could ever come */
    STEP(2, sys_app_event(&e, 0, 1) == E_BADH && sys_app_event(&e, 0, 7) == E_BADH);
    STEP(3, sys_pipe(p) == 0 && sys_app_event(&e, 0, p[1]) == E_BADH && sys_app_event(&e, 0, p[0]) == 0);
    int64_t start = sys_ticks();
    STEP(4, sys_app_event(&e, 10, p[0]) == 0 && sys_ticks() - start >= 10 && sys_ticks() - start < 300);
    int64_t child = sys_spawn_io("sleep", "1", -1, p[1]);
    STEP(5, child > 0 && write_all(p[1], "x", 1) && sys_app_event(&e, 0, p[0]) == 1 && e.type == APP_INPUT);
    char c;
    STEP(6, sys_read(p[0], &c, 1) == 1 && sys_app_event(&e, 0, p[0]) == 0);
    sys_close(p[1]);                        /* the end of a pipe counts as well */
    STEP(7, sys_app_event(&e, 500, p[0]) == 1 && e.type == APP_INPUT && sys_read(p[0], &c, 1) == 0);
    return sys_wait(child) == 0 ? 0 : 8;
}
static int notes(void) {
    char longer[APP_NOTE_MAX + 1];
    for (int i = 0; i < APP_NOTE_MAX; i++) longer[i] = 'a';
    longer[APP_NOTE_MAX] = '\0';
    STEP(1, sys_app_notify(longer) == E_INVAL && sys_app_notify("") == E_INVAL);
    int sent = 0;
    int64_t start = sys_ticks();
    for (int i = 0; i < 200; i++) { int64_t rc = sys_app_notify("\x1b[31mhello"); if (!rc) sent++; else STEP(2, rc == E_AGAIN); }
    STEP(3, sent >= 3 && sent <= 3 + (sys_ticks() - start) / 200 + 1);
    struct app_note n, last = {0};
    int64_t at = 0, count = 0;
    while ((at = sys_app_notes((uint64_t)at, &n)) > 0) { last = n; count++; STEP(4, count <= 32); }
    STEP(5, at == 0 && same(last.from, "apptest") && same(last.text, ".[31mhello"));
    return 0;
}
static int look(void) {
    struct app_look was, now;
    STEP(1, sys_app_look(NULL, &was) == 0);
    struct app_look bad[] = { { APP_ACCENTS, 0, 3, 0, 0 }, { ~0u, 0, 3, 0, 0 }, { 0, APP_CLOCKS, 3, 0, 0 }, { 0, 0, 0, 0, 0 }, { 0, 0, APP_SPEEDS + 1, 0, 0 } };
    for (int i = 0; i < 5; i++) STEP(2, sys_app_look(&bad[i], NULL) == E_INVAL);
    struct app_look to = { 2, 1, 5, 0x00ffffff, 0 };                /* the colour is not ours to choose */
    STEP(3, sys_app_look(&to, &now) == 0 && now.accent == 2 && now.clock == 1 && now.speed == 5 && now.colour != 0xffffff);
    STEP(4, sys_app_look(&was, &now) == 0 && now.colour == was.colour);
    return 0;
}
static int stop(void) {
    int64_t child = sys_spawn(SELF_NAME, "spinner"), found = 0;
    struct proc_entry e;
    STEP(1, child > 0);
    for (int tries = 0; tries < 1000 && !found; tries++, sys_sleep(1))
        for (uint64_t i = 0; i < 16; i++) if (sys_procs(i, &e) == 0 && e.parent == (uint64_t)child) found = (int64_t)e.pid;
    STEP(2, found);
    STEP(3, sys_app_stop(found, 0) == E_PERM && sys_app_stop(child, 0) == E_PERM);       /* only the monitor may do that */
    STEP(4, sys_app_stop(found, 1) == E_CHILD && sys_app_stop(sys_getpid(), 1) == E_CHILD && sys_app_stop(99999, 1) == E_CHILD);
    STEP(5, sys_app_stop(child, 1) == 1);
    STEP(6, sys_wait(child) == 42);         /* it saw its own child killed */
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static const struct { const char *name; int (*run)(void); } tests[] = {
        { "hold", hold }, { "sizes", sizes }, { "outside", outside }, { "partial", partial }, { "pointers", pointers }, { "exhaust", exhaust },
        { "fill", fill_table }, { "flood", flood }, { "die", die }, { "listen", listen }, { "rename", rename_window }, { "deaf", deaf }, { "second", second }, { "waits", waits },
        { "notes", notes }, { "look", look }, { "stop", stop } };
    for (unsigned i = 0; i < sizeof tests / sizeof *tests; i++) if (same(arg, tests[i].name)) return tests[i].run();
    if (same(arg, "phone") || same(arg, "no-phone")) {      /* does a program learn what kind of screen this is? */
        struct app_look look;
        return sys_app_look(NULL, &look) || look.touch != (arg[0] == 'p');
    }
    if (same(arg, "spinner")) return sys_wait(sys_spawn("spin", "")) == STATUS_KILLED ? 42 : 1;
    print("Unknown apptest.\n");
    return 99;
}
