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
    *a = (struct app){ .window = -1, .input = -1, .mx = -1, .my = -1, .again = true, .first = true, .pushed = -1 };
    struct app_window want = { .w = w, .h = h, .flags = flags };
    app_copy(want.title, title, sizeof want.title);
    if (!new_picture(a, w, h)) { print("Not enough memory for a window.\n"); return false; }
    a->window = sys_app_open(&want);
    if (a->window < 0) { print(a->window == E_IO ? "This program needs a screen.\n" : "Cannot open a window.\n"); return false; }
    sys_app_look(NULL, &a->look);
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
static bool show(struct app *a) {
    struct app_pixels p = { .pixels = (uintptr_t)a->s.px, .stride = a->w, .w = a->w, .h = a->h };
    return sys_app_draw(a->window, &p) == 0;
}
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
static void collect(void) { for (int i = 0; i < STARTED; i++) if (started[i] && sys_wait_now(started[i]) != E_AGAIN) started[i] = 0; }

bool app_next(struct app *a, uint64_t limit) {
    collect();
    a->pressed = a->released = false;
    if (!a->held && !a->again) a->pushed = -1;
    if (a->again) { a->again = false; a->e = (struct app_event){0}; }
    else {
        int64_t got = sys_app_event(&a->e, 0, -1);      /* catch up first, then show the result */
        if (!got) {
            if (!show(a)) return false;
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
        if (a->e.key == '\t' && !a->keep_tab && a->parts > 0) {
            a->focus = (a->focus + (a->e.mods & APP_SHIFT ? a->parts - 1 : 1)) % a->parts;
            a->e.type = APP_NONE;
        }
    }
    a->parts_before = a->parts;
    if (a->focus >= a->parts && !a->first && a->parts) a->focus = a->parts - 1;
    a->first = false;
    a->parts = 0;
    gfx_clip(&a->s, (struct rect){ 0, 0, a->w, a->h });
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
int app_text(struct app *a, int x, int y, const char *s, uint32_t color) {
    gfx_text(&a->s, x, y, s, color, 1);
    return x + app_length(s) * FONT_W;
}
int app_text_fit(struct app *a, int x, int y, int cols, const char *s, uint32_t color) {
    int n = app_length(s), shown = n > cols ? cols : n;
    for (int i = 0; i < shown; i++) gfx_glyph(&a->s, x + i * FONT_W, y, n > cols && i >= cols - 2 ? '.' : s[i], color, 1);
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
void app_box(struct app *a, struct rect r, uint32_t edge, uint32_t fill) {
    gfx_round(&a->s, r, 4, edge);
    gfx_round(&a->s, (struct rect){ r.x + 1, r.y + 1, r.w - 2, r.h - 2 }, 3, fill);
}
static bool over(const struct app *a, struct rect r) { return a->mx >= r.x && a->my >= r.y && a->mx < r.x + r.w && a->my < r.y + r.h; }
static bool used_up(struct app *a) { a->e.type = APP_NONE; app_redraw(a); return true; }

int app_button_width(const char *label) { return (app_length(label) + 3) * FONT_W; }
bool app_button(struct app *a, int x, int y, int w, const char *label, enum app_kind kind) {
    if (!w) w = app_button_width(label);
    struct rect r = { x, y, w, APP_ROW };
    bool on = kind != APP_OFF, hot = over(a, r) && on;
    int id = a->parts;
    if (on) {
        a->parts++;
        if (a->pressed && hot) { a->focus = id; a->pushed = id; app_redraw(a); }
    }
    bool focus = on && a->active && a->focus == id, down = on && a->pushed == id && a->held && hot;
    uint32_t ink = kind == APP_DANGER ? C_ALERT : kind == APP_MAIN ? a->look.colour : on ? C_TEXT : C_LINE;
    app_box(a, r, focus ? a->look.colour : hot ? C_LINE : C_EDGE, down ? C_DESK : on ? C_RAISED : C_PANEL);
    app_text(a, x + (w - app_length(label) * FONT_W) / 2, y + (APP_ROW - FONT_H) / 2, label, ink);
    if (!on) return false;
    if (a->released && a->pushed == id && hot) { a->pushed = -1; a->released = false; return used_up(a); }
    if (a->e.type == APP_KEY && a->focus == id && (a->e.key == '\n' || a->e.key == ' ')) return used_up(a);
    return false;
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
    struct rect r = { x, y, w, APP_ROW };
    int id = a->parts++, cols = (w - 16) / FONT_W;
    bool changed = false;
    f->enter = false;
    if (a->pressed && over(a, r)) {
        a->focus = id;
        f->caret = f->from + (a->mx - x - 8 + FONT_W / 2) / FONT_W;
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
    bool focus = a->active && a->focus == id;
    app_box(a, r, focus ? a->look.colour : over(a, r) ? C_LINE : C_EDGE, C_DESK);
    int ty = y + (APP_ROW - FONT_H) / 2;
    if (!f->n) app_text_fit(a, x + 8, ty, cols, hint, C_DIM);
    for (int i = 0; i < cols && f->from + i < f->n; i++) gfx_glyph(&a->s, x + 8 + i * FONT_W, ty, f->text[f->from + i], C_BRIGHT, 1);
    if (focus) gfx_fill(&a->s, (struct rect){ x + 7 + (f->caret - f->from) * FONT_W, ty - 1, 2, FONT_H + 2 }, a->look.colour);
    return changed;
}

int app_list(struct app *a, struct rect r, struct app_list *l, int count, app_row *row) {
    const int height = 24;
    int id = a->parts++, rows = r.h / height, opened = -1, was = l->selected;
    if (a->e.type == APP_KEY && a->focus == id && !(a->e.mods & APP_CTRL)) {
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
    if (bar) {
        int size = r.h * rows / count < 16 ? 16 : r.h * rows / count;
        gfx_round(&a->s, (struct rect){ r.x + r.w - 4, r.y + (r.h - size) * l->top / (count - rows), 4, size }, 2, C_LINE);
    }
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
