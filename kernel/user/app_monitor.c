/* The system monitor: what runs, what it uses, and a way to stop it. On a phone a tap on a program shows
 * the numbers that do not fit into its row, and the button that stops it. */
#include "app.h"
struct item { struct proc_entry p; int percent; };
static struct item items[32], old[32];
static int count, old_count;
static int64_t taken_at;
static struct app a;
static struct app_list list;
static bool asking;
static uint64_t target;                     /* the pid the question is about */
static const char *note;

static void sample(void) {
    int64_t now = sys_ticks(), span = now - taken_at;
    if (count && span < 50) return;
    uint64_t chosen = list.selected < count ? items[list.selected].p.pid : 0;
    memcpy(old, items, sizeof old);
    old_count = count;
    count = 0;
    struct proc_entry e;
    for (uint64_t i = 0; count < 32; i++) {
        int64_t rc = sys_procs(i, &e);
        if (rc == E_INVAL) break;
        if (rc) continue;
        struct item it = { e, 0 };
        for (int k = 0; k < old_count; k++)
            if (old[k].p.pid == e.pid && span > 0) it.percent = (int)((e.cpu_us - old[k].p.cpu_us) / 100 / (uint64_t)span);
        if (it.percent > 100) it.percent = 100;
        int at = count++;
        for (; at > 0 && items[at - 1].p.pid > e.pid; at--) items[at] = items[at - 1];
        items[at] = it;
    }
    for (int i = 0; i < count; i++) if (items[i].p.pid == chosen) list.selected = i;
    taken_at = now;
}
static void right(int x, int y, const struct app_str *s, uint32_t ink) { app_text(&a, x - s->n * FONT_W, y, s->s, ink); }
#define CPU_X  300                          /* right edges of the columns */
#define TIME_X 400
static void add_time(struct app_str *s, uint64_t us) {
    app_add_number(s, us / 1000000, 1, ' ');
    app_add(s, ".");
    app_add_number(s, us / 100000 % 10, 1, ' ');
    app_add(s, " s");
}
static void row(struct app *app, int i, struct rect r, uint32_t ink) {
    const struct item *it = &items[i];
    struct app_str pid = {0}, cpu = {0}, time = {0}, mem = {0};
    app_add_number(&pid, it->p.pid, 1, ' ');
    right(r.x + 32, r.y, &pid, C_DIM);
    app_text(app, r.x + 56, r.y, it->p.name, it->p.finished ? C_DIM : ink);
    app_add_number(&cpu, (uint64_t)it->percent, 1, ' ');
    app_add(&cpu, "%");
    right(CPU_X, r.y, &cpu, it->percent >= 50 ? app->look.colour : ink);
    add_time(&time, it->p.cpu_us);
    right(TIME_X, r.y, &time, ink);
    app_add_number(&mem, it->p.pages * USER_PAGE / 1024, 1, ' ');
    app_add(&mem, " KiB");
    right(r.x + r.w, r.y, &mem, ink);
}
static const char *name_of(uint64_t pid) {
    for (int i = 0; i < count; i++) if (items[i].p.pid == pid) return items[i].p.name;
    return NULL;
}

/* ---- on a phone ---- */
#define BAR_W 96                            /* the bar for the processor, at the end of a row */
struct words { struct app_str name, more, cpu; int bar; };         /* what a row shows */
static struct words words_of(const struct item *it) {
    struct words w = {0};
    app_add(&w.name, it->p.name);
    if (it->p.finished) app_add(&w.more, "finished");
    else { app_add_number(&w.more, it->p.pages * USER_PAGE / 1024, 1, ' '); app_add(&w.more, " KiB"); }
    app_add_number(&w.cpu, (uint64_t)it->percent, 1, ' ');
    app_add(&w.cpu, "%");
    w.bar = it->percent * BAR_W / 100;
    return w;
}
static void phone_row(struct app *app, int i, struct rect r, uint32_t ink) {
    struct words w = words_of(&items[i]);
    int end = r.x + r.w;
    app_text(app, r.x, r.y + 11, w.name.s, items[i].p.finished ? C_DIM : ink);
    app_text(app, r.x, r.y + 29, w.more.s, C_DIM);
    app_text(app, end - w.cpu.n * FONT_W, r.y + 11, w.cpu.s, items[i].percent >= 50 ? app->look.colour : ink);
    app_round(app, (struct rect){ end - BAR_W, r.y + 35, BAR_W, 4 }, 2, C_EDGE);
    if (w.bar) app_round(app, (struct rect){ end - BAR_W, r.y + 35, w.bar < 4 ? 4 : w.bar, 4 }, 2, items[i].percent >= 50 ? app->look.colour : C_DIM);
}
static bool alike(const struct words *x, const struct words *y) { return x->bar == y->bar && same(x->name.s, y->name.s) && same(x->more.s, y->more.s) && same(x->cpu.s, y->cpu.s); }
#define SHEET_HIGH (2 * TOUCH_SIDE + 62 + TOUCH_HIGH)
static void sheet(void) {
    const struct item *it = NULL;
    for (int i = 0; i < count; i++) if (items[i].p.pid == target) it = &items[i];
    int y = app_sheet(&a, SHEET_HIGH);
    struct app_str s = {0};
    bool off = !it || it->p.finished || target == (uint64_t)sys_getpid();
    app_text(&a, TOUCH_SIDE, y, it ? it->p.name : "It has ended.", C_BRIGHT);
    if (it) {
        app_add(&s, "pid ");
        app_add_number(&s, target, 1, ' ');
        app_add(&s, ", ");
        add_time(&s, it->p.cpu_us);
        app_add(&s, " of processor time");
    }
    static struct app_str was;              /* the time goes on while the panel is open */
    if (!same(s.s, was.s)) app_dirty(&a, (struct rect){ 0, y, a.w, 36 });
    was = s;
    app_text(&a, TOUCH_SIDE, y + 20, s.s, C_DIM);
    app_text(&a, TOUCH_SIDE, y + 38, off ? "" : "Unsaved work in it would be lost.", C_DIM);
    struct rect no = app_beside(&a, y + 62, 2, 0), yes = app_beside(&a, y + 62, 2, 1);
    if (app_button(&a, no.x, no.y, no.w, "Close", APP_PLAIN) || app_key_is(&a, APP_KEY_ESC, 0) || app_outside(&a, SHEET_HIGH)) asking = false;
    else if (app_button(&a, yes.x, yes.y, yes.w, "Stop", off ? APP_OFF : APP_DANGER)) {
        note = sys_app_stop((int64_t)target, 0) ? "It could not be stopped." : "Stopped.";
        asking = false;
        taken_at = 0;
    }
}
static int phone(void) {
    static struct words shown[32];
    int shown_count = 0;
    a.sparing = true;
    while (app_next(&a, a.active ? 100 : APP_FOREVER) && !a.closing) {          /* behind another window it rests */
        bool was = asking;
        const char *said = note;
        sample();
        for (int i = 0; i < count; i++) {
            struct words w = words_of(&items[i]);
            if (i >= shown_count || !alike(&w, &shown[i])) app_list_dirty(&a, &list, i);
            shown[i] = w;
        }
        struct app_str s = {0};
        app_add_number(&s, (uint64_t)count, 1, ' ');
        app_add(&s, count == 1 ? " program" : " programs");
        if (count != shown_count) app_dirty(&a, (struct rect){ 0, 0, a.w, TOUCH_HEAD });
        shown_count = count;
        app_head(&a, TOUCH_SIDE, TOUCH_CORNER, "Running now", s.s);
        if (asking) app_quiet(&a);
        if (a.pressed || a.e.type == APP_KEY) note = NULL;
        list.marked = asking;
        int opened = app_list(&a, (struct rect){ 0, TOUCH_HEAD, a.w, a.h - TOUCH_HEAD }, &list, count, phone_row);
        if (asking) { app_loud(&a); sheet(); }
        else if (opened >= 0) { asking = true; target = items[opened].p.pid; }
        else if (note) app_say(&a, a.h, note, C_TEXT);
        if (was != asking) a.focus = 0;
        if (was != asking || said != note) app_dirty_all(&a);
    }
    app_shut(&a);
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    if (!app_open(&a, "monitor", 560, 400, APP_RESIZABLE)) return 1;
    if (a.look.touch) return phone();
    while (app_next(&a, 100) && !a.closing) {
        sample();
        if (asking && !name_of(target)) asking = false;
        app_text(&a, 20 + 32 - 24, 14, "pid", C_DIM);
        app_text(&a, 20 + 56, 14, "name", C_DIM);
        app_text(&a, CPU_X - 24, 14, "cpu", C_DIM);
        app_text(&a, TIME_X - 64, 14, "cpu time", C_DIM);
        app_text(&a, a.w - 20 - 48, 14, "memory", C_DIM);
        app_line(&a, 43);
        struct rect r = { 8, 50, a.w - 16, a.h - 50 - 56 };
        int y = a.h - 38;
        app_line(&a, a.h - 49);
        if (asking) {
            struct app_event e = a.e;
            a.e.type = APP_NONE;
            app_list(&a, r, &list, count, row);
            a.e = e;
            a.parts = 0;
            struct app_str s = {0};
            app_add(&s, "Stop ");
            app_add(&s, name_of(target));
            app_add(&s, "? Unsaved work in it is lost.");
            int cancel = a.w - 16 - app_button_width("Cancel"), stop = cancel - 8 - app_button_width("Stop");
            app_text_fit(&a, 20, y + 6, (stop - 28) / FONT_W, s.s, C_BRIGHT);
            if (app_button(&a, cancel, y, 0, "Cancel", APP_PLAIN) || app_key_is(&a, APP_KEY_ESC, 0)) { asking = false; a.focus = 0; app_redraw(&a); }
            else if (app_button(&a, stop, y, 0, "Stop", APP_DANGER)) {
                note = sys_app_stop((int64_t)target, 0) ? "It could not be stopped." : "Stopped.";
                asking = false;
                a.focus = 0;
                taken_at = 0;
                app_redraw(&a);
            }
            continue;
        }
        app_list(&a, r, &list, count, row);
        uint64_t pid = count ? items[list.selected].p.pid : 0;
        bool other = pid && pid != (uint64_t)sys_getpid() && !items[list.selected].p.finished;
        struct app_str s = {0};
        app_add_number(&s, (uint64_t)count, 1, ' ');
        app_add(&s, count == 1 ? " program" : " programs");
        app_text(&a, 20, y + 6, note ? note : s.s, C_DIM);
        bool want = app_key_is(&a, APP_KEY_DELETE, 0);
        if (a.e.type == APP_KEY || a.pressed) note = NULL;
        if ((app_button(&a, a.w - 16 - app_button_width("Stop"), y, 0, "Stop", other ? APP_PLAIN : APP_OFF) || want) && other) {
            target = pid;
            asking = true;
            a.focus = 0;
            app_redraw(&a);
        }
    }
    app_shut(&a);
    return 0;
}
