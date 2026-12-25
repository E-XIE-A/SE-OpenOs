/* A user for the virtual laboratory: keys and pointer moves go into app_window.c exactly as the screen
 * thread hands them over, but thousands of times and without waiting for anybody. After each act the
 * windows are checked against what app_window.c promises. */
#include "lab.h"
#include "theme.h"
#define below lab_below
#define expect lab_expect

unsigned long lab_user_acts, lab_user_opened;
static struct keys hands;                   /* shift and control as they are held down */
static int at_x = 640, at_y = 400;            /* somewhere on the screen */
enum { ESC = 1, BACKSPACE = 14, TAB = 15, W = 17, ENTER = 28, CTRL = 29, SHIFT = 42, N = 49, M = 50, ALT = 56, SPACE = 57, F1 = 59,
       HOME = 102, UP = 103, PAGE_UP = 104, LEFT = 105, RIGHT = 106, END = 107, DOWN = 108, PAGE_DOWN = 109, DELETE = 111 };

/* The last acts, printed with a failure. k: key code, down or up, front window. p: x, y, buttons. o: number in the list. */
static struct { char what; int a, b, c; } trace[32];
static unsigned traced;
static void note(char what, int a, int b, int c) {
    unsigned i = traced++ % (sizeof trace / sizeof *trace);
    trace[i].what = what; trace[i].a = a; trace[i].b = b; trace[i].c = c;
}
void lab_user_trace(void) {
    const unsigned size = sizeof trace / sizeof *trace;
    if (!traced) return;
    kprintf("      acts before that:");
    for (unsigned i = traced > size ? traced - size : 0; i < traced; i++) kprintf(" %c%d,%d,%d", trace[i % size].what, trace[i % size].a, trace[i % size].b, trace[i % size].c);
    kprintf("\n      windows, back to front:");
    for (int i = 0; i < app_open_count; i++) {
        const struct window *w = &app_windows[app_order[i]];
        kprintf(" %d%s %s at %d,%d size %d,%d;", app_order[i], w->hidden ? " hidden" : "", w->owner ? app_process_name(w->owner) : "console", w->x, w->y, w->w, w->h);
    }
    kprintf("\n");
}

/* ---- fingers: all of these are called with the app lock held ---- */
static void key(unsigned code, unsigned value) {
    note('k', (int)code, (int)value, app_focused());
    if (!app_key(&hands, code, value)) key_event(&hands, code, value);
}
static void tap(unsigned code) { key(code, 1); key(code, 0); }
static void with(unsigned hold, unsigned code) { key(hold, 1); tap(code); key(hold, 0); }
static void with_both(unsigned hold, unsigned too, unsigned code) { key(hold, 1); with(too, code); key(hold, 0); }
static void type(const char *s) {
    static const char row[] = "\0\x1b" "1234567890-=\b\t" "qwertyuiop[]\n\0" "asdfghjkl;'`\0\\" "zxcvbnm,./\0*\0 ";
    for (; *s; s++)
        for (unsigned code = 2; code < sizeof row - 1; code++) if (row[code] == *s) { tap(code); break; }
}
static void point(int x, int y, unsigned buttons, int wheel) {
    if (app_pointer.present) { app_pointer.x = x < 0 ? 0 : x >= SCREEN_W ? SCREEN_W - 1 : x; app_pointer.y = y < 0 ? 0 : y >= SCREEN_H ? SCREEN_H - 1 : y; }
    note('p', x, y, (int)buttons);
    app_pointer_event(at_x = x, at_y = y, buttons, wheel);
}
static void click(int x, int y, unsigned button) { point(x, y, 0, 0); point(x, y, button, 0); point(x, y, 0, 0); }

/* ---- what is there ---- */
static const char *name_of(int id) { return id > 0 && app_windows[id].used ? app_process_name(app_windows[id].owner) : id == 0 ? "console" : ""; }
static int any_window(void) {               /* one of them, or 0 when there is only the console */
    int n = 0, pick, id = 0;
    for (int i = 1; i < APP_WINDOWS; i++) n += app_windows[i].used;
    if (!n) return 0;
    pick = (int)below((uint64_t)n);
    for (int i = 1; i < APP_WINDOWS; i++) if (app_windows[i].used && !pick--) id = i;
    return id;
}

/* Programs that end only when they are told to. If one is gone and nobody closed it, it has crashed or
 * given up, and whatever was typed into it is lost. */
static struct open { uint64_t pid; bool asked; char name[NAME_MAX]; } opened[MAX_PROCS];
static bool stays(const char *name) {
    static const char *const list[] = { "files", "editor", "monitor", "settings", "clock" };
    for (unsigned i = 0; i < sizeof list / sizeof *list; i++) if (streq(name, list[i])) return true;
    return false;
}
static void remember(void) {
    for (int i = 1; i < APP_WINDOWS; i++) {
        const struct window *w = &app_windows[i];
        if (!w->used || !stays(name_of(i))) continue;
        struct open *o = NULL, *room = NULL;
        for (int k = 0; k < MAX_PROCS; k++) if (opened[k].pid == app_process_pid(w->owner)) o = &opened[k]; else if (!opened[k].pid) room = &opened[k];
        if (!o && room) {
            o = room;
            *o = (struct open){ .pid = app_process_pid(w->owner) };
            for (int c = 0; c < NAME_MAX - 1 && name_of(i)[c]; c++) o->name[c] = name_of(i)[c];
        }
        if (o && (w->waiting >> APP_CLOSE & 1)) o->asked = true;
    }
}
static void excuse(int id) {                /* this one is about to be stopped, not asked */
    remember();
    for (int k = 0; k < MAX_PROCS; k++) if (id > 0 && app_windows[id].used && opened[k].pid == app_process_pid(app_windows[id].owner)) opened[k].asked = true;
}
static void let_others(uint64_t n) {        /* in the middle of an act */
    remember();
    app_unlock();
    thread_sleep(n);
    app_lock();
}
static void missed(bool wild) {
    for (int k = 0; k < MAX_PROCS; k++) {
        if (!opened[k].pid) continue;
        bool there = false;
        for (int i = 1; i < APP_WINDOWS; i++) there = there || (app_windows[i].used && app_process_pid(app_windows[i].owner) == opened[k].pid);
        if (there) continue;
        if (!opened[k].asked && !wild) {
            kprintf("      %s, pid %lu\n", opened[k].name, opened[k].pid);
            expect(false, "a window is gone although nobody closed it", (long)opened[k].pid);
        }
        opened[k].pid = 0;
    }
}
/* What app_window.c promises about its windows at any moment. */
static void inspect(void) {
    int seen[APP_WINDOWS] = {0}, used = 0;
    size_t pages = 0;
    bool visible = false;
    for (int i = 0; i < app_open_count; i++) if (app_order[i] >= 0 && app_order[i] < APP_WINDOWS) seen[app_order[i]]++;
    for (int i = 0; i < APP_WINDOWS; i++) {
        const struct window *w = &app_windows[i];
        used += w->used;
        expect(seen[i] == (w->used ? 1 : 0), "a window is not in the list once", i);
        if (!w->used) continue;
        if (i) pages += w->pages;
        visible = visible || !w->hidden;
        expect(w->x + APP_FRAME_W(w) >= 96 && w->x <= SCREEN_W - 96 && w->y > BAR_H && w->y <= SCREEN_H - TITLE_H, "a window cannot be reached any more", i);
        expect(w->w >= APP_MIN_W && w->h >= APP_MIN_H && w->w <= APP_MAX_W && w->h <= APP_MAX_H, "a window has an impossible size", i);
        expect(w->count <= sizeof w->queue / sizeof *w->queue, "too many events wait", (long)w->count);
    }
    expect(used == app_open_count, "windows that are open and windows in the list", used - app_open_count);
    expect(pages == app_pages, "the memory of the windows is counted wrong", (long)(app_pages - pages));
    expect(!visible || app_focused() >= 0, "there is a window but none has the keyboard", app_open_count);
}

/* ---- what a user does ---- */
static void open_something(void) {
    static const char *const names[] = { "files", "editor", "terminal", "monitor", "settings", "notices", "clock", "uptime", "calc", "ls", "lamps", "lantern", "edit", "date", "te", "s", "o" };
    static const struct { const char *name, *arg; } direct[] = {
        { "files", "/bin" }, { "editor", "/work/text" }, { "monitor", "" }, { "/apps/clock", "" }, { "terminal", "" }, { "apptest", "hold" }, { "apptest", "second" },
        { "apptest", "die" }, { "apptest", "flood" }, { "apptest", "fill" }, { "apptest", "deaf" }, { "settings", "" }, { "launcher", "" }, { "notices", "" } };
    lab_user_opened++;
    if (below(2)) {
        unsigned i = (unsigned)below(sizeof direct / sizeof *direct);
        note('o', (int)i, 0, 0);
        remember();
        app_unlock();
        proc_spawn_detached(direct[i].name, direct[i].arg);
        app_lock();
        return;
    }
    if (below(4)) with(ALT, SPACE); else tap(F1);
    if (!below(4)) return;                  /* and changes their mind, or types too early */
    for (int i = 0; i < 200 && !streq(name_of(app_focused()), "launcher"); i++) let_others(1);
    if (!streq(name_of(app_focused()), "launcher")) return;
    type(names[below(sizeof names / sizeof *names)]);
    for (uint64_t i = below(4); i && !below(3); i--) tap(DOWN);
    tap(ENTER);
}
static const unsigned arrows[] = { UP, LEFT, RIGHT, DOWN };
static void to_the_limit(void) {            /* one window: as far as it goes, then as large or small as it gets, a few times */
    for (uint64_t round = 1 + below(3); round; round--) {
        unsigned there = arrows[below(4)], size = arrows[below(4)];
        for (int i = 0; i < 45; i++) with(ALT, there);
        for (int i = 0; i < 40; i++) with_both(ALT, SHIFT, size);
        for (int i = 0; i < 20 && app_focused() > 0 && app_windows[app_focused()].waiting; i++) let_others(1);     /* its program answers */
        inspect();
    }
}
static void shuffle(void) {                 /* the order of the windows, and who has the keyboard */
    for (uint64_t i = 3 + below(8); i; i--) {
        switch (below(6)) {
        case 0: with(ALT, TAB); break;
        case 1: case 2: with_both(SHIFT, ALT, TAB); break;
        case 3: case 4: with(ALT, M); break;
        default: with(ALT, 2 + (unsigned)below(9));
        }
        inspect();
    }
}
static void arrange(void) {                 /* with keys */
    unsigned arrow = arrows[below(4)];
    uint64_t times = below(4) ? 1 + below(4) : 20 + below(30);
    switch (below(12)) {
    case 9: case 10: to_the_limit(); break;
    case 11: shuffle(); break;
    case 0: case 1: while (times--) with(ALT, arrow); break;
    case 2: case 3: while (times--) { with_both(ALT, SHIFT, arrow); if (!below(4)) { let_others(below(3)); } } break;
    case 4: with(ALT, TAB); break;
    case 5: with_both(SHIFT, ALT, TAB); break;
    case 6: with(ALT, 2 + (unsigned)below(9)); break;
    case 7: if (below(2)) with(ALT, M); else tap(F1 + 2); break;
    default: tap(F1 + 1 + (unsigned)below(2)); break;
    }
}
static void close_something(void) {
    if (!below(4)) { excuse(app_focused()); with_both(ALT, SHIFT, W); return; }
    if (below(2)) with(ALT, W); else tap(F1 + 3);
    if (!below(3) && streq(name_of(app_focused()), "editor")) { let_others(3); if (below(2)) tap(TAB); }
}
static void drag(int from_x, int from_y, bool far) {
    point(from_x, from_y, 0, 0);
    point(from_x, from_y, 1, 0);
    for (uint64_t i = 1 + below(5); i; i--) {
        if (far) point((int)below(3 * SCREEN_W) - SCREEN_W, (int)below(3 * SCREEN_H) - SCREEN_H, 1, 0);
        else point(at_x + (int)below(300) - 150, at_y + (int)below(300) - 150, 1, 0);
        if (below(2)) { let_others(below(3)); }     /* its program may end meanwhile */
        inspect();
    }
    point(at_x, at_y, 0, 0);
}
static void use_pointer(bool wild) {
    int id = below(3) ? app_focused() : any_window();
    if (id <= 0) id = any_window();
    const struct window *w = &app_windows[id];
    int right = w->x + APP_FRAME_W(w), low = w->h;
    switch (below(12)) {
    case 0: point((int)below(SCREEN_W), (int)below(SCREEN_H), 0, 0); return;
    case 1: click((int)below(SCREEN_W), (int)below(BAR_H), 1); return;                      /* the list of windows */
    case 2: point((int)below(SCREEN_W), (int)below(SCREEN_H), 0, (int)below(9) - 4); return;
    case 3: case 4: drag(w->x + 20 + (int)below(60), w->y + 10, !below(3)); return;
    case 5: case 6: drag(right - 4, w->y + APP_FRAME_H(w) - 4, !below(3)); return;
    case 7: click(right - 5 - 14, w->y + 14, 1); return;
    case 8: click(right - 5 - 42, w->y + 14, 1); return;
    case 9: point(right - 5 - 14, w->y + 14, 0, 0); point(right - 5 - 14, w->y + 14, 1, 0); point((int)below(SCREEN_W), (int)below(SCREEN_H), 0, 0); return;     /* let go elsewhere */
    }
    int top = 0;
    if (!wild) {                            /* keep away from the buttons that delete, stop and save */
        if (streq(name_of(id), "files")) low = w->h - 84;
        if (streq(name_of(id), "monitor")) low = w->h - 56;
        if (streq(name_of(id), "editor")) top = 44;
    }
    if (low <= top) return;
    int x = w->x + 1 + (int)below((uint64_t)w->w), y = w->y + TITLE_H + 1 + top + (int)below((uint64_t)(low - top));
    if (!w->hidden && id && id == app_focused()) for (uint64_t i = 1 + below(2); i; i--) click(x, y, below(5) ? 1 : 1 + (unsigned)below(7));
}
static void random_text(uint64_t n, bool any) {
    static const char safe[] = "abcdefghijklmnopqrstuvwxyz0123456789 .-", all[] = "abcdefghijklmnopqrstuvwxyz /|&;'\\=[],.-0123456789";
    for (; n; n--) type((char[]){ any ? all[below(sizeof all - 1)] : safe[below(sizeof safe - 1)], '\0' });
}
static void type_something(bool wild) {
    static const unsigned move[] = { UP, DOWN, LEFT, RIGHT, PAGE_UP, PAGE_DOWN, HOME, END };
    static const unsigned more[] = { ENTER, TAB, BACKSPACE, DELETE, ESC, SPACE, W, N, 19 /* r */ };
    static const char *const lines[] = { "ls /bin", "ls -l / | sort", "cat /home/welcome | wc", "find / | wc", "spin", "sleep 1 &", "echo a b c | upper", "tooltest", "calc 6*7", "exit",
                                         "cp /bin/ls /work/ls", "sort /work/ls | wc", "hexdump /bin/ls", "help", "ps", "log", "cat", "lantern", "run nothing | ls" };
    const char *name = name_of(app_focused());
    uint64_t n = 1 + below(12);
    if (app_focused() <= 0) { random_text(n, false); return; }  /* the console: nobody reads that in the laboratory */
    if (wild && below(3)) {                                     /* anything, anywhere */
        for (; n; n--) switch (below(5)) {
            case 0: tap(move[below(8)]); break;
            case 1: tap(more[below(9)]); break;
            case 2: with(CTRL, 16 + (unsigned)below(35)); break;
            case 3: with(SHIFT, 2 + (unsigned)below(50)); break;
            default: random_text(1 + below(4), true);
        }
        return;
    }
    if (streq(name, "terminal")) {
        switch (below(8)) {
        case 0: with(CTRL, 46 /* c */); break;
        case 1: tap(move[below(8)]); break;
        case 2: if (!below(4)) with(CTRL, 32 /* d */); else with(CTRL, 38 /* l */); break;
        case 3: random_text(n, false); tap(ENTER); break;
        default: type(lines[below(sizeof lines / sizeof *lines)]); tap(ENTER);
        }
    } else if (streq(name, "launcher")) {
        if (!below(4)) tap(ESC); else { random_text(below(3), false); if (below(2)) tap(ENTER); }
    } else if (streq(name, "files")) {
        for (; n; n--) tap(below(6) ? move[below(8)] : below(3) ? ENTER : BACKSPACE);
    } else if (streq(name, "settings")) {
        for (; n; n--) tap(below(3) ? TAB : below(2) ? ENTER : move[below(4)]);
    } else if (streq(name, "editor") && streq(app_windows[app_focused()].title, "text - editor")) {     /* our own file */
        if (!below(4)) with(CTRL, 31 /* s */); else random_text(n * 3, true);
        if (!below(3)) tap(ENTER);
    } else for (; n; n--) tap(move[below(8)]);                  /* only looks around */
}
void lab_user_act(bool wild) {
    if (!screen_active()) return;
    lab_user_acts++;
    app_lock();
    missed(wild);
    remember();
    switch (below(10)) {
    case 0: case 1: open_something(); break;
    case 2: case 3: arrange(); break;
    case 4: close_something(); break;
    case 5: case 6: case 7: use_pointer(wild); break;
    default: type_something(wild);
    }
    remember();
    inspect();
    app_unlock();
    if (!below(40)) lab_user_picture();
}

/* ---- the end of the day ---- */
static bool gone(int id, uint64_t pid) {
    app_lock();
    bool there = app_windows[id].used && app_process_pid(app_windows[id].owner) == pid;
    app_unlock();
    return !there;
}
static bool goes(int id, uint64_t pid, int limit) {
    for (int i = 0; i < limit && !gone(id, pid); i++) thread_sleep(1);
    return gone(id, pid);
}
/* Asks each window to close; an editor with changes asks back, and "Discard" is one Tab away. A program
 * that does not listen is stopped with Alt+Shift+W, or by asking again after two seconds. Whatever is left
 * then has found a way not to be closed. */
void lab_user_close_all(void) {
    if (!screen_active()) return;
    int stubborn = 0, quiet = 0;
    for (int round = 0; round < 400 && quiet < 5; round++) {
        app_lock();
        missed(true);
        int id = app_focused();
        if (id <= 0 && (id = any_window()) > 0) {       /* only hidden ones are left, or the console is in front */
            for (int i = 0; i < APP_WINDOWS && app_focused() != id; i++) with(ALT, TAB);
            expect(app_focused() == id, "Alt+Tab does not reach a window", id);
        }
        if (id <= 0) { app_unlock(); quiet++; thread_sleep(3); continue; }
        quiet = 0;
        uint64_t pid = app_process_pid(app_windows[id].owner);
        bool editor = streq(name_of(id), "editor");
        with(ALT, W);
        remember();
        app_unlock();
        if (goes(id, pid, editor ? 30 : 60)) continue;
        if (editor) {
            app_lock();
            if (app_focused() == id) { tap(TAB); tap(ENTER); }
            app_unlock();
            if (goes(id, pid, 200)) continue;
        }
        bool patient = !below(6);
        if (patient) thread_sleep(210);
        app_lock();
        if (app_focused() == id) { if (patient) with(ALT, W); else with_both(ALT, SHIFT, W); }
        app_unlock();
        if (goes(id, pid, 300) || ++stubborn < 40) continue;
        expect(false, "a window that cannot be closed", id);
        proc_kill(pid, 0);
    }
    app_lock();
    for (int k = 0; k < MAX_PROCS; k++) opened[k].pid = 0;
    app_unlock();
}
/* The picture after drawing all of it. Drawing any part of it again must not change a single pixel. */
static struct rect part(void) {
    const struct window *w = &app_windows[app_order[below((uint64_t)app_open_count)]];      /* mostly around the edges of a window */
    int x = w->x - 14 + (int)below((uint64_t)APP_FRAME_W(w) + 28), y = w->y - 4 + (int)below((uint64_t)APP_FRAME_H(w) + 18);
    if (below(2)) x = w->x + (below(2) ? APP_FRAME_W(w) - 16 : 0) + (int)below(16);
    if (below(2)) y = w->y + (below(3) ? APP_FRAME_H(w) - 16 : below(2) ? TITLE_H - 4 : 0) + (int)below(16);
    int size = (int)below(4);
    return (struct rect){ x, y, 1 + (int)below(size > 1 ? 4 : size ? 12 : 400), 1 + (int)below(size > 1 ? 4 : size ? 12 : 200) };
}
static bool differs(const uint32_t *was, const char *when) {
    const struct surface *f = screen_front();
    int x0 = SCREEN_W, y0 = SCREEN_H, x1 = -1, y1 = -1;
    uint32_t bad_was = 0, bad_is = 0;
    for (int y = 0; y < SCREEN_H; y++) for (int x = 0; x < SCREEN_W; x++) if (was[y * SCREEN_W + x] != f->px[y * f->stride + x]) {
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) { y0 = y; bad_was = was[y * SCREEN_W + x]; bad_is = f->px[y * f->stride + x]; }
        y1 = y;
    }
    if (x1 >= 0 && !app_toasts_changed) kprintf("      %s: different from %d,%d to %d,%d, first 0x%x, not 0x%x\n", when, x0, y0, x1, y1, bad_was, bad_is);
    return x1 >= 0 && !app_toasts_changed;  /* a message that has just arrived is drawn with the next picture */
}
/* Only what has changed is drawn again. If something was forgotten, drawing everything gives another picture. */
void lab_user_picture(void) {
    const size_t pages = ((size_t)SCREEN_W * SCREEN_H * 4 + PAGE_MASK) / PAGE_SIZE;
    uint64_t pa = screen_active() ? pmm_alloc_contig(pages) : 0;
    if (!pa) return;                        /* no screen, or no room for a copy of it just now */
    uint32_t *was = (uint32_t *)P2V(pa);
    const struct surface *f = screen_front();
    app_lock();
    app_toast_tick();
    app_present();
    for (int y = 0; y < SCREEN_H; y++) memcpy(was + y * SCREEN_W, f->px + y * f->stride, SCREEN_W * 4);
    app_damage((struct rect){ 0, 0, SCREEN_W, SCREEN_H });
    app_present();
    bool wrong = differs(was, "all drawn again");
    for (int i = 0; i < 40 && !wrong && app_open_count; i++) { app_damage(part()); app_present(); }
    if (!wrong) wrong = differs(was, "parts drawn again");
    int n = app_open_count;
    app_unlock();
    for (size_t i = 0; i < pages; i++) pmm_free(pa + i * PAGE_SIZE);
    expect(!wrong, "the screen does not show what is there; windows", n);
}
