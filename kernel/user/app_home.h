/* The home screen of a phone, for the launcher: the time, the date, and an icon with a name for each program. */
#ifndef OPENOS_APP_HOME_H
#define OPENOS_APP_HOME_H
#include "app_icons.h"
#include "lib/tool_date.h"
#define HOME_MOST  80
#define HOME_NAME  11                       /* with the end marker: as long as a name can be under an icon */
#define HOME_CELL_W 85
#define HOME_CELL_H 104
#define HOME_TOP   142                      /* the first row of icons; above it are the time and the date */
#define HOME_NOTE  (3 * 100)                /* so long the pressed icon stays lit while its program starts */

struct home {
    struct { char name[HOME_NAME]; int program; const struct icon *icon; } cells[HOME_MOST];     /* program: its place in the caller's list */
    int count, at, starting;                /* at: points scrolled; starting: the icon that was pressed, or -1 */
    int64_t started;
    char time[16], date[40];
};

static inline int home_columns(int w) { int n = (w - 2 * TOUCH_GAP) / HOME_CELL_W; return n < 1 ? 1 : n; }
/* The cell of icon i in a window w points wide, before scrolling. The columns stand in the middle. */
static inline struct rect home_cell(int w, int i) {
    int n = home_columns(w), left = (w - n * HOME_CELL_W) / 2;
    return (struct rect){ left + i % n * HOME_CELL_W, HOME_TOP + i / n * HOME_CELL_H, HOME_CELL_W, HOME_CELL_H };
}
static inline int home_height(int w, int count) { int n = home_columns(w); return HOME_TOP + (count + n - 1) / n * HOME_CELL_H; }

/* Programs with an icon of their own come first and always in the same order. The others follow with a letter. */
static void home_put(struct home *h, const char *name, int program, const struct icon *icon) {
    if (h->count == HOME_MOST) return;
    app_copy(h->cells[h->count].name, name, HOME_NAME);
    h->cells[h->count].program = program;
    h->cells[h->count++].icon = icon;
}
static void home_fill(struct home *h, const char *const *names, int count) {
    const int known = sizeof icons / sizeof *icons;
    h->count = 0;
    for (int k = 0; k < known; k++) for (int i = 0; i < count; i++) if (same(names[i], icons[k].name)) home_put(h, names[i], i, &icons[k]);
    for (int i = 0; i < count; i++) {
        bool mine = false;
        for (int k = 0; k < known; k++) mine = mine || same(names[i], icons[k].name);
        if (!mine) home_put(h, names[i], i, NULL);
    }
}

static void home_clock(struct app *a, struct home *h) {        /* the texts at the top; drawn again only when they are new */
    struct tool_date d = tool_date((uint64_t)sys_time());
    struct app_str time = {0}, date = {0};
    bool twelve = a->look.clock == APP_CLOCK_12;
    app_add_number(&time, twelve ? (d.hour + 11) % 12 + 1 : d.hour, twelve ? 1 : 2, '0');
    app_add(&time, ":");
    app_add_number(&time, d.minute, 2, '0');
    app_add(&date, tool_weekdays[d.weekday]); app_add(&date, " ");
    app_add_number(&date, d.day, 1, ' '); app_add(&date, " ");
    app_add(&date, tool_months[d.month]);
    if (same(time.s, h->time) && same(date.s, h->date)) return;
    app_copy(h->time, time.s, sizeof h->time);
    app_copy(h->date, date.s, sizeof h->date);
    app_dirty(a, (struct rect){ 0, 0, a->w, HOME_TOP - h->at });
}
static uint64_t home_wait(const struct home *h) {               /* until the next minute, or until a pressed icon goes dark */
    int64_t minute = (60 - sys_time() % 60) * 100 + 5, lit = h->started + HOME_NOTE - sys_ticks();
    return (uint64_t)(h->starting < 0 || lit > minute ? minute : lit > 0 ? lit : 0);
}
static struct rect home_place(const struct app *a, const struct home *h, int i) {
    struct rect r = home_cell(a->w, i);
    r.y -= h->at;
    return r;
}
static void home_icon(struct app *a, const struct home *h, int i, bool lit) {
    struct rect r = home_place(a, h, i);
    if (!app_seen(a, r)) return;
    const struct icon *icon = h->cells[i].icon;
    const char *name = h->cells[i].name;
    int x = r.x + (r.w - ICON) / 2, y = r.y + 6;           /* room for the frame of a lit one */
    if (lit) app_round(a, (struct rect){ x - 4, y - 4, ICON + 8, ICON + 8 }, 18, C_LINE);
    app_round(a, (struct rect){ x, y, ICON, ICON }, 14, icon ? icon->ground : I_PLAIN);
    if (icon) icon->draw(&a->s, x, y, icon->ground);
    else {
        char letter[2] = { name[0] >= 'a' && name[0] <= 'z' ? (char)(name[0] - 32) : name[0], '\0' };
        app_big(a, x + ICON / 2 - FONT_W, y + ICON / 2 - FONT_H, letter, C_BRIGHT, 2);
    }
    app_text(a, r.x + (r.w - app_length(name) * FONT_W) / 2, y + ICON + 9, name, lit ? C_BRIGHT : C_TEXT);
}
/* Everything on the screen. Returns the program whose icon was pressed, or -1. */
static int home_draw(struct app *a, struct home *h) {
    int most = home_height(a->w, h->count) - a->h, was = h->at, chosen = -1;
    home_clock(a, h);
    if (a->e.type == APP_WHEEL) h->at -= a->e.x;
    if (h->at > most) h->at = most;
    if (h->at < 0) h->at = 0;
    if (h->at != was) app_dirty_all(a);
    if (h->starting >= 0 && ((a->e.type == APP_FOCUS && !a->active) || sys_ticks() - h->started >= HOME_NOTE)) {
        app_dirty(a, home_place(a, h, h->starting));
        h->starting = -1;
    }
    int digits = app_length(h->time) * 4 * FONT_W;
    app_big(a, (a->w - digits) / 2, 32 - h->at, h->time, C_BRIGHT, 4);
    app_text(a, (a->w - app_length(h->date) * FONT_W) / 2, 104 - h->at, h->date, C_DIM);
    for (int i = 0; i < h->count; i++) {
        unsigned look;
        if (app_area(a, home_place(a, h, i), &look) && h->starting < 0) {
            chosen = h->cells[i].program;
            h->starting = i;
            h->started = sys_ticks();
            app_dirty(a, home_place(a, h, i));
        }
        home_icon(a, h, i, look || h->starting == i);
    }
    return chosen;
}
#endif
