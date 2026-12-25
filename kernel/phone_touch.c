/* The finger on a phone. It arrives as a pointer with the left button held (or, from some apps, as steps of
 * a wheel) and becomes a tap or a movement. Whatever it goes down on keeps it until it is lifted, so a
 * scroll that ends on a button does not press it, and nothing on the bars and the keyboard reaches a window. */
#include "phone.h"

#define SLOP  10                            /* points: a finger that has moved less has tapped */
#define STEP  50                            /* points for one step of a wheel */
#define TRAIL 8
#define FLICK 10u                           /* ticks before the end that decide how fast it was */
static enum { NOTHING, MESSAGE, BUTTON, KEYS, LIST, WINDOW, DRAG } on;
static bool down, moved;
static int window, button, from_x, from_y, last_y;
static uint64_t message;
static struct { uint64_t at; int y; } trail[TRAIL];
static int trail_n;
static int speed, rest;                     /* running out after a flick: 1/256 points for each tick */
static uint64_t ran;
static int told = -1, steps_rest, lines_rest;       /* told: the window that has heard where the finger is */
static uint64_t told_at;

static int size(int v) { return v < 0 ? -v : v; }
static bool in(struct rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

/* ---- scrolling ---- */
static void leave(void) { if (told >= 0) app_tell_gone(told); told = -1; }
static void scroll_window(int id, int x, int y, int points) {
    if (!id) {                              /* the console goes by whole lines and keeps the rest */
        lines_rest += points;
        term_scroll(console_term(), lines_rest / TERM_LINE_H);
        lines_rest %= TERM_LINE_H;
        return;
    }
    if (told != id) { leave(); app_tell(id, x, y, 0); steps_rest = 0; }
    told = id;
    told_at = ticks();
    steps_rest += points;
    app_wheel(id, steps_rest / STEP, points);
    steps_rest %= STEP;
}
static void scroll(int points) {            /* what the finger went down on */
    if (on == LIST) phone_list_scroll(points);
    if (on == WINDOW) scroll_window(window, from_x, from_y, points);
}
static void remember(int y) {
    if (trail_n == TRAIL) { for (int i = 1; i < TRAIL; i++) trail[i - 1] = trail[i]; trail_n--; }
    trail[trail_n].at = ticks();
    trail[trail_n++].y = y;
}
static void run_out(int y) {
    uint64_t now = ticks();
    int i = 0;
    while (i < trail_n - 1 && now - trail[i].at > FLICK) i++;
    if (i == trail_n || now - trail[i].at > 2 * FLICK) return;          /* it stood still before it was lifted */
    int time = (int)(now - trail[i].at);
    speed = (y - trail[i].y) * 256 / (time < 2 ? 2 : time);
    if (size(speed) > 40 * 256) speed = speed < 0 ? -40 * 256 : 40 * 256;
    if (size(speed) < 256) speed = 0;
    rest = 0;
    ran = now;
}

/* ---- down, along, up ---- */
static void begin(int x, int y) {
    bool was_running = speed;
    speed = 0;
    on = NOTHING;
    from_x = x;
    from_y = last_y = y;
    trail_n = 0;
    moved = was_running;                    /* a tap that stops what is running does nothing else */
    message = app_toasts[0].until ? app_toasts[0].note.number : 0;
    if (message && in(app_toast_rect(0), x, y)) on = MESSAGE;
    else if (y < PHONE_STATUS) return;
    else if ((button = phone_button_at(x, y)) >= 0) { on = BUTTON; phone_pressed = button; }
    else if (phone_list_shown()) { on = LIST; if (!moved) phone_list_press(x, y); }
    else if ((window = app_focused()) < 0) return;
    else if (!in(app_inside(&app_windows[window]), x, y)) { on = KEYS; phone_keys_touch(x, y); }
    else if (app_windows[window].wants & APP_WANTS_DRAGS) { on = DRAG; app_tell(window, x, y, 1); }
    else on = WINDOW;
}
static void move(int x, int y) {
    if (on == BUTTON) phone_pressed = phone_button_at(x, y) == button ? button : -1;
    if (on == KEYS) phone_keys_touch(x, y);
    if (on == DRAG) app_tell(window, x, y, 1);
    if (on != LIST && on != WINDOW) return;
    if (!moved && (size(x - from_x) >= SLOP || size(y - from_y) >= SLOP)) {
        moved = true;
        if (size(y - from_y) >= SLOP) last_y = from_y + (y > from_y ? SLOP : -SLOP);    /* starts gently */
        if (on == LIST) phone_list_press(-1, -1);
    }
    if (!moved) return;
    if (!trail_n) remember(last_y);
    if (y == last_y) return;
    scroll(y - last_y);
    last_y = y;
    remember(y);
}
static void press_button(void) {
    int front = app_focused();
    bool list = phone_list_shown();
    phone_list_show(button == PHONE_LIST && !list);     /* every button puts it away */
    if (button == PHONE_HOME) app_go_home();
    if (front < 0) return;
    if (button == PHONE_CLOSE && !list) app_ask_to_close(front);
    if (button == PHONE_KEYBOARD) {
        bool open = list || !app_windows[front].keyboard;
        app_windows[front].put_away = !open;
        app_show_keyboard(front, open);
    }
}
static void lift(int x, int y) {
    if (on == MESSAGE && app_toasts[0].note.number == message && in(app_toast_rect(0), x, y)) app_toast_drop(0);
    if (on == BUTTON && phone_pressed >= 0) { phone_pressed = -1; press_button(); }
    if (on == KEYS) phone_keys_lift(x, y);
    if (on == DRAG) { app_tell(window, x, y, 0); app_tell_gone(window); }
    if (on == LIST && !moved) phone_list_tap(from_x, from_y);
    if (on == WINDOW && !moved) {
        app_windows[window].put_away = false;
        if (!window) app_show_keyboard(0, true);
        leave();
        app_tell(window, from_x, from_y, 1);
        app_tell(window, from_x, from_y, 0);
        app_tell_gone(window);
    }
    if ((on == LIST || on == WINDOW) && moved) run_out(y);
}
void phone_pointer(int x, int y, bool press, int wheel) {
    if (press && !down) { down = true; begin(x, y); }
    else if (press) move(x, y);
    else if (down) { move(x, y); down = false; lift(x, y); }
    if (!wheel) return;                     /* it scrolls whatever is under the last place */
    int id = app_focused();
    speed = 0;
    if (phone_list_shown()) phone_list_scroll(wheel * STEP);
    else if (id >= 0 && in(app_inside(&app_windows[id]), x, y)) scroll_window(id, x, y, wheel * STEP);
}
/* Another window is in front now, or this one is gone: the finger has nothing to do with the new one. */
void phone_touch_forget(void) {
    if (on == DRAG && app_windows[window].used) { app_tell(window, from_x, from_y, 0); app_tell_gone(window); }
    if (on != BUTTON && on != MESSAGE) on = NOTHING;
    if (told >= 0 && app_windows[told].used) leave();
    told = -1;
    speed = 0;
    phone_keys_forget();
}
void phone_touch_tick(void) {
    uint64_t now = ticks();
    phone_keys_tick();
    phone_list_tick();
    if (speed) {
        for (uint64_t i = now - ran > FLICK ? FLICK : now - ran; i; i--) {      /* slower rather than in leaps when the PC is busy */
            rest += speed;
            speed -= speed / 32;
            if (size(speed) < 128) { speed = 0; break; }
        }
        ran = now;
        if (rest / 256) scroll(rest / 256);
        rest %= 256;
    }
    if (told >= 0 && !down && !speed && now - told_at > 30) leave();
}
