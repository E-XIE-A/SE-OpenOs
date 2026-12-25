/* The keyboard on the phone's screen. A key here is a key of the real keyboard, with its code, and goes
 * the same way (kbd_key), so a program cannot tell the two apart. The kernel draws it and looks at the finger:
 * programs see neither the places nor the keys that are meant for another window. */
#include "phone.h"

/* A key is a printable character, or one of these. */
enum { ESC = 1, TAB, CTRL, LEFT, DOWN, UP, RIGHT, SHIFT, BACK, ENTER, TO_LETTERS, TO_DIGITS, TO_SIGNS, HOME, END, PAGE_UP, PAGE_DOWN, DELETE, KINDS };
static const struct { uint8_t code; const char *label; } special[KINDS] = {         /* codes of kbd.c; labels, or a drawing */
    [ESC] = { 1, "esc" }, [TAB] = { 15, "tab" }, [CTRL] = { 29, "ctrl" }, [LEFT] = { 105, NULL }, [DOWN] = { 108, NULL }, [UP] = { 103, NULL }, [RIGHT] = { 106, NULL },
    [SHIFT] = { 42, NULL }, [BACK] = { 14, NULL }, [ENTER] = { 28, NULL }, [TO_LETTERS] = { 0, "abc" }, [TO_DIGITS] = { 0, "123" }, [TO_SIGNS] = { 0, "#+=" },
    [HOME] = { 102, "home" }, [END] = { 107, "end" }, [PAGE_UP] = { 104, "pgup" }, [PAGE_DOWN] = { 109, "pgdn" }, [DELETE] = { 111, "del" } };

/* Rows of keys, and how wide each is: a row has 40 units, and a letter 4 ('A' is 17). */
#define UNITS 40
#define EXTRA { "\1\2\3/\4\5\6\7", "55555555" }
#define SIGNS "|><*?!'"
static const struct { const char *keys, *units; } layout[PHONE_PAGES][PHONE_KEY_ROWS] = {
    { EXTRA, { "qwertyuiop", "4444444444" }, { "asdfghjkl", "444444444" }, { "\x8" "zxcvbnm" "\x9", "644444446" }, { "\xc" ", ." "\xa", "64A49" } },
    { EXTRA, { "1234567890", "4444444444" }, { "-/:;()_&@\"", "4444444444" }, { "\xd" SIGNS "\x9", "644444446" }, { "\xb" ", ." "\xa", "64A49" } },
    { EXTRA, { "[]{}#%^+=~", "4444444444" }, { "\\`$" "\xe\xf\x10\x11\x12", "44465665" }, { "\xc" SIGNS "\x9", "644444446" }, { "\xb" ", ." "\xa", "64A49" } },
};
static int page;
static enum { OFF, ONCE, LOCKED } shift, ctrl;
static uint64_t shift_tapped;

/* ---- where the keys are ---- */
static int top(void) { return SCREEN_H - PHONE_BAR - PHONE_KEYS + 4; }
static int edge(int unit) { return 1 + unit * (SCREEN_W - 2) / UNITS; }
struct rect phone_key_cell(int p, int key) {    /* with the gap around it; empty when there is no such key */
    int row = key / PHONE_KEY_MOST, n = key % PHONE_KEY_MOST, all = 0, before = 0;
    if (key < 0 || row >= PHONE_KEY_ROWS) return (struct rect){ 0, 0, 0, 0 };
    const char *units = layout[p][row].units;
    for (int i = 0; units[i]; i++) { all += units[i] - '0'; if (i < n) before += units[i] - '0'; if (i < n && !units[i + 1]) return (struct rect){ 0, 0, 0, 0 }; }
    int left = edge((UNITS - all) / 2 + before), right = edge((UNITS - all) / 2 + before + units[n] - '0');
    return (struct rect){ left, top() + row * PHONE_ROW, right - left, PHONE_ROW };
}
/* Every place on the keyboard belongs to a key: gaps and the ends of a short row to the nearest one. */
int phone_key_at(int p, int x, int y) {
    if (y < top() - 4 || y >= SCREEN_H - PHONE_BAR || x < 0 || x >= SCREEN_W) return -1;
    int row = y < top() ? 0 : (y - top()) / PHONE_ROW, key = row * PHONE_KEY_MOST;
    while (layout[p][row].keys[key % PHONE_KEY_MOST + 1]) {
        struct rect r = phone_key_cell(p, key);
        if (x < r.x + r.w) break;
        key++;
    }
    return key;
}
char phone_key_kind(int p, int key) { return key < 0 ? 0 : layout[p][key / PHONE_KEY_MOST].keys[key % PHONE_KEY_MOST]; }

/* ---- sending ---- */
static struct keys keys;                    /* apart from those of the real keyboard */
static void send(char kind, unsigned value) {
    unsigned code = (unsigned)kind < KINDS ? special[(int)kind].code : 0;
    bool upper = shift && (code || (kind >= 'a' && kind <= 'z'));       /* a sign is what its key says */
    if (!code && !kbd_code_of(kind, &code, &upper)) return;
    if (ctrl) kbd_key(&keys, special[CTRL].code, 1);
    if (upper) kbd_key(&keys, special[SHIFT].code, 1);
    kbd_key(&keys, code, value);
    kbd_key(&keys, code, 0);
    if (upper) kbd_key(&keys, special[SHIFT].code, 0);
    if (ctrl) kbd_key(&keys, special[CTRL].code, 0);
}
static bool repeats(char kind) { return kind == BACK || kind == DELETE || (kind >= LEFT && kind <= RIGHT); }
static void act(char kind) {                /* the finger has been lifted from this key */
    switch (kind) {
    case 0: return;
    case TO_LETTERS: page = 0; return;
    case TO_DIGITS: page = 1; return;
    case TO_SIGNS: page = 2; return;
    case CTRL: ctrl = ctrl ? OFF : ONCE; return;
    case SHIFT:
        shift = shift == LOCKED ? OFF : shift == OFF ? ONCE : ticks() - shift_tapped < PHONE_DOUBLE ? LOCKED : OFF;
        shift_tapped = ticks();
        return;
    }
    send(kind, 1);
    if (shift == ONCE) shift = OFF;
    ctrl = OFF;
}

/* ---- the finger ---- */
static int held = -1, lit = -1;             /* the key under the finger, and the one that is drawn as pressed */
static uint64_t next_repeat, lit_since;
static bool repeated;
static void hold(int key) {
    if (key == held) return;
    held = key;
    repeated = false;
    next_repeat = ticks() + PHONE_REPEAT_FIRST;
    if (key >= 0) { lit = key; lit_since = ticks(); }
}
void phone_keys_touch(int x, int y) { hold(phone_key_at(page, x, y)); }
void phone_keys_lift(int x, int y) {
    phone_keys_touch(x, y);
    char kind = phone_key_kind(page, held);
    held = -1;
    if (!repeated) act(kind);
    else { ctrl = OFF; if (shift == ONCE) shift = OFF; }
}
void phone_keys_forget(void) {              /* the window has changed: nothing half typed may reach another one */
    held = lit = -1;
    shift = ctrl = OFF;
    page = 0;
}
void phone_keys_tick(void) {
    if (held >= 0 && repeats(phone_key_kind(page, held)) && ticks() >= next_repeat) {
        send(phone_key_kind(page, held), repeated ? 2 : 1);
        repeated = true;
        next_repeat = ticks() + PHONE_REPEAT_NEXT;
    }
    if (held < 0 && lit >= 0 && ticks() - lit_since >= PHONE_LIT) lit = -1;     /* a quick tap can be seen too */
}

/* ---- drawing ---- */
static struct surface *to;
static void stroke(int x0, int y0, int x1, int y1, uint32_t ink) {      /* two points thick */
    bool flat = (x1 > x0 ? x1 - x0 : x0 - x1) > (y1 > y0 ? y1 - y0 : y0 - y1);
    gfx_line(to, x0, y0, x1, y1, ink);
    gfx_line(to, x0 + !flat, y0 + flat, x1 + !flat, y1 + flat, ink);
}
static void draw_sign(char kind, int x, int y, uint32_t ink) {          /* around its middle */
    switch (kind) {
    case LEFT:  stroke(x - 7, y, x + 7, y, ink); stroke(x - 7, y, x - 2, y - 5, ink); stroke(x - 7, y, x - 2, y + 5, ink); break;
    case RIGHT: stroke(x - 7, y, x + 7, y, ink); stroke(x + 7, y, x + 2, y - 5, ink); stroke(x + 7, y, x + 2, y + 5, ink); break;
    case UP:    stroke(x, y - 7, x, y + 7, ink); stroke(x, y - 7, x - 5, y - 2, ink); stroke(x, y - 7, x + 5, y - 2, ink); break;
    case DOWN:  stroke(x, y - 7, x, y + 7, ink); stroke(x, y + 7, x - 5, y + 2, ink); stroke(x, y + 7, x + 5, y + 2, ink); break;
    case SHIFT:                             /* a wide arrow */
        stroke(x, y - 9, x - 9, y, ink); stroke(x, y - 9, x + 9, y, ink);
        stroke(x - 9, y, x - 4, y, ink); stroke(x + 4, y, x + 9, y, ink);
        stroke(x - 5, y, x - 5, y + 7, ink); stroke(x + 4, y, x + 4, y + 7, ink); stroke(x - 5, y + 7, x + 5, y + 7, ink);
        break;
    case BACK:                              /* a label with a cross */
        stroke(x - 12, y, x - 5, y - 7, ink); stroke(x - 12, y, x - 5, y + 7, ink);
        stroke(x - 5, y - 7, x + 11, y - 7, ink); stroke(x - 5, y + 7, x + 11, y + 7, ink); stroke(x + 11, y - 7, x + 11, y + 8, ink);
        stroke(x - 1, y - 3, x + 6, y + 4, ink); stroke(x + 6, y - 3, x - 1, y + 4, ink);
        break;
    case ENTER: stroke(x + 9, y - 6, x + 9, y + 2, ink); stroke(x - 9, y + 2, x + 9, y + 2, ink); stroke(x - 9, y + 2, x - 4, y - 3, ink); stroke(x - 9, y + 2, x - 4, y + 7, ink); break;
    }
}
static void draw_key(int key, bool down, int mode) {   /* mode: of shift or ctrl, on their own keys */
    struct rect r = phone_key_cell(page, key);
    char kind = phone_key_kind(page, key);
    bool other = (unsigned)kind < KINDS;
    uint32_t fill = down ? C_KEY_DOWN : mode == LOCKED ? app_look.colour : other ? C_KEY_DARK : C_KEY;
    uint32_t ink = mode == LOCKED && !down ? C_DESK : mode ? app_look.colour : other && !down ? C_TEXT : C_BRIGHT;
    gfx_fill(to, r, C_DESK);
    r = (struct rect){ r.x + 2, r.y + 1, r.w - 3, r.h - 3 };
    gfx_round(to, r, 5, fill);
    int x = r.x + r.w / 2, y = r.y + r.h / 2;
    if (!other) {
        if (shift && kind >= 'a' && kind <= 'z') kind -= 32;
        gfx_glyph(to, x - FONT_W, y - FONT_H, kind, ink, 2);
    } else if (special[(int)kind].label) {
        int n = 0;
        while (special[(int)kind].label[n]) n++;
        gfx_text(to, x - n * FONT_W / 2, y - FONT_H / 2, special[(int)kind].label, ink, 1);
    } else draw_sign(kind, x, y, ink);
}
/* Only the keys that look different now. all: something else was drawn there. */
void phone_keys_draw(struct surface *s, bool all) {
    static uint16_t was[PHONE_KEY_ROWS * PHONE_KEY_MOST];
    static uint32_t colour;
    to = s;
    if (colour != app_look.colour) { colour = app_look.colour; all = true; }
    if (all) gfx_fill(to, (struct rect){ 0, top() - 4, SCREEN_W, PHONE_KEYS }, C_DESK);
    if (all) gfx_fill(to, (struct rect){ 0, top() - 4, SCREEN_W, 1 }, C_EDGE);
    for (int key = 0; key < PHONE_KEY_ROWS * PHONE_KEY_MOST; key++) {
        if (!phone_key_cell(page, key).w) continue;
        char kind = phone_key_kind(page, key);
        int mode = kind == SHIFT ? (int)shift : kind == CTRL ? (int)ctrl : OFF;
        bool upper = shift && kind >= 'a' && kind <= 'z';
        uint16_t now = (uint16_t)((unsigned char)kind | upper << 8 | mode << 9 | (key == lit) << 11);
        if (!all && was[key] == now) continue;
        was[key] = now;
        draw_key(key, key == lit, mode);
    }
}
