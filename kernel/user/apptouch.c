/* Parts of a window on a phone. See app.h. */
#include "app.h"

void app_tell_keyboard(struct app *a) { a->told = !a->told; }

/* ---- drawing ---- */
void app_big(struct app *a, int x, int y, const char *s, uint32_t color, int scale) {
    if (app_seen(a, (struct rect){ x, y, app_length(s) * FONT_W * scale, FONT_H * scale })) gfx_text(&a->s, x, y, s, color, scale);
}
static void stroke(struct app *a, int x0, int y0, int x1, int y1, uint32_t ink) {      /* two points wide */
    gfx_line(&a->s, x0, y0, x1, y1, ink);
    gfx_line(&a->s, x0 + 1, y0, x1 + 1, y1, ink);
    gfx_line(&a->s, x0, y0 + 1, x1, y1 + 1, ink);
}
bool app_sign(struct app *a, struct rect r, char which, uint32_t ink) {
    int x = r.x + r.w / 2, y = r.y + r.h / 2;
    switch (which) {
    case 1: stroke(a, x + 3, y - 8, x - 5, y, ink); stroke(a, x - 5, y, x + 3, y + 8, ink); return true;
    case 2: gfx_fill(&a->s, (struct rect){ x - 8, y - 1, 16, 2 }, ink); gfx_fill(&a->s, (struct rect){ x - 1, y - 8, 2, 16 }, ink); return true;
    case 3: stroke(a, x - 8, y + 4, x, y - 4, ink); stroke(a, x, y - 4, x + 8, y + 4, ink); return true;
    case 4: stroke(a, x - 8, y - 4, x, y + 4, ink); stroke(a, x, y + 4, x + 8, y - 4, ink); return true;
    case 5:                                 /* a wedge to the left with a cross in it */
        stroke(a, x - 13, y, x - 6, y - 8, ink); stroke(a, x - 13, y, x - 6, y + 8, ink);
        gfx_fill(&a->s, (struct rect){ x - 6, y - 8, 18, 2 }, ink); gfx_fill(&a->s, (struct rect){ x - 6, y + 8, 18, 2 }, ink);
        gfx_fill(&a->s, (struct rect){ x + 11, y - 8, 2, 18 }, ink);
        stroke(a, x - 1, y - 3, x + 6, y + 4, ink); stroke(a, x + 6, y - 3, x - 1, y + 4, ink);
        return true;
    }
    return false;
}

/* ---- text ---- */
int app_wrap(struct app *a, int x, int y, int cols, int most, const char *s, uint32_t ink) {
    int line = 0;
    for (; *s && line < most; line++) {
        int take = app_length(s);
        if (take > cols) for (take = cols; take > cols / 2 && s[take] != ' ';) take--;      /* between two words, where possible */
        for (int i = 0; i < take && ink != APP_COUNT_ONLY; i++) gfx_glyph(&a->s, x + i * FONT_W, y + line * APP_LINE, s[i], ink, 1);
        s += take;
        while (*s == ' ') s++;
    }
    return line;
}
void app_head(struct app *a, int left, int right, const char *title, const char *more) {
    int cols = (a->w - left - right) / FONT_W;
    app_text_fit(a, left, more ? 11 : 20, cols, title, C_BRIGHT);
    if (more) app_text_fit(a, left, 29, cols, more, C_DIM);
    app_line(a, TOUCH_HEAD - 1);
}
struct rect app_beside(const struct app *a, int y, int n, int i) {
    int wide = (a->w - 2 * TOUCH_SIDE - (n - 1) * TOUCH_GAP) / n;
    return (struct rect){ TOUCH_SIDE + i * (wide + TOUCH_GAP), y, wide, TOUCH_HIGH };
}

/* ---- questions and messages ---- */
void app_quiet(struct app *a) {
    a->kept.e = a->e;
    a->kept.pressed = a->pressed;
    a->kept.released = a->released;
    a->e.type = APP_NONE;
    a->pressed = a->released = false;
    a->quiet = true;
}
void app_loud(struct app *a) {
    a->e = a->kept.e;
    a->pressed = a->kept.pressed;
    a->released = a->kept.released;
    a->quiet = false;
    a->parts = 0;                           /* only the parts of the question count, for Tab too */
}
int app_sheet(struct app *a, int high) {
    struct rect r = { 0, a->h - high, a->w, high + 16 };        /* the lower corners are below the window */
    app_round(a, r, 16, C_LINE);
    app_round(a, (struct rect){ r.x, r.y + 1, r.w, r.h }, 16, C_RAISED);
    return a->h - high + TOUCH_SIDE;
}
bool app_outside(struct app *a, int high) {
    if (!a->pressed || a->my >= a->h - high) return false;
    a->pressed = false;
    return true;
}
void app_say(struct app *a, const char *text, uint32_t ink) {
    int cols = (a->w - 2 * TOUCH_SIDE - 28) / FONT_W, high = app_wrap(a, 0, 0, cols, 3, text, APP_COUNT_ONLY) * APP_LINE + 24;
    struct rect r = { TOUCH_SIDE, a->h - high - TOUCH_SIDE, a->w - 2 * TOUCH_SIDE, high };
    if (!app_seen(a, r)) return;
    app_box(a, r, C_LINE, C_RAISED);
    app_wrap(a, r.x + 14, r.y + 13, cols, 3, text, ink);
}
