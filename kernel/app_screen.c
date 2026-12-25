/* From windows to the screen. desktop.c draws the desktop and the side panels into "desk"; this
 * file puts the windows and messages over it in "scene", which has no pointer, and copies only
 * what changed to "front", which the device shows. Every pixel of front is written once with its
 * final value, pointer included, so neither windows nor the pointer can flicker. A phone has no frames
 * and shadows, so it needs no scene: phone_screen.c says which picture each part comes from. */
#include "phone.h"

#define SHADOW     12
#define ROUND      6
#define FOOT       10                       /* rows at the bottom of a window with round corners or the mark for resizing */
#define C_EDGE_ON  0x3b434au                /* edge of the front window */
#define C_RAISED   0x171b1fu                /* messages lie above the windows */
#define TOOL_W     28
#define TOAST_H    72
#define TABS_X     (GAP + 26 + 24 * FONT_W)
#define TABS_END   (SCREEN_W - GAP - 64 * FONT_W)

static struct surface *front, *desk;
static struct surface scene;
static struct dirty damage;                 /* of the scene, in screen coordinates */
bool app_tabs_changed;
int app_hot;

static bool overlap(struct rect a, struct rect b, struct rect *out) {
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    *out = (struct rect){ x0, y0, x1 - x0, y1 - y0 };
    return x0 < x1 && y0 < y1;
}
static bool covers(struct rect a, struct rect b) { return b.x >= a.x && b.y >= a.y && b.x + b.w <= a.x + a.w && b.y + b.h <= a.y + a.h; }
void app_damage(struct rect r) {
    if (front && overlap(r, (struct rect){ 0, 0, SCREEN_W, SCREEN_H }, &r)) dirty_add(&damage, r);
}
static struct rect frame_of(const struct window *w) { return (struct rect){ w->x, w->y, APP_FRAME_W(w), APP_FRAME_H(w) }; }
void app_damage_window(const struct window *w) {
    if (SCREEN_UPRIGHT) app_damage(app_inside(w));
    else if (!w->hidden) app_damage((struct rect){ w->x - SHADOW, w->y, APP_FRAME_W(w) + 2 * SHADOW, APP_FRAME_H(w) + SHADOW });
}
static int length(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* ---- windows ---- */
static struct rect tool_rect(const struct window *w, int tool) {        /* 1 minimise, 2 close */
    int from_right = tool == 2 || !w->owner ? 1 : 2;
    return (struct rect){ w->x + APP_FRAME_W(w) - 5 - from_right * TOOL_W, w->y + 5, TOOL_W, TITLE_H - 9 };
}
int app_tool_at(const struct window *w, int x, int y) {
    for (int tool = 1; tool <= (w->owner ? 2 : 1); tool++) {
        struct rect r = tool_rect(w, tool);
        if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) return tool;
    }
    return 0;
}
static void draw_tool(const struct window *w, int tool) {
    struct rect r = tool_rect(w, tool);
    bool hot = app_hot == (int)(w - app_windows) * 4 + tool;
    uint32_t ink = hot ? C_BRIGHT : C_DIM;
    if (hot) gfx_round(&scene, r, 4, C_EDGE);
    int x = r.x + r.w / 2 - 4, y = r.y + r.h / 2 - 4;
    if (tool == 1) gfx_fill(&scene, (struct rect){ x, y + 7, 9, 1 }, ink);
    else { gfx_line(&scene, x, y, x + 8, y + 8, ink); gfx_line(&scene, x + 8, y, x, y + 8, ink); }
}
static void draw_picture(const struct window *w) {
    static const uint8_t cut[ROUND - 1] = { 1, 1, 2, 3, 5 };            /* the last rows follow the round corners */
    int x = w->x + 1, y = w->y + TITLE_H + 1, plain = w->h - (ROUND - 1);
    gfx_blit(&scene, x, y, &w->s, (struct rect){ 0, 0, w->w, plain });
    for (int i = 0; i < ROUND - 1; i++)
        gfx_blit(&scene, x + cut[i], y + plain + i, &w->s, (struct rect){ cut[i], plain + i, w->w - 2 * cut[i], 1 });
}
static void draw_window(const struct window *w, bool on, struct rect part) {
    struct rect f = frame_of(w);
    if (covers((struct rect){ f.x + 1, f.y + TITLE_H + 1, w->w, w->h - FOOT }, part)) { draw_picture(w); return; }
    for (int i = SHADOW; i > 0; i--) {      /* falls downwards */
        unsigned alpha = (unsigned)(SHADOW + 1 - i) * 10;
        gfx_blend(&scene, (struct rect){ f.x - i, f.y + 4 + SHADOW - i, 1, f.h - 4 - SHADOW + 2 * i }, 0, alpha);
        gfx_blend(&scene, (struct rect){ f.x + f.w + i - 1, f.y + 4 + SHADOW - i, 1, f.h - 4 - SHADOW + 2 * i }, 0, alpha);
        gfx_blend(&scene, (struct rect){ f.x - i + 1, f.y + f.h + i - 1, f.w + 2 * i - 2, 1 }, 0, alpha);
    }
    gfx_round(&scene, f, ROUND, on ? C_EDGE_ON : C_EDGE);
    gfx_round(&scene, (struct rect){ f.x + 1, f.y + 1, f.w - 2, f.h - 2 }, ROUND - 1, C_PANEL);
    if (on && w->owner) {                   /* the front program has a slightly lighter title */
        gfx_round(&scene, (struct rect){ f.x + 1, f.y + 1, f.w - 2, 2 * ROUND }, ROUND - 1, C_RAISED);
        gfx_fill(&scene, (struct rect){ f.x + 1, f.y + 1 + ROUND, f.w - 2, TITLE_H - ROUND - 1 }, C_RAISED);
    }
    gfx_fill(&scene, (struct rect){ f.x + 1, f.y + TITLE_H, f.w - 2, 1 }, C_EDGE);
    int text_y = f.y + (TITLE_H - FONT_H) / 2 + 1, right = tool_rect(w, 1).x - 8, note = length(w->note);
    int room = (right - f.x - PAD - (note ? (note + 2) * FONT_W : 0)) / FONT_W, n = length(w->title);
    if (n > room) n = room;
    for (int i = 0; i < n; i++) gfx_glyph(&scene, f.x + PAD + i * FONT_W, text_y, w->title[i], on && w->owner ? C_TEXT : C_DIM, 1);
    if (on && n > 0) gfx_fill(&scene, (struct rect){ f.x + PAD, f.y + TITLE_H - 1, n * FONT_W, 2 }, app_look.colour);
    if (note) gfx_text(&scene, right - note * FONT_W, text_y, w->note, C_DIM, 1);
    draw_tool(w, 1);
    if (w->owner) draw_tool(w, 2);
    draw_picture(w);
    if (w->flags & APP_RESIZABLE && on)     /* a small mark where the size can be changed */
        for (int i = 0; i < 2; i++) gfx_line(&scene, f.x + f.w - 6 - 4 * i, f.y + f.h - 4, f.x + f.w - 4, f.y + f.h - 6 - 4 * i, C_EDGE_ON);
}

/* ---- messages ---- */
/* How many letters go on this line. It ends between two words where possible, but the last one is filled. */
static int line_of(const char *text, int cols, bool last) {
    int left = length(text), take = left;
    if (left > cols) for (take = cols; !last && take > cols / 2 && text[take] != ' ';) take--;
    return take;
}
static int toast_cols(void) { return ((SCREEN_UPRIGHT ? SCREEN_W - 16 : SIDE_W - 24) - 14 - PAD) / FONT_W; }
struct rect app_toast_rect(int i) {
    if (SCREEN_UPRIGHT) {                   /* one at a time, as high as its text: the next one shows when it goes */
        int lines = 0;
        for (const char *at = app_toasts[i].note.text; *at && lines < 3; lines++) {
            at += line_of(at, toast_cols(), lines == 2);
            while (*at == ' ') at++;
        }
        return (struct rect){ 8, PHONE_STATUS + 8, SCREEN_W - 16, i ? 0 : PHONE_TOAST - (3 - lines) * 18 };
    }
    return (struct rect){ SIDE_X + 12, MAIN_Y + MAIN_H - 4 - (i + 1) * (TOAST_H + 8), SIDE_W - 24, TOAST_H };
}
void app_draw_toast(struct surface *s, int i) {
    struct rect r = app_toast_rect(i);
    const struct app_note *n = &app_toasts[i].note;
    const int cols = toast_cols();
    gfx_round(s, r, ROUND, C_EDGE_ON);
    gfx_round(s, (struct rect){ r.x + 1, r.y + 1, r.w - 2, r.h - 2 }, ROUND - 1, C_RAISED);
    gfx_fill(s, (struct rect){ r.x + 1, r.y + 12, 2, r.h - 24 }, app_look.colour);
    gfx_text(s, r.x + 14, r.y + 9, n->from, C_DIM, 1);
    const char *at = n->text;               /* two or three lines, broken between words where possible */
    const int lines = SCREEN_UPRIGHT ? 3 : 2;
    for (int line = 0; line < lines && *at; line++) {
        int left = length(at), take = line_of(at, cols, line == lines - 1);
        for (int c = 0; c < take; c++) {
            bool more = line == lines - 1 && left > cols && c >= cols - 2;
            gfx_glyph(s, r.x + 14 + c * FONT_W, r.y + 28 + line * 18, more ? '.' : at[c], C_TEXT, 1);
        }
        at += take;
        while (*at == ' ') at++;
    }
}

/* ---- the list of windows in the status bar ---- */
static struct { int id, x, w; } tabs[APP_WINDOWS];
static int tab_count;
int app_tab_at(int x) {                     /* the window may have closed since the list was drawn */
    if (x < TABS_X - FONT_W) return APP_TAB_NAME;
    for (int i = 0; i < tab_count; i++) if (x >= tabs[i].x && x < tabs[i].x + tabs[i].w) return app_windows[tabs[i].id].used ? tabs[i].id : -1;
    return -1;
}
const char *app_name_of(int id) { return app_windows[id].owner ? app_process_name(app_windows[id].owner) : "console"; }
/* Shows the name of the program, which a program cannot choose, and the number for Alt+number. */
void app_draw_tabs(struct surface *s) {
    if (!app_tabs_changed) return;
    app_tabs_changed = false;
    gfx_fill(s, (struct rect){ TABS_X, 0, TABS_END - TABS_X, BAR_H }, C_PANEL);
    int x = TABS_X, front_window = app_focused(), y = (BAR_H - FONT_H) / 2;
    int cols = 12;                          /* of each name; fewer when they do not all fit */
    for (int total = TABS_END; total > (TABS_END - TABS_X) / FONT_W + 2 && cols > 0;) {
        total = 0;
        cols--;
        for (int id = 0; id < APP_WINDOWS; id++) if (app_windows[id].used) {
            int n = length(app_name_of(id));
            total += (n < cols ? n : cols) + 4 + (id >= 9);             /* a number, a space and a gap of two */
        }
    }
    static bool hint;                       /* on the empty desktop, when every window is hidden */
    if (hint != (front_window < 0)) {
        static const char words[] = "Alt+Space, or a click on SE OpenOS, opens the launcher.";
        hint = !hint;
        gfx_text(s, MAIN_X + (MAIN_W - ((int)sizeof words - 1) * FONT_W) / 2, MAIN_Y + (MAIN_H - FONT_H) / 2, words, hint ? C_DIM : C_DESK, 1);
    }
    tab_count = 0;
    for (int id = 0; id < APP_WINDOWS; id++) {
        const struct window *w = &app_windows[id];
        if (!w->used) continue;
        const char *name = app_name_of(id);
        int n = length(name) < cols ? length(name) : cols, wide = (n ? n + 2 : 1) + (id >= 9);
        if (x + wide * FONT_W > TABS_END) break;
        uint32_t ink = id == front_window ? C_BRIGHT : w->hidden ? C_DIM : C_TEXT;
        if (id >= 9) gfx_glyph(s, x, y, '1', C_DIM, 1);
        gfx_glyph(s, x + (id >= 9) * FONT_W, y, (char)('0' + (id + 1) % 10), C_DIM, 1);
        for (int i = 0; i < n; i++) gfx_glyph(s, x + (2 + i + (id >= 9)) * FONT_W, y, name[i], ink, 1);
        if (id == front_window) gfx_fill(s, (struct rect){ x, BAR_H - 2, wide * FONT_W, 2 }, app_look.colour);
        tabs[tab_count].id = id;
        tabs[tab_count].x = x - FONT_W;
        tabs[tab_count++].w = (wide + 2) * FONT_W;
        x += (wide + 2) * FONT_W;
    }
}

/* ---- the pointer: a plain wedge with a dark outline ---- */
#define POINTER_W 12
#define POINTER_H 17
static const char wedge[POINTER_H][POINTER_W + 1] = {
    "#           ", "##          ", "#.#         ", "#..#        ", "#...#       ", "#....#      ", "#.....#     ", "#......#    ",
    "#.......#   ", "#........#  ", "#.........# ", "#..........#", "#......#### ", "#...###     ", "#.##        ", "##          ", "#           " };
static struct rect pointer_rect(void) { return (struct rect){ app_pointer.x, app_pointer.y, POINTER_W, POINTER_H }; }
void app_compose_row(uint32_t *out, const uint32_t *from, int x, int y, int w) {
    for (int i = 0; i < w; i++) out[i] = from[i];
    int row = y - app_pointer.y;
    if (!app_pointer.present || app_pointer.hidden || row < 0 || row >= POINTER_H) return;
    for (int i = 0; i < POINTER_W; i++) {
        int at = app_pointer.x + i - x;
        if (at >= 0 && at < w && wedge[row][i] != ' ') out[at] = wedge[row][i] == '#' ? C_DESK : C_BRIGHT;
    }
}
uint64_t app_copied;
void app_show(const struct surface *from, int x, int y, struct rect r) {
    static uint32_t line[SCREEN_MAX_W];
    struct rect common;
    if (!overlap(r, (struct rect){ 0, 0, SCREEN_W, SCREEN_H }, &r)) return;
    bool pointer = app_pointer.present && !app_pointer.hidden && overlap(r, pointer_rect(), &common);
    for (int at = r.y; at < r.y + r.h; at++) {
        const uint32_t *row = from->px + (at - y) * from->stride + r.x - x;
        if (pointer) { app_compose_row(line, row, r.x, at, r.w); row = line; }
        screen_row(front, row, r.x, at, r.w);
    }
    app_copied += (uint64_t)r.w * (uint64_t)r.h;
}
static void show(struct rect r) { if (SCREEN_UPRIGHT) phone_show(r); else app_show(&scene, 0, 0, r); }

/* ---- all of it ---- */
void app_screen_init(struct surface *f, struct surface *d, uint32_t *px) {
    front = f;
    desk = d;
    gfx_surface(&scene, px, SCREEN_W, SCREEN_H, SCREEN_W, NULL);
}
static void paint(struct rect r) {
    int from = -1, on = app_focused();
    gfx_clip(&scene, r);
    for (int i = app_open_count - 1; i >= 0 && from < 0; i--) {         /* nothing under this one can be seen */
        const struct window *w = &app_windows[app_order[i]];
        if (!w->hidden && r.y > BAR_H && covers((struct rect){ w->x + 1, w->y + ROUND, w->w, APP_FRAME_H(w) - 2 * ROUND }, r)) from = i;
    }
    if (from < 0) { gfx_blit(&scene, r.x, r.y, desk, r); from = 0; }
    struct rect below, common;
    if (overlap(r, (struct rect){ 0, BAR_H + 1, SCREEN_W, SCREEN_H - BAR_H - 1 }, &below)) {    /* no window covers the status bar */
        gfx_clip(&scene, below);
        for (int i = from; i < app_open_count; i++) {
            const struct window *w = &app_windows[app_order[i]];
            struct rect f = { w->x - SHADOW, w->y, APP_FRAME_W(w) + 2 * SHADOW, APP_FRAME_H(w) + SHADOW };
            if (!w->hidden && overlap(f, below, &common)) draw_window(w, app_order[i] == on, below);
        }
        for (int i = 0; i < APP_TOASTS; i++) if (app_toasts[i].until && overlap(app_toast_rect(i), below, &common)) app_draw_toast(&scene, i);
    }
    gfx_clip(&scene, (struct rect){ 0, 0, SCREEN_W, SCREEN_H });
}
void app_present(void) {
    static struct rect pointer_was;
    for (int i = 0; i < desk->dirty->n; i++) app_damage(desk->dirty->r[i]);
    desk->dirty->n = 0;
    for (int i = 0; i < app_open_count; i++) {
        struct window *w = &app_windows[app_order[i]];
        struct rect r, inside = app_inside(w);
        bool seen = SCREEN_UPRIGHT ? app_order[i] == phone_front() : !w->hidden;
        for (int k = 0; k < w->changes.n && seen; k++) {
            r = w->changes.r[k];
            r.x += inside.x;
            r.y += inside.y;
            if (overlap(r, inside, &r)) app_damage(r);
        }
        w->changes.n = 0;
    }
    struct dirty todo = damage;
    damage.n = 0;
    for (int i = 0; i < todo.n && !SCREEN_UPRIGHT; i++) paint(todo.r[i]);
    for (int i = 0; i < todo.n; i++) show(todo.r[i]);
    struct rect now = app_pointer.present && !app_pointer.hidden ? pointer_rect() : (struct rect){ 0, 0, 0, 0 };
    if (now.x != pointer_was.x || now.y != pointer_was.y || now.w != pointer_was.w) {
        show(now);                          /* first the new place, so there is always a pointer to see */
        show(pointer_was);
        pointer_was = now;
    }
}
