/* The open windows as a list of cards: a tap brings one to the front, its cross asks it to close. The
 * names come from the kernel, so a program cannot pass for another one here. */
#include "phone.h"

#define HEAD   40                           /* points for the heading: the first cross stays clear of PHONE_CORNER */
#define CARD_H 56
#define PITCH  64
#define SIDE   12
#define CROSS  48                           /* the part at the right that closes */
static bool shown, stale;
static int scrolled, pressed = -1;          /* pressed: card * 2 + 1 for its cross */
static int asked = -1;                      /* the window whose cross was tapped last */

static struct rect area(void) { return (struct rect){ 0, PHONE_STATUS + HEAD, SCREEN_W, phone_space(false) - HEAD }; }
/* The home screen has a button of its own. The last used comes first, and hidden ones are at the end by themselves. */
int phone_list_ids(int out[APP_WINDOWS]) {
    int n = 0, home = app_home();
    for (int i = app_open_count - 1; i >= 0; i--) if (app_order[i] != home) out[n++] = app_order[i];
    return n;
}
struct rect phone_list_card(int i) { return (struct rect){ SIDE, area().y + 4 + i * PITCH - scrolled, SCREEN_W - 2 * SIDE, CARD_H }; }
static int at(int x, int y) {
    int ids[APP_WINDOWS], n = phone_list_ids(ids);
    if (y < area().y) return -1;
    for (int i = 0; i < n; i++) {
        struct rect r = phone_list_card(i);
        if (x < r.x || y < r.y || x >= r.x + r.w || y >= r.y + r.h) continue;
        return i * 2 + (ids[i] && x >= r.x + r.w - CROSS);      /* the console cannot be closed */
    }
    return -1;
}

bool phone_list_shown(void) { return shown; }
void phone_list_show(bool on) {
    if (on == shown) return;
    shown = stale = on;
    scrolled = 0;
    pressed = asked = -1;
    app_tabs_changed = true;
}
void phone_list_scroll(int points) {
    int ids[APP_WINDOWS], most = phone_list_ids(ids) * PITCH + 4 - area().h, to = scrolled - points;
    if (most < 0) most = 0;
    to = to < 0 ? 0 : to > most ? most : to;
    stale = stale || to != scrolled;
    scrolled = to;
}
void phone_list_press(int x, int y) {       /* the finger is here; -1, -1: nowhere */
    int now = x < 0 ? -1 : at(x, y);
    stale = stale || now != pressed;
    pressed = now;
}
void phone_list_tap(int x, int y) {
    int ids[APP_WINDOWS], hit = at(x, y);
    phone_list_ids(ids);
    phone_list_press(-1, -1);
    if (hit < 0) phone_list_show(false);
    else if (hit & 1) { asked = ids[hit / 2]; app_ask_to_close(asked); }
    else app_raise(ids[hit / 2]);           /* this closes the list */
}
void phone_list_tick(void) {
    if (asked < 0) return;
    struct window *w = &app_windows[asked];
    if (!w->used) asked = -1;
    else if (w->refused) app_raise(asked);  /* it has something to say, about unsaved work perhaps */
}

static void draw_card(struct surface *s, int i, int id) {
    struct rect r = phone_list_card(i);
    const struct window *w = &app_windows[id];
    const char *name = app_name_of(id), *title = id ? w->title : "commands for the system";
    int cols = (r.w - 16 - CROSS) / FONT_W;
    if (streq(name, title)) title = "";
    gfx_round(s, r, 8, C_EDGE);
    gfx_round(s, (struct rect){ r.x + 1, r.y + 1, r.w - 2, r.h - 2 }, 7, pressed == i * 2 ? C_EDGE : C_KEY_DARK);
    if (id == app_focused()) gfx_fill(s, (struct rect){ r.x + 1, r.y + 14, 2, r.h - 28 }, app_look.colour);
    for (int c = 0; c < cols && name[c]; c++) gfx_glyph(s, r.x + 16 + c * FONT_W, r.y + (*title ? 10 : 20), name[c], C_BRIGHT, 1);
    for (int c = 0; c < cols && title[c]; c++) gfx_glyph(s, r.x + 16 + c * FONT_W, r.y + 30, title[c], C_DIM, 1);
    if (!id) return;
    int x = r.x + r.w - CROSS / 2 - 2, y = r.y + r.h / 2;
    if (pressed == i * 2 + 1) gfx_round(s, (struct rect){ x - 20, y - 20, 41, 41 }, 8, C_EDGE);
    for (int k = 0; k < 2; k++) {
        gfx_line(s, x - 6 + k, y - 6, x + 5 + k, y + 5, C_TEXT);
        gfx_line(s, x + 5 + k, y - 6, x - 6 + k, y + 5, C_TEXT);
    }
}
bool phone_list_draw(struct surface *s, bool all) {     /* true when it has drawn something */
    if (!all && !stale && !app_tabs_changed) return false;
    stale = false;
    int ids[APP_WINDOWS], n = phone_list_ids(ids);
    if (all) {
        gfx_fill(s, (struct rect){ 0, PHONE_STATUS, SCREEN_W, HEAD }, C_DESK);
        gfx_text(s, SIDE + 4, PHONE_STATUS + (HEAD - FONT_H) / 2 + 2, "Open windows", C_DIM, 1);
    }
    gfx_clip(s, area());
    gfx_fill(s, area(), C_DESK);
    for (int i = 0; i < n; i++) draw_card(s, i, ids[i]);
    gfx_clip(s, (struct rect){ 0, 0, SCREEN_W, SCREEN_H });
    return true;
}
