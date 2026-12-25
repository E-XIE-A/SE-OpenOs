/* Self-tests for windows, the pointer, messages, settings and programs from the disk. They work
 * with or without a screen, and next to the screen thread. */
#include "app.h"
#include "perm.h"
#include "file.h"
#include "fs.h"
#include "theme.h"

static void check(bool ok, const char *name) { selftest_check(ok, name); }
static void settle(void) { for (int i = 0; i < 300 && proc_count(); i++) thread_sleep(1); }
static int finish(int pid) {                /* its status, or -100 if it had to be stopped */
    if (pid < 0) return pid;
    for (int i = 0; i < 1500 && !proc_finished((uint64_t)pid); i++) thread_sleep(1);
    bool ended = proc_finished((uint64_t)pid);
    if (!ended) proc_kill((uint64_t)pid, 0);
    int status = proc_wait((uint64_t)pid, 0);
    return ended ? status : -100;
}
static int run(const char *name, const char *arg) { return finish(proc_spawn(name, arg, 0)); }
static void stop(int pid) { if (pid > 0) { proc_kill((uint64_t)pid, 0); proc_wait((uint64_t)pid, 0); } }
static int windows_of(int pid, int *last) {
    int n = 0;
    app_lock();
    for (int i = 1; i < APP_WINDOWS; i++)
        if (app_windows[i].used && app_process_pid(app_windows[i].owner) == (uint64_t)pid) { n++; *last = i; }
    app_unlock();
    return n;
}
static struct window *shown(int pid, int want) {        /* waits until the program has so many windows */
    int id = 0;
    for (int i = 0; i < 1000 && windows_of(pid, &id) != want; i++) thread_sleep(1);
    return windows_of(pid, &id) == want && id ? &app_windows[id] : NULL;
}
static void press(struct keys *k, unsigned code) { app_key(k, code, 1); app_key(k, code, 0); }
static void with(struct keys *k, unsigned hold, unsigned code) { app_key(k, hold, 1); press(k, code); app_key(k, hold, 0); }
/* Waits until a program has drawn this pixel. */
static bool drawn(const struct window *w, int x, int y, uint32_t color) {
    const volatile uint32_t *px = w ? &w->s.px[y * w->w + x] : NULL;
    for (int i = 0; px && i < 500 && *px != color; i++) thread_sleep(1);
    return px && *px == color;
}
static size_t count_of(const struct window *w, uint32_t color) {
    size_t n = 0;
    for (int i = 0; i < w->w * w->h; i++) n += w->s.px[i] == color;
    return n;
}
#define PATTERN 0x123456u

static void test_programs(void) {
    static const struct { const char *arg, *what; } cases[] = {
        { "sizes", "windows: impossible sizes, flags and titles are refused" },
        { "pointers", "windows: bad pointers are refused and lose no event" },
        { "exhaust", "windows: one program gets only so many and so much memory" },
        { "waits", "windows: waiting for events, a pipe or a time works" },
        { "notes", "messages: a program that sends too many is slowed down" },
        { "look", "settings: impossible values are refused" },
        { "stop", "stopping: a program can stop only what its own children started" },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        size_t before = pmm_free_count();
        int status = run("apptest", cases[i].arg);
        settle();
        bool clean = pmm_free_count() == before && !app_pages;
        if (status || !clean) kprintf("      status %d, pages lost %ld\n", status, (long)(before - pmm_free_count()));
        check(!status && clean, cases[i].what);
    }
}
static char turns[4];
static volatile int turn;
static void take_a_turn(void *arg) { app_lock(); if (turn < 3) turns[turn++] = *(const char *)arg; app_unlock(); }
static int waiter(const char *name) {       /* a thread that is already waiting for the lock */
    struct thread_info t = { .state = "" };
    int id = thread_create(name, take_a_turn, (void *)(uintptr_t)name);
    for (int i = 0; i < 100 && !streq(t.state, "blocked"); i++) { thread_sleep(1); sched_info(id, &t); }
    return id;
}
static void test_turns(void) {
    app_lock();
    int a = waiter("1st"), b = waiter("2nd");
    app_unlock();
    take_a_turn((void *)(uintptr_t)"me");   /* asks last, so it is last, though the lock is free this very moment */
    thread_join(a);
    thread_join(b);
    check(streq(turns, "12m"), "windows: the lock goes to whoever asked first");
}
static void test_attacks(void) {
    size_t before = pmm_free_count();
    int a = proc_spawn("apptest", "hold", 0);
    struct window *w = shown(a, 1);
    int status = drawn(w, 199, 99, PATTERN) ? run("apptest", "outside") : 97;
    app_lock();
    bool ok = w && !status && count_of(w, PATTERN) == (size_t)(w->w * w->h);
    app_unlock();
    check(ok, "windows: a program cannot draw outside its window or into another");

    int b = proc_spawn("apptest", "partial", 0);
    struct window *p = shown(b, 1);
    if (!drawn(p, 30, 20, 0x777777)) p = NULL;                  /* the last thing it draws */
    app_lock();
    ok = p && count_of(p, 0x00ff00) == 5 * 3 + 4 * 2 && count_of(p, C_PANEL) == (size_t)(p->w * p->h - 24) && p->s.px[2 * p->w + 4] == 0x00ff00 &&
         p->s.px[p->w * (p->h - 2) + p->w - 4] == 0x00ff00 && p->s.px[20 * p->w + 30] == 0x777777;
    app_unlock();
    stop(b);
    check(ok, "windows: a picture is cut to exactly the right pixels");

    status = run("apptest", "die");
    check(status == STATUS_FAULT && w && app_windows[w - app_windows].used && windows_of(a, &b) == 1, "windows: a program that dies while drawing takes only its own window along");

    int pid[4];
    for (int i = 0; i < 4; i++) pid[i] = proc_spawn("apptest", "fill", 0);
    int total = 0, id;
    for (int wait = 0; wait < 1000 && total != APP_WINDOWS - 2; wait++) {   /* until it is full, however busy the machine is */
        thread_sleep(1);
        total = 0;
        for (int i = 0; i < 4; i++) total += windows_of(pid[i], &id);
    }
    thread_sleep(5);                        /* and it must not get fuller */
    total = 0;
    for (int i = 0; i < 4; i++) total += windows_of(pid[i], &id);
    ok = total == APP_WINDOWS - 2 && run("apptest", "hold") == 1;           /* number 0 is the console, one is held */
    for (int i = 0; i < 4; i++) stop(pid[i]);
    check(ok && app_open_count <= 2, "windows: a full table of windows is reported, and empties again");
    stop(a);
    check(pmm_free_count() == before && !app_pages && app_open_count <= 1, "windows: nothing is left behind");

    /* Three programs draw without a pause; whoever wants the lock must still get it soon. */
    for (int i = 0; i < 3; i++) pid[i] = proc_spawn("apptest", "flood", 0);
    ok = shown(pid[2], 1);
    uint64_t start = ticks();
    for (int i = 0; i < 5; i++) { app_lock(); app_unlock(); }
    uint64_t took = ticks() - start;
    if (took > 300) kprintf("      five turns took %lu ticks\n", took);
    for (int i = 0; i < 3; i++) stop(pid[i]);
    check(ok && took <= 300, "windows: programs that never stop drawing cannot keep others out");
    check(pmm_free_count() == before && !app_pages, "windows: killed while drawing, nothing is left behind");
}
static uint32_t bar_picture(void) {         /* the name at its left, which never changes */
    const struct surface *f = screen_front();
    uint32_t sum = 0;
    for (int y = 0; y < BAR_H; y++) sum = crc32(sum, f->px + y * f->stride, 200 * 4);
    return sum;
}
static bool bar_is_safe(struct window *w) {
    if (!screen_active()) return true;
    uint32_t before = bar_picture();
    app_lock();
    int x = w->x, y = w->y;
    app_damage_window(w);
    w->x = w->y = 5;                        /* nothing in app_window.c allows this */
    app_damage((struct rect){ 0, 0, SCREEN_W, SCREEN_H });
    app_unlock();
    const volatile uint32_t *below = &screen_front()->px[(BAR_H + 30) * screen_front()->stride + 5];
    for (int i = 0; i < 500 && *below == C_DESK; i++) thread_sleep(1);
    bool ok = *below != C_DESK && bar_picture() == before;      /* it was drawn, but only below the bar */
    app_lock();
    app_damage_window(w);
    w->x = x;
    w->y = y;
    app_damage_window(w);
    app_unlock();
    return ok;
}
static void test_input(void) {
    enum { SHIFT = 42, CTRL = 29, ALT = 56 };
    struct keys k = {0};
    size_t before = pmm_free_count();
    int a = proc_spawn("apptest", "listen", 0);
    struct window *w = shown(a, 1);
    app_lock();
    press(&k, 30); with(&k, SHIFT, 48); with(&k, CTRL, 46); with(&k, CTRL, 50); press(&k, 28); press(&k, 14); with(&k, SHIFT, 15); press(&k, 103); press(&k, 111); press(&k, 1);
    if (w) {
        int x = w->x + 1, y = w->y + TITLE_H + 1;
        app_pointer_event(x + 10, y + 20, 1, 0);
        app_pointer_event(x - 300, y + 5000, 1, 0);
        app_pointer_event(x - 300, y + 5000, 0, 0);
    }
    with(&k, ALT, 17);
    app_unlock();
    int status = w ? finish(a) : 98;
    if (status) kprintf("      status %d\n", status);
    check(!status, "windows: keys, the pointer and closing arrive in order");

    a = proc_spawn("apptest", "deaf", 0);
    w = shown(a, 1);
    app_lock();
    for (int i = 0; i < 500; i++) press(&k, (const uint8_t[]){ 30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44 }[i % 26]);
    app_key(&k, SHIFT, 1);
    for (int i = 0; i < 4; i++) with(&k, ALT, 106);     /* wider: the smallest a user can ask for is 320 by 160 */
    app_key(&k, SHIFT, 0);
    if (w) { w->want_w = 360; w->want_h = 160; }
    with(&k, ALT, 17);
    struct app_look go = { 0, 0, 5, 0, 0 }, was = app_look;        /* the program waits for this before it reads anything */
    app_look_set(&go);
    app_unlock();
    status = w ? finish(a) : 98;
    if (status) kprintf("      status %d\n", status);
    app_look_set(&was);
    check(!status, "windows: a flood of keys never pushes out a close or a resize");

    a = proc_spawn("apptest", "hold", 0);
    struct window *wa = shown(a, 1);
    int b = proc_spawn("apptest", "second", 0);
    struct window *wb = shown(b, 1);
    int ia = wa ? (int)(wa - app_windows) : 0, ib = wb ? (int)(wb - app_windows) : 0;
    bool ok = wa && wb && app_focused() == ib;
    app_lock();
    if (ok) with(&k, ALT, (unsigned)ia + 2);
    ok = ok && app_focused() == ia;
    app_unlock();
    ok = ok && shown(b, 2) && app_focused() == ia;
    check(ok, "windows: a later window does not take the keyboard away");

    app_lock();
    int x = 0, y = 0;
    if (ok) {
        x = wa->x; y = wa->y;
        with(&k, ALT, 106); with(&k, ALT, 108);
        ok = wa->x == x + 32 && wa->y == y + 32;
        for (int i = 0; i < 100; i++) with(&k, ALT, 105);
        for (int i = 0; i < 100; i++) with(&k, ALT, 103);
        ok = ok && wa->x + APP_FRAME_W(wa) >= 96 && wa->y == BAR_H + 1;
        for (int i = 0; i < 100; i++) with(&k, ALT, 108);
        ok = ok && wa->y == SCREEN_H - TITLE_H;
        with(&k, ALT, 50);
        ok = ok && wa->hidden && app_focused() != ia && app_focused() > 0;
        with(&k, ALT, (unsigned)ia + 2);
        ok = ok && !wa->hidden && app_focused() == ia;
        app_key(&k, ALT, 1); app_key(&k, SHIFT, 1); press(&k, 106); app_key(&k, SHIFT, 0); app_key(&k, ALT, 0);    /* Shift after Alt */
        ok = ok && (wa->waiting >> APP_RESIZE & 1);
        for (int i = 0; i < app_open_count; i++) { with(&k, ALT, 15); ok = ok && (i == app_open_count - 1) == (app_focused() == ia); }
    }
    app_unlock();
    check(ok, "windows: moved, hidden, chosen and brought back with keys alone, and never lost");
    check(!ok || bar_is_safe(wa), "windows: none is ever drawn over the status bar");

    app_lock();
    if (ok) {
        app_pointer_event(100, 60, 0, 0);
        app_pointer_event(wa->x + 60, wa->y + 10, 1, 0);        /* by the title */
        app_pointer_event(500, 300, 1, 0);
        ok = wa->x == 440 && wa->y == 290;
        app_pointer_event(5000, -5000, 1, 0);
        ok = ok && wa->x <= SCREEN_W - 96 && wa->y == BAR_H + 1;
        app_pointer_event(500, 300, 1, 0);
        app_pointer_event(500, 300, 0, 0);
        int cx = wa->x + APP_FRAME_W(wa) - 4, cy = wa->y + APP_FRAME_H(wa) - 4;
        app_pointer_event(cx, cy, 1, 0);                        /* by the corner */
        app_pointer_event(cx + 200, cy + 100, 1, 0);
        ok = ok && (wa->waiting >> APP_RESIZE & 1) && wa->want_w == wa->w + 200 && wa->want_h == wa->h + 100;
        app_pointer_event(cx + 200, cy + 100, 0, 0);
        int close_x = wa->x + APP_FRAME_W(wa) - 20, tool_y = wa->y + 14;
        app_pointer_event(close_x, tool_y, 1, 0);               /* let go elsewhere: nothing happens */
        app_pointer_event(close_x - 100, tool_y, 1, 0);
        app_pointer_event(close_x - 100, tool_y, 0, 0);
        ok = ok && !(wa->waiting >> APP_CLOSE & 1);
        app_pointer_event(close_x, tool_y, 1, 0);
        app_pointer_event(close_x, tool_y, 0, 0);
        ok = ok && (wa->waiting >> APP_CLOSE & 1) && !wa->hidden;
        app_pointer_event(close_x - 28, tool_y, 1, 0);
        app_pointer_event(close_x - 28, tool_y, 0, 0);
        ok = ok && wa->hidden;
        with(&k, ALT, (unsigned)ia + 2);
    }
    app_unlock();
    check(ok, "windows: moved, resized, closed and hidden with the pointer");

    app_lock();                             /* it has not taken the close above */
    with(&k, ALT, 17);
    app_unlock();
    ok = !proc_finished((uint64_t)a);
    thread_sleep(210);
    app_lock();
    with(&k, ALT, 17);
    app_unlock();
    ok = finish(a) == STATUS_KILLED && ok;
    app_lock();
    if (ok) with(&k, ALT, (unsigned)ib + 2);
    app_key(&k, SHIFT, 1); with(&k, ALT, 17); app_key(&k, SHIFT, 0);
    app_unlock();
    ok = finish(b) == STATUS_KILLED && ok;
    check(ok, "windows: a program that ignores the user can still be closed");
    settle();
    check(pmm_free_count() == before && !app_pages, "windows: nothing is left behind after all that");
}
/* Found by the virtual laboratory (branch work/lab): each of these went wrong once. */
static uint64_t sum_of_screen(void) {
    const struct surface *f = screen_front();
    uint64_t sum = 0;
    for (int y = 0; y < SCREEN_H; y++) for (int x = 0; x < SCREEN_W; x++) sum = sum * 31 + f->px[y * f->stride + x];
    return sum;
}
/* Only changes are drawn. Drawing everything, or any part of it once more, must give the same picture. */
static bool screen_is_true(void) {
    if (!screen_active()) return true;
    app_lock();
    app_toast_tick();
    app_present();
    uint64_t was = sum_of_screen();
    app_damage((struct rect){ 0, 0, SCREEN_W, SCREEN_H });
    app_present();
    bool same = sum_of_screen() == was;
    const struct window *w = &app_windows[app_order[app_open_count - 1]];
    for (int corner = 0; corner < 4; corner++) for (int y = -14; y < 14; y++) for (int x = -14; x < 14; x += 2) {
        app_damage((struct rect){ w->x + (corner & 1 ? APP_FRAME_W(w) : 0) + x, w->y + (corner & 2 ? APP_FRAME_H(w) : 0) + y, 3, 2 });
        app_present();
    }
    same = (same && sum_of_screen() == was) || app_toasts_changed;      /* a new message is drawn with the next picture */
    app_unlock();
    return same;
}
static bool somebody_listens(void) {        /* a window that can be seen, and one of them has the keyboard */
    bool visible = false;
    for (int i = 0; i < APP_WINDOWS; i++) visible = visible || (app_windows[i].used && !app_windows[i].hidden);
    return !visible || app_focused() >= 0;
}
static void test_rare_cases(void) {
    enum { SHIFT = 42, ALT = 56, TAB = 15, M = 50, LEFT = 105, RIGHT = 106, DOWN = 108 };
    struct keys k = {0};
    size_t before = pmm_free_count();
    int a = proc_spawn("apptest", "hold", 0), b = proc_spawn("apptest", "flood", 0), id = 0;
    struct window *wa = shown(a, 1), *wb = shown(b, 1);
    bool ok = wa && wb;
    for (int i = 0; ok && i < 5; i++) { thread_sleep(3); ok = screen_is_true(); }       /* its title changes from "test" to "one" */
    stop(b);
    check(ok && screen_is_true(), "windows: the screen shows exactly what drawing everything again gives");

    b = proc_spawn("apptest", "rename", 0);
    wb = shown(b, 1);
    for (int i = 0; wb && i < 500 && wb->title[0] != 'a'; i++) thread_sleep(1);
    app_lock();
    if (screen_active()) app_present();     /* the long title is on the screen now */
    if (wb) press(&k, 30);
    app_unlock();
    for (int i = 0; wb && i < 500 && wb->title[0] != 'b'; i++) thread_sleep(1);
    check(wb && wb->title[0] == 'b' && screen_is_true(), "windows: a shorter title leaves nothing of the old one");
    stop(b);

    for (int i = 0; i < 500 && app_tabs_changed && screen_active(); i++) thread_sleep(1);
    app_lock();
    int x = -1;
    for (int i = 0; wa && i < SCREEN_W && x < 0; i++) if (app_tab_at(i) == wa - app_windows) x = i;
    ok = x >= 0 || !screen_active();
    if (x >= 0) { wa->used = false; ok = app_tab_at(x) < 0; wa->used = true; }          /* as if it had closed since the list was drawn */
    app_unlock();
    check(ok, "windows: a click on the name of a window that has just closed does nothing");

    b = proc_spawn("files", "", 0);
    wb = shown(b, 1);
    app_lock();
    with(&k, ALT, M);
    app_key(&k, SHIFT, 1); with(&k, ALT, TAB); app_key(&k, SHIFT, 0);
    ok = wa && wb;
    for (int i = 0; i < 3; i++) { ok = ok && somebody_listens(); with(&k, ALT, M); }
    check(ok && somebody_listens(), "windows: with hidden ones in between, one that can be seen has the keyboard");
    if (wb) with(&k, ALT, (unsigned)(wb - app_windows) + 2);
    for (int i = 0; wb && i < 60; i++) with(&k, ALT, LEFT);
    app_key(&k, SHIFT, 1);
    for (int i = 0; wb && i < 20; i++) with(&k, ALT, LEFT);
    app_key(&k, SHIFT, 0);
    app_unlock();
    for (int i = 0; wb && i < 500 && wb->w != 2 * APP_MIN_W; i++) thread_sleep(1);
    app_lock();                             /* its size and its place change together */
    ok = wb && wb->w == 2 * APP_MIN_W && wb->x + APP_FRAME_W(wb) >= 96;
    app_unlock();
    check(ok, "windows: one that is made narrower stays on the screen");
    stop(b);

    b = proc_spawn("editor", "", 0);        /* its picture does not fit into its memory at the largest size */
    wb = shown(b, 1);
    app_lock();
    app_key(&k, SHIFT, 1);
    for (int i = 0; wb && i < 20; i++) { with(&k, ALT, RIGHT); with(&k, ALT, DOWN); }
    app_key(&k, SHIFT, 0);
    app_unlock();
    for (int i = 0; wb && i < 500 && wb->used && (wb->waiting >> APP_RESIZE & 1); i++) thread_sleep(1);
    app_lock();
    if (wb && wb->used) press(&k, 30);
    app_unlock();
    for (int i = 0; wb && i < 500 && wb->used && wb->count; i++) thread_sleep(1);       /* it has come back for the next event */
    check(windows_of(b, &id) == 1, "windows: one that cannot get any larger keeps what is in it");
    stop(b);
    stop(a);

    app_note(NULL, "A message with a coloured line.");
    thread_sleep(3);
    struct app_look was = app_look, other = { (was.accent + 1) % APP_ACCENTS, was.clock, was.speed, 0, 0 };
    app_lock();
    app_look_set(&other);
    app_look_changed();
    app_unlock();
    ok = screen_is_true();
    app_lock();
    app_look_set(&was);
    app_look_changed();
    for (int i = 0; i < APP_TOASTS; i++) app_toast_drop(0);
    app_unlock();
    check(ok, "settings: a new colour reaches everything on the screen");
    check(pmm_free_count() == before && !app_pages, "windows: nothing is left behind after the rare cases");
}
static void test_pointer(void) {
    struct app_pointer_state s = { .max = { 32767, 32767 } };
    app_pointer_feed(&s, 3, 0, 32767, 3);
    app_pointer_feed(&s, 3, 1, 32767, 3);
    bool ok = s.x == SCREEN_W - 1 && s.y == SCREEN_H - 1;
    app_pointer_feed(&s, 3, 0, 16384, 3);
    app_pointer_feed(&s, 3, 1, 0, 3);
    ok = ok && s.x == SCREEN_W / 2 && s.y == 0;
    for (int i = 0; i < 10; i++) app_pointer_feed(&s, 2, 0, 1, 1);      /* slow: half a pixel each, none lost */
    ok = ok && s.x == SCREEN_W / 2 + 5;
    app_pointer_feed(&s, 2, 0, (uint32_t)-4, 5);
    ok = ok && s.x == SCREEN_W / 2 - 4;
    app_pointer_feed(&s, 1, 0x110, 1, 3);
    app_pointer_feed(&s, 1, 0x112, 1, 3);
    app_pointer_feed(&s, 1, 0x110, 0, 3);
    check(ok && s.buttons == 4, "pointer: places, steps and buttons are exact");
    ok = true;
    uint32_t r = 1;
    static const uint32_t odd[] = { 0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 32767, 32768, 0x110 };
    for (int i = 0; i < 100000 && ok; i++) {
        r ^= r << 13; r ^= r >> 17; r ^= r << 5;
        s.max[0] = i & 1 ? 1 : 0x7fffffff;
        app_pointer_feed(&s, r % 5, r >> 8 & 1 ? r >> 9 & 15 : r >> 16, r >> 4 & 1 ? odd[r >> 5 & 7] : r, r >> 20 & 15);
        ok = s.x >= 0 && s.y >= 0 && s.x < SCREEN_W && s.y < SCREEN_H && !(s.buttons & ~7u) && s.wheel <= 20 && s.wheel >= -20 && s.rest_x > -4 && s.rest_x < 4;
    }
    check(ok, "pointer: no event can move it off the screen");

    /* The pointer in one row of pixels: at the edges it is cut off, never written past them. */
    static uint32_t from[40], to[42];
    app_lock();
    struct app_pointer was = app_pointer;
    ok = true;
    for (int x = -20; x < 60; x++) for (int y = -2; y < 20; y++) {
        for (int i = 0; i < 42; i++) to[i] = 7;
        app_pointer = (struct app_pointer){ true, x, 0, 0, false };
        app_compose_row(to + 1, from, 0, y, 40);
        int drawn = 0;
        for (int i = 0; i < 40; i++) drawn += to[i + 1] != 0;
        ok = ok && to[0] == 7 && to[41] == 7 && (drawn > 0) == (y >= 0 && y < 17 && x > -12 && x < 40 && (x >= 0 || drawn > 0));
    }
    app_pointer = was;
    app_unlock();
    check(ok, "pointer: it is cut off at the edges of the picture");
}
static bool parse(const char *text, unsigned accent, unsigned clock, unsigned speed) {
    struct app_look look = { 1, 1, 1, 0, 0 };
    size_t n = 0;
    while (text[n]) n++;
    app_look_parse(text, n, &look);
    return look.accent == accent && look.clock == clock && look.speed == speed;
}
static void test_settings(void) {
    bool ok = parse("accent=steel\nclock=12\npointer=5\n", 2, 2, 5) && parse("pointer=2", 1, 1, 2) && parse("", 1, 1, 1);
    ok = ok && parse("accent=\nclock\n=\n===\npointer=0\npointer=6\npointer=33\naccent=steely\naccent=stee\nclock=uptime", 1, 0, 1) && parse("\n\naccent=copper\r\n", 1, 1, 1);
    struct app_look look = { 0, 0, 3, 0, 0 };
    static char noise[512];
    uint32_t r = 5;
    for (int round = 0; round < 200; round++) {
        for (unsigned i = 0; i < sizeof noise; i++) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; noise[i] = "acepintr=lo\n135k\0\xff"[r % 18]; }
        app_look_parse(noise, sizeof noise, &look);
        ok = ok && look.accent < APP_ACCENTS && look.clock < APP_CLOCKS && look.speed >= 1 && look.speed <= APP_SPEEDS;
    }
    char t[16];
    app_clock_text(t, 0, APP_CLOCK_12);
    ok = ok && streq(t, "12:00 am");
    app_clock_text(t, 13 * 3600 + 5 * 60 + 59, APP_CLOCK_12);
    ok = ok && streq(t, " 1:05 pm");
    app_clock_text(t, 0xffffffff, APP_CLOCK_24);
    check(ok && streq(t, "06:28"), "settings: a damaged file changes nothing it should not");
}

static void test_screen_option(void) {      /* it comes from outside, and a line of the picture has a fixed length */
    static const struct { const char *text; int w, h; const char *rest; } cases[] = {
        { "screen=375x667", 375, 667, "" }, { "screen=320x480 test=all", 320, 480, "test=all" }, { "screen=640x1200   x y", 640, 1200, "x y" }, { "screen=1280x1200", 1280, 1200, "" },
        { "screen=319x667", 0, 0, "" }, { "screen=375x479 a", 0, 0, "a" }, { "screen=1281x800", 0, 0, "" }, { "screen=1280x1201", 0, 0, "" }, { "screen=641x1200", 0, 0, "" }, { "screen=640x1201", 0, 0, "" },
        { "screen=", 0, 0, "" }, { "screen=375", 0, 0, "" }, { "screen=375x", 0, 0, "" }, { "screen=x667 b", 0, 0, "b" }, { "screen=375x667x", 0, 0, "" },
        { "screen=-375x667", 0, 0, "" }, { "screen=4294967671x667", 0, 0, "" }, { "screen=99999999999999999999x99999999999999999999 c", 0, 0, "c" },
        { "test=all", 0, 0, "test=all" }, { "screen", 0, 0, "screen" }, { "", 0, 0, "" } };
    bool ok = true;
    uint64_t flags = irq_save();            /* nobody may draw with these sizes */
    int w = screen_w, h = screen_h;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        screen_w = 1280;
        screen_h = 800;
        const char *rest = screen_option(cases[i].text);
        ok = ok && streq(rest, cases[i].rest) && screen_w == (cases[i].w ? cases[i].w : 1280) && screen_h == (cases[i].h ? cases[i].h : 800);
    }
    screen_w = w;
    screen_h = h;
    irq_restore(flags);
    check(ok, "screen: only a size that makes sense is taken from the command line");
    bool local = app_clock_local;
    static const struct { const char *text, *rest; bool local; } clocks[] = {
        { "clock=local", "", true }, { "clock=local   test=all", "test=all", true }, { "clock=locally x", "clock=locally x", false },
        { "clock=loca", "clock=loca", false }, { "test=all clock=local", "test=all clock=local", false }, { "", "", false } };
    ok = true;
    for (unsigned i = 0; i < sizeof clocks / sizeof *clocks; i++) {
        app_clock_local = false;
        ok = ok && streq(clock_option(clocks[i].text), clocks[i].rest) && app_clock_local == clocks[i].local;
    }
    app_clock_local = local;
    check(ok, "clock: it is the time of the place only if the command line says so");
}

/* ---- programs from the disk ---- */
#define PATH "/apptest-prog"
/* These files are not from this build, so the kernel's console has to insist (run-unsigned). */
static int run_file(const char *path, const char *arg) { return finish(proc_spawn_unsigned(path, arg)); }
/* Writes n bytes at a place in the file, which is emptied first if fresh is set. */
static bool store(bool fresh, uint64_t place, const void *data, size_t n) {
    uint32_t ino;
    storage_lock(true);
    bool ok = !fs_open(PATH, fresh ? OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE : OPEN_WRITE, &ino);
    if (ok) {
        for (size_t at = 0; at < n && ok;) {
            int64_t done = fs_write(ino, place + at, (const uint8_t *)data + at, n - at < SEFS_BLOCK ? n - at : SEFS_BLOCK);
            ok = done > 0;
            at += ok ? (size_t)done : 0;
        }
        fs_close(ino);
    }
    storage_unlock();
    return ok;
}
static bool put(const uint8_t *data, size_t n) { return store(true, 0, data, n); }
static bool stretch(uint64_t size) { return store(false, size - 1, "", 1); }    /* nothing but zeros in between */
static void test_disk_programs(void) {
    struct app_image good;
    if (!storage_ready() || !app_builtin("probe", &good) || !put(good.data, good.size)) { kprintf("SKIP: programs from the disk: no writable disk\n"); return; }
    size_t before = pmm_free_count();
    bool ok = run_file(PATH, "exit-7") == 7 && run_file(PATH, "registers") == 0;
    ok = ok && run_file("/missing", "") == E_NOENT && run_file("/", "") < 0 && run_file("//", "") < 0;
    check(ok && pmm_free_count() == before, "disk programs: a file runs like a built-in program");
    check(run(PATH, "exit-7") == E_NOSIG && pmm_free_count() == before, "disk programs: a file that is not from this build needs an explicit command");

    int pid = proc_spawn_unsigned(PATH, "sleep-forever");
    struct proc_row row = {0};
    for (int i = 0; i < MAX_PROCS; i++) if (proc_row(i, &row) && row.pid == (uint64_t)pid) break;
    ok = pid > 0 && streq(row.name, "apptest-prog");
    stop(pid);
    pid = proc_spawn_unsigned(PATH, "nap");
    static uint8_t junk[2048];
    memset(junk, 0xd4, sizeof junk);
    ok = ok && put(junk, sizeof junk) && proc_wait((uint64_t)pid, 0) == 0;
    check(ok, "disk programs: changing the file does not touch a running program");

    ok = run_file(PATH, "") == E_BADELF;
    for (size_t n = 0; n < 700; n += 63) ok = ok && put(good.data, n) && run_file(PATH, "exit-7") == E_BADELF;   /* cut short */
    struct elf_image image;
    size_t end = 0;                         /* of the contents that are needed; section names may follow */
    ok = ok && elf_parse(good.data, good.size, &image);
    for (int i = 0; i < image.count; i++)
        if (image.seg[i].filesz && image.seg[i].offset + image.seg[i].filesz > end) end = image.seg[i].offset + image.seg[i].filesz;
    for (size_t i = 1; i <= 16; i++) ok = ok && put(good.data, i < 16 ? end * i / 16 : end - 1) && run_file(PATH, "exit-7") == E_BADELF;
    ok = ok && put(good.data, end) && run_file(PATH, "exit-7") == 7;
    ok = ok && put(good.data, good.size) && stretch(APP_PROGRAM_MAX) && run_file(PATH, "exit-7") == 7;
    ok = ok && stretch(APP_PROGRAM_MAX + 1) && run_file(PATH, "exit-7") == E_BADELF;     /* one byte too large, and otherwise good */
    check(ok && pmm_free_count() == before, "disk programs: files that are cut short, too large or not programs are refused");

    /* Damage in the headers: refused, or run as whatever it says, but never the kernel's problem. */
    static uint8_t copy[4096];
    ok = app_builtin("hello", &good);
    int refused = 0, others = 0;
    for (unsigned i = 0; i < 64 && ok; i++) {
        memcpy(copy, good.data, sizeof copy);
        copy[i * 37 % 232] ^= (uint8_t)(1u << i % 8);
        if (i % 3 == 0) copy[64 + i * 5 % 168] = 0xff;
        ok = (i || put(good.data, good.size)) && store(false, 0, copy, sizeof copy);
        int status = run_file(PATH, "");
        if (status < 0) refused++; else others++;
        ok = ok && status != -100 && pmm_free_count() == before;
    }
    kprintf("      %d damaged programs refused, %d stopped or ran in their own memory\n", refused, others);
    storage_lock(true);
    fs_remove(PATH);
    storage_unlock();
    settle();
    check(ok && refused > 20 && !proc_count() && pmm_free_count() == before, "disk programs: damaged headers do no harm");
}
void selftest_app(void) {
    bool was = app_allowed;
    struct app_look look = app_look;
    app_allowed = true;                     /* windows work without a screen too; there is just nothing to see */
    test_programs();
    test_turns();
    test_attacks();
    test_input();
    test_rare_cases();
    app_allowed = was;
    test_pointer();
    test_settings();
    test_screen_option();
    test_disk_programs();
    app_look_set(&look);
}
