/* See app.h. */
#include "app.h"

/* The compiler may turn loops and copies into calls to these. */
void *memset(void *d, int v, size_t n) { for (char *p = d; n--;) *p++ = (char)v; return d; }
void *memcpy(void *d, const void *s, size_t n) { char *p = d; for (const char *q = s; n--;) *p++ = *q++; return d; }

/* ---- the window ---- */
static bool new_picture(struct app *a, int w, int h) {
    if (a->pages) sys_unmap((int64_t)(uintptr_t)a->s.px, (uint64_t)a->pages);
    a->pages = (int64_t)(((uint64_t)w * (uint64_t)h * 4 + USER_PAGE - 1) / USER_PAGE);
    int64_t at = sys_map((uint64_t)a->pages);
    if (at < 0) { a->pages = 0; return false; }
    a->w = w;
    a->h = h;
    gfx_surface(&a->s, (uint32_t *)(uintptr_t)at, w, h, w, NULL);
    return true;
}
bool app_open(struct app *a, const char *title, int w, int h, unsigned flags) {
    *a = (struct app){ .window = -1, .input = -1, .mx = -1, .my = -1, .again = true, .first = true, .pushed = -1, .was.mx = -1, .is.mx = -1 };
    struct app_window want = { .w = w, .h = h, .flags = flags };
    app_copy(want.title, title, sizeof want.title);
    if (!new_picture(a, w, h)) { print("Not enough memory for a window.\n"); return false; }
    a->window = sys_app_open(&want);
    if (a->window < 0) { print(a->window == E_IO ? "This program needs a screen.\n" : "Cannot open a window.\n"); return false; }
    sys_app_look(NULL, &a->look);
    a->keys = !a->look.touch;
    return true;
}
void app_shut(struct app *a) { sys_app_close(a->window); }
void app_redraw(struct app *a) { a->again = true; }
void app_focus_here(struct app *a) { a->focus = a->parts; app_redraw(a); }
bool app_key_is(struct app *a, uint32_t key, uint32_t mods) {
    if (a->e.type != APP_KEY || a->e.key != key || (a->e.mods & APP_CTRL) != (mods & APP_CTRL)) return false;
    a->e.type = APP_NONE;
    app_redraw(a);
    return true;
}
static bool show(struct app *a, struct rect r) {
    struct app_pixels p = { .pixels = (uintptr_t)a->s.px, .stride = a->w, .x = r.x, .y = r.y, .w = r.w, .h = r.h };
    return sys_app_draw(a->window, &p) == 0;
}
static struct rect whole(const struct app *a) { return (struct rect){ 0, 0, a->w, a->h }; }
static bool overlap(struct rect a, struct rect b, struct rect *out) {
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    *out = (struct rect){ x0, y0, x1 - x0, y1 - y0 };
    return x0 < x1 && y0 < y1;
}
void app_dirty(struct app *a, struct rect r) {
    if (!a->sparing) app_redraw(a);
    else if (overlap(r, whole(a), &r)) dirty_add(&a->todo, r);
}
void app_dirty_all(struct app *a) { a->todo.n = 0; app_dirty(a, whole(a)); }
bool app_seen(const struct app *a, struct rect r) { return overlap(r, a->s.clip, &r); }
static int64_t started[16];                /* at least as many as the kernel lets us start */
#define STARTED ((int)(sizeof started / sizeof *started))
int64_t app_start(const char *program, const char *arg) {
    int64_t pid = sys_spawn(program, arg);
    for (int i = 0; pid > 0 && i < STARTED; i++) if (!started[i]) { started[i] = pid; break; }
    return pid;
}
static bool inside(const char *path, const char *folder) {
    while (*folder && *path == *folder) { path++; folder++; }
    return !*folder;
}
/* The start of a small text file, always with an end. */
int app_read_text(const char *path, char *text, int size) {
    int64_t handle = sys_open(path, OPEN_READ), n = handle < 0 ? 0 : sys_read(handle, text, (size_t)size - 1);
    if (handle >= 0) sys_close(handle);
    text[n > 0 ? n : 0] = '\0';
    return n > 0 ? (int)n : 0;
}
/* Programs that print text need a terminal: those in /bin, and add-ons whose file "about" does not say
 * "window" in its second line (user/lib/tool_addon.h). */
int64_t app_start_file(const char *path) {
    bool text = inside(path, "/bin/");
    if (inside(path, "/addons/")) {
        char about[PATH_MAX + 6], words[160];
        app_copy(about, path, PATH_MAX);
        int n = app_length(about);
        while (about[n - 1] != '/') n--;
        app_copy(about + n, "about", 6);
        app_read_text(about, words, sizeof words);
        const char *second = words;
        while (*second && *second != '\n') second++;
        text = !*second || !inside(second + 1, "window");
    }
    return text ? app_start("terminal", path) : app_start(path, "");
}
uint64_t app_wait(void) {
    for (int i = 0; i < STARTED; i++) if (started[i]) return 500;
    return APP_FOREVER;
}
static void collect(void) { for (int i = 0; i < STARTED; i++) if (started[i] && sys_wait_now(started[i]) != E_AGAIN) started[i] = 0; }

/* What a sparing program does next. Several events in a row are looked at before anything is drawn, so that a
 * slow computer keeps up, but not so many that the window stands still. clip: the place to draw, or nothing. */
#define UNSEEN_MOST 8
static bool next_sparing(struct app *a, uint64_t limit, struct rect *clip) {
    int64_t got = 0;
    if (!a->again && (a->unseen < UNSEEN_MOST || (!a->todo.n && !a->drawn.n))) got = sys_app_event(&a->e, 0, a->input);
    if (!got && !a->again && a->todo.n) {
        *clip = a->todo.r[--a->todo.n];
        dirty_add(&a->drawn, *clip);
    } else if (!got && !a->again) {
        while (a->drawn.n) if (!show(a, a->drawn.r[--a->drawn.n])) return false;
        a->unseen = 0;
        got = sys_app_event(&a->e, limit, a->input);
    }
    if (got) a->unseen++; else a->e = (struct app_event){0};
    a->again = false;
    return got >= 0;
}
bool app_next(struct app *a, uint64_t limit) {
    collect();
    a->pressed = a->released = a->quiet = false;
    if (!a->held && !a->again) a->pushed = -1;
    struct rect clip = {0};
    unsigned wants = (a->keyboard || a->field_here ? APP_WANTS_TEXT : 0) | (a->drags ? APP_WANTS_DRAGS : 0);
    if (a->look.touch && wants != a->told) { sys_app_wants(a->window, wants); a->told = wants; }
    a->field_here = false;
    if (a->sparing) { if (!next_sparing(a, limit, &clip)) return false; }
    else if (a->again) { a->again = false; a->e = (struct app_event){0}; }
    else {
        int64_t got = sys_app_event(&a->e, 0, -1);      /* catch up first, then show the result */
        if (!got) {
            if (!show(a, whole(a))) return false;
            got = sys_app_event(&a->e, limit, a->input);
        }
        if (got < 0) return false;
        if (!got) a->e = (struct app_event){0};
    }
    switch (a->e.type) {
    case APP_POINTER: {
        bool held = a->e.buttons & 1;
        a->pressed = held && !a->held;
        a->released = !held && a->held;
        a->held = held;
        a->mx = a->e.x;
        a->my = a->e.y;
        if (a->pressed && a->look.touch) a->keys = false;
        break;
    }
    case APP_CLOSE: a->closing = true; break;
    case APP_FOCUS: a->active = a->e.x; break;
    case APP_LOOK: sys_app_look(NULL, &a->look); break;
    case APP_RESIZE: {                      /* a picture too large for this program's memory: stay as it was, nothing typed is lost */
        int w = a->w, h = a->h;
        if (sys_app_size(a->window, a->e.x, a->e.y) == 0 && !new_picture(a, a->e.x, a->e.y) &&
            (sys_app_size(a->window, w, h) || !new_picture(a, w, h))) return false;
        break;
    }
    case APP_KEY:
        if (a->e.key == '\t' || a->e.key > 127) a->keys = true;
        if (a->e.key == '\t' && !a->keep_tab && a->parts > 0) {
            a->focus = (a->focus + (a->e.mods & APP_SHIFT ? a->parts - 1 : 1)) % a->parts;
            a->e.type = APP_NONE;
        }
    }
    if (a->sparing && (a->first || a->e.type == APP_RESIZE || a->e.type == APP_LOOK)) { a->drawn.n = 0; app_dirty_all(a); }
    a->parts_before = a->parts;
    if (a->focus >= a->parts && !a->first && a->parts) a->focus = a->parts - 1;
    a->first = false;
    a->parts = 0;
    a->was = a->is;
    a->is = (struct app_state){ a->mx, a->my, a->focus, a->pushed, a->held, a->active, a->keys };
    gfx_clip(&a->s, a->sparing ? clip : whole(a));
    gfx_fill(&a->s, a->s.clip, C_PANEL);
    return true;
}

/* ---- text ---- */
int app_length(const char *s) { int n = 0; while (s[n]) n++; return n; }
void app_copy(char *to, const char *from, int size) {
    int n = 0;
    for (; n < size - 1 && from[n]; n++) to[n] = from[n];
    to[n] = '\0';
}
static bool line_seen(const struct app *a, int y) { return y < a->s.clip.y + a->s.clip.h && y + FONT_H > a->s.clip.y; }
int app_text(struct app *a, int x, int y, const char *s, uint32_t color) {
    if (line_seen(a, y)) gfx_text(&a->s, x, y, s, color, 1);
    return x + app_length(s) * FONT_W;
}
int app_text_fit(struct app *a, int x, int y, int cols, const char *s, uint32_t color) {
    int n = app_length(s), shown = n > cols ? cols : n;
    for (int i = 0; i < shown && line_seen(a, y); i++) gfx_glyph(&a->s, x + i * FONT_W, y, n > cols && i >= cols - 2 ? '.' : s[i], color, 1);
    return x + (shown > 0 ? shown : 0) * FONT_W;
}
void app_add(struct app_str *t, const char *s) {
    while (*s && t->n < (int)sizeof t->s - 1) t->s[t->n++] = *s++;
    t->s[t->n] = '\0';
}
void app_add_number(struct app_str *t, uint64_t v, int width, char pad) {
    char d[32];
    int n = 31;
    d[n] = '\0';
    do d[--n] = (char)('0' + v % 10); while ((v /= 10) && n > 1);
    while (31 - n < width && n > 0) d[--n] = pad;
    app_add(t, d + n);
}
void app_add_size(struct app_str *t, uint64_t bytes) {
    if (bytes < 1024) { app_add_number(t, bytes, 1, ' '); app_add(t, " B"); return; }
    bool big = bytes >= 1024 * 1024;
    uint64_t tenths = bytes * 10 / (big ? 1024 * 1024 : 1024);
    app_add_number(t, tenths / 10, 1, ' ');
    if (tenths < 1000) { app_add(t, "."); app_add_number(t, tenths % 10, 1, ' '); }
    app_add(t, big ? " MiB" : " KiB");
}

/* ---- parts ---- */
void app_line(struct app *a, int y) { gfx_fill(&a->s, (struct rect){ 0, y, a->w, 1 }, C_EDGE); }
void app_round(struct app *a, struct rect r, int radius, uint32_t color) { if (app_seen(a, r)) gfx_round(&a->s, r, radius, color); }
static void box(struct app *a, struct rect r, int radius, uint32_t edge, uint32_t fill) {
    app_round(a, r, radius, edge);
    app_round(a, (struct rect){ r.x + 1, r.y + 1, r.w - 2, r.h - 2 }, radius - 1, fill);
}
#define RADIUS(a) ((a)->look.touch ? 10 : 4)
void app_box(struct app *a, struct rect r, uint32_t edge, uint32_t fill) { box(a, r, RADIUS(a), edge, fill); }
static bool within(int x, int y, struct rect r) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
static bool over(const struct app *a, struct rect r) { return within(a->mx, a->my, r); }
static bool used_up(struct app *a) { a->e.type = APP_NONE; app_redraw(a); return true; }

/* How a part looks in some state. A finger does not hover: on a phone only what is pressed is under it. */
static unsigned looks(const struct app *a, const struct app_state *s, int id, struct rect r) {
    if (a->quiet) return 0;
    bool here = within(s->mx, s->my, r), down = s->pushed == id && s->held && here;
    return (s->active && s->keys && s->focus == id ? APP_RING : 0) | ((a->look.touch ? down : here) ? APP_HOT : 0) | (down ? APP_DOWN : 0);
}
static unsigned look_now(struct app *a, int id, struct rect r) {
    if (a->sparing && looks(a, &a->was, id, r) != looks(a, &a->is, id, r)) app_dirty(a, r);
    struct app_state now = { a->mx, a->my, a->focus, a->pushed, a->held, a->active, a->keys };
    return looks(a, &now, id, r);
}
bool app_area(struct app *a, struct rect r, unsigned *look) {
    int id = a->parts++;
    bool here = over(a, r);
    if (a->pressed && here) {               /* a finger on a button leaves the keyboard to the field */
        if (!a->look.touch) a->focus = id;
        a->pushed = id;
        app_redraw(a);
    }
    *look = look_now(a, id, r);
    if (a->released && a->pushed == id && here) { a->pushed = -1; a->released = false; return used_up(a); }
    return a->e.type == APP_KEY && a->focus == id && a->keys && (a->e.key == '\n' || a->e.key == ' ') && used_up(a);
}

int app_button_width(const char *label) { return (app_length(label) + 3) * FONT_W; }
bool app_button(struct app *a, int x, int y, int w, const char *label, enum app_kind kind) {
    if (!w) w = app_button_width(label);
    struct rect r = { x, y, w, a->look.touch ? TOUCH_HIGH : APP_ROW };
    bool on = kind != APP_OFF;
    unsigned look = 0;
    bool hit = on && app_area(a, r, &look);
    if (!app_seen(a, r)) return hit;
    uint32_t ink = kind == APP_DANGER ? C_ALERT : kind == APP_MAIN ? a->look.colour : on ? C_TEXT : C_LINE;
    uint32_t edge = look & APP_RING ? a->look.colour : look & APP_HOT ? C_LINE : C_EDGE;
    uint32_t fill = look & APP_DOWN ? C_DESK : !on ? C_PANEL : a->look.touch ? C_EDGE : C_RAISED;      /* without edges to look for on a phone */
    if (kind != APP_BARE || look) app_box(a, r, edge, fill);
    if (!app_sign(a, r, label[0], ink)) app_text(a, x + (w - app_length(label) * FONT_W) / 2, y + (r.h - FONT_H) / 2, label, ink);
    return hit;
}

void app_field_set(struct app_field *f, const char *text) {
    app_copy(f->text, text, sizeof f->text);
    f->n = f->caret = app_length(f->text);
    f->from = 0;
    f->enter = false;
}
static bool field_key(struct app_field *f, uint32_t key) {      /* true: the text changed */
    switch (key) {
    case APP_KEY_LEFT: if (f->caret) f->caret--; return false;
    case APP_KEY_RIGHT: if (f->caret < f->n) f->caret++; return false;
    case APP_KEY_HOME: f->caret = 0; return false;
    case APP_KEY_END: f->caret = f->n; return false;
    case '\b': if (!f->caret) return false; f->caret--; break;
    case APP_KEY_DELETE: if (f->caret == f->n) return false; break;
    default:
        if (key < 32 || key > 126 || f->n >= (int)sizeof f->text - 1) return false;
        for (int i = f->n++; i >= f->caret; i--) f->text[i + 1] = f->text[i];
        f->text[f->caret++] = (char)key;
        return true;
    }
    for (int i = f->caret; i < f->n; i++) f->text[i] = f->text[i + 1];
    f->n--;
    return true;
}
bool app_field(struct app *a, int x, int y, int w, struct app_field *f, const char *hint) {
    const int side = a->look.touch ? 12 : 8;
    struct rect r = { x, y, w, a->look.touch ? TOUCH_HIGH : APP_ROW };
    int id = a->parts++, cols = (w - 2 * side) / FONT_W, was_caret = f->caret;
    bool changed = false;
    f->enter = false;
    if (a->focus == id && !a->quiet) a->field_here = true;
    if (a->pressed && over(a, r)) {
        a->focus = id;
        f->caret = f->from + (a->mx - x - side + FONT_W / 2) / FONT_W;
        if (f->caret > f->n) f->caret = f->n;
        if (f->caret < 0) f->caret = 0;
        app_redraw(a);
    }
    if (a->e.type == APP_KEY && a->focus == id && !(a->e.mods & APP_CTRL) && a->e.key != APP_KEY_ESC && a->e.key != APP_KEY_UP && a->e.key != APP_KEY_DOWN) {
        if (a->e.key == '\n') f->enter = true;
        else changed = field_key(f, a->e.key);
        used_up(a);
    }
    if (f->caret < f->from) f->from = f->caret;
    if (f->caret > f->from + cols - 1) f->from = f->caret - cols + 1;
    unsigned look = look_now(a, id, r);
    bool had = a->was.active && a->was.focus == id, has = a->is.active && a->is.focus == id;
    if (a->sparing && (changed || f->caret != was_caret || had != has)) app_dirty(a, r);
    if (!app_seen(a, r)) return changed;
    bool focus = a->active && a->focus == id;
    app_box(a, r, focus ? a->look.colour : look & APP_HOT ? C_LINE : C_EDGE, C_DESK);
    int ty = y + (r.h - FONT_H) / 2;
    if (!f->n) app_text_fit(a, x + side, ty, cols, hint, C_DIM);
    for (int i = 0; i < cols && f->from + i < f->n; i++) gfx_glyph(&a->s, x + side + i * FONT_W, ty, f->text[f->from + i], C_BRIGHT, 1);
    if (focus) gfx_fill(&a->s, (struct rect){ x + side - 1 + (f->caret - f->from) * FONT_W, ty - 1, 2, FONT_H + 2 }, a->look.colour);
    return changed;
}

/* The keys of a list. Returns the row that Enter opens, or -1. */
static int list_keys(struct app *a, int id, struct app_list *l, int count, int rows) {
    int opened = -1;
    if (a->e.type == APP_KEY && a->focus == id && a->keys && !(a->e.mods & APP_CTRL)) {
        bool mine = true;
        switch (a->e.key) {
        case APP_KEY_UP: l->selected--; break;
        case APP_KEY_DOWN: l->selected++; break;
        case APP_KEY_PAGE_UP: l->selected -= rows; break;
        case APP_KEY_PAGE_DOWN: l->selected += rows; break;
        case APP_KEY_HOME: l->selected = 0; break;
        case APP_KEY_END: l->selected = count - 1; break;
        case '\n': if (count) opened = l->selected; break;
        default: mine = false;
        }
        if (mine) used_up(a);
    }
    if (l->selected >= count) l->selected = count - 1;
    if (l->selected < 0) l->selected = 0;
    return opened;
}
static void scroll_bar(struct app *a, struct rect r, int seen, int all, int at) {       /* seen of all, from at */
    int size = r.h * seen / all < 16 ? 16 : r.h * seen / all;
    app_round(a, (struct rect){ r.x + r.w - 4, r.y + (r.h - size) * at / (all - seen), 4, size }, 2, C_LINE);
}

/* On a phone the list follows the finger point by point, and one tap opens a row. */
static struct rect touch_row(const struct app_list *l, int i) { return (struct rect){ l->r.x, l->r.y + i * TOUCH_ROW - l->at, l->r.w, TOUCH_ROW }; }
void app_list_dirty(struct app *a, const struct app_list *l, int index) {
    struct rect r;
    if (overlap(touch_row(l, index), l->r, &r)) app_dirty(a, r);
}
static int touch_list(struct app *a, struct rect r, struct app_list *l, int count, app_row *row) {
    int id = a->parts++, was = l->selected, most = count * TOUCH_ROW - r.h;
    int opened = list_keys(a, id, l, count, r.h / TOUCH_ROW), hot = over(a, r) ? (a->my - r.y + l->at) / TOUCH_ROW : -1;
    l->r = r;
    l->asked = -1;
    if (l->selected != was || a->e.type == APP_RESIZE) {        /* keep it in sight */
        if (l->selected * TOUCH_ROW < l->at) l->at = l->selected * TOUCH_ROW;
        if ((l->selected + 1) * TOUCH_ROW > l->at + r.h) l->at = (l->selected + 1) * TOUCH_ROW - r.h;
    }
    if (a->e.type == APP_WHEEL) l->at -= a->e.x;                        /* wherever the finger is: a window has one list */
    if (l->at > most) l->at = most;
    if (l->at < 0) l->at = 0;
    bool dots = l->dots && a->mx >= r.x + r.w - TOUCH_HIGH - TOUCH_GAP;
    if (a->pressed && hot >= 0 && hot < count) { l->selected = hot; l->down = hot + 1; app_redraw(a); }
    if (a->released && hot >= 0 && l->down == hot + 1) { used_up(a); if (dots) l->asked = hot; else opened = hot; }
    if (!a->held) l->down = 0;
    bool shown = l->marked || l->down || (a->keys && a->active && a->focus == id && !a->quiet);
    if (l->at != l->was_at || count != l->was_count) app_dirty(a, r);
    else if (l->selected != l->was_selected || shown != l->was_marked) { app_list_dirty(a, l, l->selected); app_list_dirty(a, l, l->was_selected); }
    l->was_at = l->at;
    l->was_count = count;
    l->was_selected = l->selected;
    l->was_marked = shown;
    struct rect all = a->s.clip, inside;
    if (!overlap(all, r, &inside)) return opened;
    gfx_clip(&a->s, inside);                /* the first and last rows may stick out */
    for (int i = (inside.y - r.y + l->at) / TOUCH_ROW; i < count; i++) {
        struct rect line = touch_row(l, i);
        if (line.y >= inside.y + inside.h) break;
        if (i == l->selected && shown) app_round(a, (struct rect){ line.x + 4, line.y + 2, line.w - 8, line.h - 4 }, 10, C_EDGE);
        else if (i) gfx_fill(&a->s, (struct rect){ line.x + TOUCH_SIDE, line.y, line.w - 2 * TOUCH_SIDE, 1 }, C_RAISED);
        int end = l->dots ? TOUCH_HIGH : TOUCH_SIDE;
        for (int d = 0; l->dots && d < 3; d++) app_round(a, (struct rect){ line.x + line.w - 30 + d * 6, line.y + TOUCH_ROW / 2 - 1, 3, 3 }, 1, C_DIM);
        row(a, i, (struct rect){ line.x + TOUCH_SIDE, line.y, line.w - TOUCH_SIDE - end, line.h }, i == l->selected && shown ? C_BRIGHT : C_TEXT);
    }
    if (most > 0) scroll_bar(a, (struct rect){ r.x, r.y + 4, r.w - 2, r.h - 8 }, r.h, count * TOUCH_ROW, l->at);
    gfx_clip(&a->s, all);
    return opened;
}

int app_list(struct app *a, struct rect r, struct app_list *l, int count, app_row *row) {
    if (a->look.touch) return touch_list(a, r, l, count, row);
    const int height = 24;
    int id = a->parts++, rows = r.h / height, was = l->selected;
    int opened = list_keys(a, id, l, count, rows);
    if (l->selected != was || a->e.type == APP_RESIZE) {        /* keep it in sight */
        if (l->selected < l->top) l->top = l->selected;
        if (l->selected >= l->top + rows) l->top = l->selected - rows + 1;
    }
    if (a->e.type == APP_WHEEL && over(a, r)) l->top -= a->e.y * 3;
    if (l->top > count - rows) l->top = count - rows;
    if (l->top < 0) l->top = 0;
    int hot = over(a, r) ? l->top + (a->my - r.y) / height : -1;
    if (hot >= l->top + rows) hot = -1;     /* the strip below the last whole row */
    if (a->pressed && over(a, r)) {
        a->focus = id;
        if (hot >= 0 && hot < count) { if (hot == l->selected) opened = hot; l->selected = hot; }
        app_redraw(a);
    }
    bool bar = count > rows, focus = a->active && a->focus == id;
    int wide = r.w - (bar ? 10 : 0);
    for (int i = l->top; i < count && i < l->top + rows; i++) {
        struct rect line = { r.x, r.y + (i - l->top) * height, wide, height };
        if (i == l->selected) {
            gfx_round(&a->s, line, 4, C_EDGE);
            if (focus) gfx_fill(&a->s, (struct rect){ line.x, line.y + 5, 2, height - 10 }, a->look.colour);
        } else if (i == hot) gfx_round(&a->s, line, 4, C_RAISED);
        row(a, i, (struct rect){ line.x + 12, line.y + (height - FONT_H) / 2, line.w - 24, FONT_H }, i == l->selected ? C_BRIGHT : C_TEXT);
    }
    if (bar) scroll_bar(a, r, rows, count, l->top);
    return opened;
}

/* ---- files ---- */
const char *app_reason(int64_t rc) {
    switch (rc) {
    case E_NOENT: return "Not found.";
    case E_INVAL: return "That name cannot be used.";
    case E_EXIST: return "That name is taken, or the folder is not empty.";
    case E_NOSPC: return "The disk is full.";
    case E_IO: return "The disk is missing, read-only or damaged.";
    case E_LIMIT: return "Too large.";
    case E_NOMEM: return "Not enough memory.";
    case E_AGAIN: return "Too many programs are running.";
    case E_BADELF: return "This is not a program that can run here.";
    case E_PERM: return "That is not allowed.";
    case E_NOSIG: return "Not from this build, so not started.";
    case E_BADSIG: return "Its signature is wrong, so not started.";
    default: return "It did not work.";
    }
}
int64_t app_read_file(const char *path, char *buf, size_t size) {
    int64_t h = sys_open(path, OPEN_READ), n = 0;
    if (h < 0) return h;
    size_t have = 0;
    while (have < size && (n = sys_read(h, buf + have, size - have)) > 0) have += (size_t)n;
    char more;
    if (n >= 0 && have == size && sys_read(h, &more, 1) > 0) n = E_LIMIT;
    sys_close(h);
    return n < 0 ? n : (int64_t)have;
}
int64_t app_save_file(const char *path, const char *data, size_t n) {
    char temp[PATH_MAX];
    struct app_str name = {0};
    app_add(&name, ".new-");
    app_add_number(&name, (uint64_t)sys_getpid(), 1, ' ');
    int slash = -1;
    for (int i = 0; path[i]; i++) if (path[i] == '/') slash = i;
    if (slash < 0 || slash + 1 + name.n >= PATH_MAX) return E_INVAL;
    app_copy(temp, path, slash + 2);
    app_copy(temp + slash + 1, name.s, PATH_MAX - slash - 1);
    struct file_stat st;
    if (sys_stat(path, &st) == 0 && st.type == FILE_DIRECTORY) return E_EXIST;      /* before writing anything */
    int64_t h = sys_open(temp, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    if (h < 0) return h;
    int64_t rc = 0;
    for (size_t at = 0; at < n && !rc;) {
        int64_t done = sys_hwrite(h, data + at, n - at);
        if (done <= 0) rc = done ? done : E_NOSPC; else at += (size_t)done;
    }
    sys_close(h);                           /* also stores it for good */
    if (!rc) rc = sys_stat(temp, &st);
    if (!rc && st.size != n) rc = E_IO;
    if (!rc) rc = sys_rename(temp, path);
    if (rc) sys_remove(temp);
    return rc;
}
