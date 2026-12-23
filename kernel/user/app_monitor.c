/* The system monitor: what runs, what it uses, and a way to stop it. */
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
static void row(struct app *app, int i, struct rect r, uint32_t ink) {
    const struct item *it = &items[i];
    struct app_str pid = {0}, cpu = {0}, time = {0}, mem = {0};
    app_add_number(&pid, it->p.pid, 1, ' ');
    right(r.x + 32, r.y, &pid, C_DIM);
    app_text(app, r.x + 56, r.y, it->p.name, it->p.finished ? C_DIM : ink);
    app_add_number(&cpu, (uint64_t)it->percent, 1, ' ');
    app_add(&cpu, "%");
    right(CPU_X, r.y, &cpu, it->percent >= 50 ? app->look.colour : ink);
    app_add_number(&time, it->p.cpu_us / 1000000, 1, ' ');
    app_add(&time, ".");
    app_add_number(&time, it->p.cpu_us / 100000 % 10, 1, ' ');
    app_add(&time, " s");
    right(TIME_X, r.y, &time, ink);
    app_add_number(&mem, it->p.pages * USER_PAGE / 1024, 1, ' ');
    app_add(&mem, " KiB");
    right(r.x + r.w, r.y, &mem, ink);
}
static const char *name_of(uint64_t pid) {
    for (int i = 0; i < count; i++) if (items[i].p.pid == pid) return items[i].p.name;
    return NULL;
}
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    if (!app_open(&a, "monitor", 560, 400, APP_RESIZABLE)) return 1;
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
