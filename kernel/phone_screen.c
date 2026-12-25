/* The phone's picture. The bars, messages and everything else that belongs to the system are drawn into
 * the picture of the desk; programs draw into their windows. Nothing overlaps but messages, so each
 * pixel goes once, from the picture it belongs to, to the device. */
#include "phone.h"

static struct surface *desk;
int phone_pressed = -1;
static struct rect message_at;              /* where the desk has a message now; empty: none */
int phone_front(void) { return phone_list_shown() ? -1 : app_focused(); }

static bool overlap(struct rect a, struct rect b, struct rect *out) {
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    *out = (struct rect){ x0, y0, x1 - x0, y1 - y0 };
    return x0 < x1 && y0 < y1;
}

/* ---- from the pictures to the device ---- */
static void show_part(struct rect r) {      /* bars and keyboard from the desk, the space from the window in front */
    int id = phone_front();
    struct rect in;
    if (id < 0 || !overlap(r, app_inside(&app_windows[id]), &in)) { app_show(desk, 0, 0, r); return; }
    app_show(&app_windows[id].s, 0, PHONE_STATUS, in);
    if (r.y < in.y) app_show(desk, 0, 0, (struct rect){ r.x, r.y, r.w, in.y - r.y });
    if (r.y + r.h > in.y + in.h) app_show(desk, 0, 0, (struct rect){ r.x, in.y + in.h, r.w, r.y + r.h - in.y - in.h });
}
void phone_show(struct rect r) {
    struct rect in;
    if (!overlap(r, message_at, &in)) { show_part(r); return; }
    app_show(desk, 0, 0, in);               /* the message, and then what is around it */
    if (r.y < in.y) show_part((struct rect){ r.x, r.y, r.w, in.y - r.y });
    if (r.y + r.h > in.y + in.h) show_part((struct rect){ r.x, in.y + in.h, r.w, r.y + r.h - in.y - in.h });
    if (r.x < in.x) show_part((struct rect){ r.x, in.y, in.x - r.x, in.h });
    if (r.x + r.w > in.x + in.w) show_part((struct rect){ in.x + in.w, in.y, r.x + r.w - in.x - in.w, in.h });
}

/* ---- the bar with four buttons ---- */
static struct rect button_rect(int i) {
    int x0 = i * SCREEN_W / PHONE_BUTTONS, x1 = (i + 1) * SCREEN_W / PHONE_BUTTONS;
    return (struct rect){ x0, SCREEN_H - PHONE_BAR, x1 - x0, PHONE_BAR };
}
int phone_button_at(int x, int y) {
    for (int i = 0; i < PHONE_BUTTONS; i++) {
        struct rect r = button_rect(i);
        if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) return i;
    }
    return -1;
}
static void outline(int x, int y, int w, int h, uint32_t color) {      /* two points thick */
    gfx_fill(desk, (struct rect){ x, y, w, 2 }, color);
    gfx_fill(desk, (struct rect){ x, y + h - 2, w, 2 }, color);
    gfx_fill(desk, (struct rect){ x, y, 2, h }, color);
    gfx_fill(desk, (struct rect){ x + w - 2, y, 2, h }, color);
}
static void stroke(int x0, int y0, int x1, int y1, uint32_t color) {    /* a slanting line two points thick */
    gfx_line(desk, x0, y0, x1, y1, color);
    gfx_line(desk, x0 + 1, y0, x1 + 1, y1, color);
}
static void draw_button(int i, uint32_t ink, bool down) {
    struct rect r = button_rect(i);
    gfx_fill(desk, (struct rect){ r.x, r.y + 1, r.w, r.h - 1 }, C_PANEL);
    int x = r.x + r.w / 2, y = r.y + r.h / 2;
    if (down) gfx_round(desk, (struct rect){ x - 30, y - 20, 60, 41 }, 10, C_EDGE);
    switch (i) {
    case PHONE_CLOSE:
        stroke(x - 9, y - 8, x + 7, y + 8, ink);
        stroke(x + 7, y - 8, x - 9, y + 8, ink);
        break;
    case PHONE_HOME:                        /* a roof over an open door */
        stroke(x - 12, y + 1, x - 1, y - 10, ink);
        stroke(x, y - 10, x + 11, y + 1, ink);
        gfx_fill(desk, (struct rect){ x - 9, y, 2, 10 }, ink);
        gfx_fill(desk, (struct rect){ x + 8, y, 2, 10 }, ink);
        gfx_fill(desk, (struct rect){ x - 9, y + 8, 7, 2 }, ink);
        gfx_fill(desk, (struct rect){ x + 3, y + 8, 7, 2 }, ink);
        break;
    case PHONE_LIST:                        /* one window behind another */
        outline(x - 10, y - 4, 15, 14, ink);
        gfx_fill(desk, (struct rect){ x - 4, y - 10, 14, 2 }, ink);
        gfx_fill(desk, (struct rect){ x + 8, y - 10, 2, 14 }, ink);
        break;
    case PHONE_KEYBOARD:
        outline(x - 13, y - 9, 27, 18, ink);
        for (int row = 0; row < 2; row++) for (int k = 0; k < 5; k++) gfx_fill(desk, (struct rect){ x - 9 + k * 4, y - 5 + row * 4, 2, 2 }, ink);
        gfx_fill(desk, (struct rect){ x - 5, y + 3, 11, 2 }, ink);
    }
}
static void draw_buttons(void) {            /* only those that look different now */
    static struct { uint32_t ink; bool down; } was[PHONE_BUTTONS];
    int front = phone_front(), home = app_home();
    bool list = phone_list_shown();
    for (int i = 0; i < PHONE_BUTTONS; i++) {
        uint32_t ink = C_TEXT;
        if (i == PHONE_CLOSE && !list && (front < 0 || front == home)) ink = C_EDGE_DIM;
        if ((i == PHONE_LIST && list) || (i == PHONE_KEYBOARD && front >= 0 && app_windows[front].keyboard)) ink = app_look.colour;
        bool down = phone_pressed == i;
        if (was[i].ink == ink && was[i].down == down) continue;
        was[i].ink = ink;
        was[i].down = down;
        draw_button(i, ink, down);
    }
}

/* ---- the status bar ---- */
#define CLOCK_RIGHT (SCREEN_W - PHONE_CORNER - 4)
static void draw_text(char was[48], int x, int cols, const char *text, uint32_t ink) {  /* only when it has changed */
    if (streq(was, text)) return;
    int n = 0;
    for (; n < 47 && text[n]; n++) was[n] = text[n];
    was[n] = '\0';
    gfx_fill(desk, (struct rect){ x, (PHONE_STATUS - FONT_H) / 2, cols * FONT_W, FONT_H }, C_PANEL);
    for (int i = 0; i < n && i < cols; i++) gfx_glyph(desk, x + i * FONT_W, (PHONE_STATUS - FONT_H) / 2, text[i], ink, 1);
}
static void draw_status(void) {
    static char name_was[48], clock_was[48];
    int front = phone_front();
    char name[48];
    int n = 0;
    for (const char *s = front < 0 || front == app_home() ? "SE OpenOS" : app_name_of(front); *s && n < 24; s++) name[n++] = *s;
    if (!front) for (const char *s = app_windows[0].note; *s && n < 47; s++) name[n++] = *s;           /* how far it is scrolled back */
    name[n] = '\0';
    draw_text(name_was, 14, (CLOCK_RIGHT - 8 * FONT_W - 14) / FONT_W - 1, name, C_BRIGHT);
    char time[17] = "        ";           /* eight places, so a shorter one covers a longer one */
    uint32_t seconds = app_look.clock == APP_CLOCK_UPTIME ? (uint32_t)(ticks() / TICK_HZ) : app_clock_seconds();
    char *text = time + 8;
    n = (int)app_clock_text(text, seconds, app_look.clock);
    draw_text(clock_was, CLOCK_RIGHT - 8 * FONT_W, 8, text - (8 - n), C_TEXT);
}

void phone_screen_init(struct surface *s) {
    desk = s;
    gfx_fill(desk, (struct rect){ 0, 0, SCREEN_W, SCREEN_H }, C_DESK);
    gfx_fill(desk, (struct rect){ 0, 0, SCREEN_W, PHONE_STATUS }, C_PANEL);
    gfx_fill(desk, (struct rect){ 0, PHONE_STATUS - 1, SCREEN_W, 1 }, C_EDGE);
    gfx_fill(desk, (struct rect){ 0, SCREEN_H - PHONE_BAR, SCREEN_W, PHONE_BAR }, C_PANEL);
    gfx_fill(desk, (struct rect){ 0, SCREEN_H - PHONE_BAR, SCREEN_W, 1 }, C_EDGE);
}
/* ---- the space, when no window fills it ---- */
static void centre(int y, const char *text, uint32_t ink, int scale) {
    int n = 0;
    while (text[n]) n++;
    gfx_text(desk, (SCREEN_W - n * FONT_W * scale) / 2, y, text, ink, scale);
}
static void draw_empty(bool started) {
    gfx_fill(desk, (struct rect){ 0, PHONE_STATUS, SCREEN_W, phone_space(false) }, C_DESK);
    int y = PHONE_STATUS + phone_space(false) * 2 / 5;
    centre(y - 16, "SE OpenOS", C_BRIGHT, 2);
    centre(y + 28, started ? "The house below opens your programs." : "Starting", C_DIM, 1);
}
void phone_draw(void) {
    static enum { NEW, WINDOW, LIST, EMPTY } shows;     /* what the desk has in the space */
    static bool keys_there, started;
    static uint64_t message_was;
    static uint32_t colour;
    const struct rect space = { 0, PHONE_STATUS, SCREEN_W, phone_space(false) };
    int front = phone_front();
    uint64_t message = app_toasts[0].until ? app_toasts[0].note.number : 0;
    int now = phone_list_shown() ? LIST : front < 0 ? EMPTY : WINDOW;
    bool all = (int)shows != now || (message != message_was && now != WINDOW) || (colour != app_look.colour && now != WINDOW);
    if ((int)shows != now) app_damage(space);
    if (all && now != WINDOW) keys_there = false;       /* they are drawn over */
    shows = now;
    bool drawn = all;
    if (now == LIST) drawn = phone_list_draw(desk, all);
    if (now == EMPTY && all) draw_empty(started);
    if (now == WINDOW) {
        started = true;
        if (app_windows[front].keyboard) { phone_keys_draw(desk, !keys_there); keys_there = true; }
    }
    if (message != message_was) app_damage(message_at);
    if (!message) message_at = (struct rect){ 0, 0, 0, 0 };
    else if (drawn || message != message_was || colour != app_look.colour) {
        message_at = app_toast_rect(0);
        if (now == WINDOW) gfx_fill(desk, message_at, C_PANEL);
        app_draw_toast(desk, 0);
    }
    message_was = message;
    colour = app_look.colour;
    draw_status();
    draw_buttons();
}
