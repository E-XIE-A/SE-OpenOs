/* The history of notifications, the newest first. */
#include "app.h"
static struct app_note notes[32];
static int count;
static uint64_t next = 1;
static struct app a;
static struct app_list list;

static void load(void) {
    struct app_note n;
    for (int64_t rc; (rc = sys_app_notes(next, &n)) > 0; next = (uint64_t)rc) {
        for (int i = count < 32 ? count++ : 31; i > 0; i--) notes[i] = notes[i - 1];
        notes[0] = n;
    }
}
static void add_age(struct app_str *s, uint64_t ticks) {
    uint64_t t = ((uint64_t)sys_ticks() - ticks) / 100;
    if (t < 60) { app_add(s, "just now"); return; }
    app_add_number(s, t < 3600 ? t / 60 : t / 3600, 1, ' ');
    app_add(s, t < 3600 ? " min ago" : " h ago");
}
static void row(struct app *app, int i, struct rect r, uint32_t ink) {
    struct app_str age = {0};
    add_age(&age, notes[i].ticks);
    app_text(app, r.x, r.y, notes[i].from, C_DIM);
    app_text_fit(app, r.x + 14 * FONT_W, r.y, r.w / FONT_W - 14 - 12, notes[i].text, ink);
    app_text(app, r.x + r.w - age.n * FONT_W, r.y, age.s, C_DIM);
}
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    if (!app_open(&a, "notices", 620, 380, 0)) return 1;
    while (app_next(&a, 100) && !a.closing) {
        load();
        if (app_key_is(&a, APP_KEY_ESC, 0)) break;
        app_list(&a, (struct rect){ 8, 8, a.w - 16, a.h - 80 }, &list, count, row);
        if (!count) { app_text(&a, 20, 14, "No messages yet.", C_DIM); continue; }
        app_line(&a, a.h - 64);
        const char *s = notes[list.selected].text;                      /* the chosen one in full */
        int cols = (a.w - 40) / FONT_W;
        for (int line = 0; line < 2 && *s; line++) {
            int take = app_length(s);
            if (take > cols) for (take = cols; take > cols / 2 && s[take] != ' ';) take--;
            for (int i = 0; i < take; i++) gfx_glyph(&a.s, 20 + i * FONT_W, a.h - 52 + line * APP_LINE, s[i], C_TEXT, 1);
            s += take;
            while (*s == ' ') s++;
        }
    }
    app_shut(&a);
    return 0;
}
