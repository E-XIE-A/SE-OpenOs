/* The text editor. Bytes it cannot show are drawn as a dot and kept as they are. On a phone long lines
 * are wrapped (app_rows.h), questions come in a panel, and buttons do what Ctrl+S and Ctrl+O do. */
#include "app.h"
#define MOST   (256 * 1024)
#define GUTTER 5                            /* columns for line numbers */
#define TAB    4
static char text[MOST];
static int size, caret, want = -1;          /* want: column to return to when moving up and down */
static int top, left;                       /* first line and column shown */
static bool changed, follow = true;
static char path[PATH_MAX];
static struct app a;
static struct app_field field;
static enum { EDIT, ASK_OPEN, ASK_NAME, ASK_LEAVE } mode;
static bool leaving, replace;
static const char *problem;
static struct app_str said;

static int start_of(int at) { while (at > 0 && text[at - 1] != '\n') at--; return at; }
static int end_of(int at) { while (at < size && text[at] != '\n') at++; return at; }
static int step(int column, char c) { return c == '\t' ? (column / TAB + 1) * TAB : column + 1; }
static int column_of(int at) { int c = 0; for (int i = start_of(at); i < at; i++) c = step(c, text[i]); return c; }
static int at_column(int start, int column) {
    int c = 0;
    while (start < size && text[start] != '\n' && step(c, text[start]) <= column) c = step(c, text[start++]);
    return start;
}
static int line_of(int at) { int n = 0; for (int i = 0; i < at; i++) n += text[i] == '\n'; return n; }
static int line_start(int line) { int i = 0; while (line > 0 && i < size) line -= text[i++] == '\n'; return i; }
#include "app_rows.h"

static void insert(char c) {
    if (size == MOST) { problem = "The file cannot get any larger than 256 KiB."; return; }
    for (int i = size++; i > caret; i--) text[i] = text[i - 1];
    text[caret++] = c;
    changed = true;
}
static void erase(int at) {                 /* the character there */
    if (at < 0 || at >= size) return;
    for (int i = at; i < size - 1; i++) text[i] = text[i + 1];
    size--;
    caret = at;
    changed = true;
}
static void vertical(int lines) {
    if (a.look.touch) { rows_move(lines); return; }
    int column = want >= 0 ? want : column_of(caret);
    int start = start_of(caret);
    for (; lines < 0 && start > 0; lines++) start = start_of(start - 1);
    for (; lines > 0 && end_of(start) < size; lines--) start = end_of(start) + 1;
    caret = at_column(start, column);
    want = column;
}
static void retitle(void) {
    struct app_str t = {0};
    int name = 0;
    for (int i = 0; path[i]; i++) if (path[i] == '/') name = i + 1;
    app_add(&t, path[0] ? path + name : "new file");
    app_add(&t, " - editor");
    sys_app_title(a.window, t.s);
}
static bool open_file(const char *from) {
    static char fresh[MOST];
    int64_t n = app_read_file(from, fresh, MOST);
    if (n == E_NOENT) {                     /* a new file of that name, made when it is saved */
        n = 0;
        said = (struct app_str){0};
        app_add(&said, "New file");
    } else if (n < 0) { problem = app_reason(n); return false; }
    memcpy(text, fresh, (size_t)n);
    size = (int)n;
    caret = top = left = seen = part = 0;
    changed = false;
    app_copy(path, from, sizeof path);
    retitle();
    return true;
}
static void leave_mode(void) { mode = EDIT; a.focus = 0; a.keep_tab = true; app_redraw(&a); }
static void ask(int what, const char *start) {
    mode = what;
    a.keep_tab = false;
    replace = false;
    problem = NULL;
    app_field_set(&field, start);
    a.focus = 0;
    app_redraw(&a);
}
static bool save(void) {
    if (!path[0]) { ask(ASK_NAME, a.look.touch ? "/home/" : "/"); return false; }
    int64_t rc = app_save_file(path, text, (size_t)size);
    if (rc) { problem = app_reason(rc); return false; }
    changed = false;
    said = (struct app_str){0};
    app_add(&said, "Saved ");
    app_add_size(&said, (uint64_t)size);
    retitle();
    return true;
}
static void key(uint32_t k) {
    int rows = (a.h - 44 - 36) / APP_LINE - 1;
    problem = NULL;
    said.s[said.n = 0] = '\0';
    follow = true;
    if (k == APP_KEY_UP || k == APP_KEY_DOWN) { vertical(k == APP_KEY_UP ? -1 : 1); return; }
    if (k == APP_KEY_PAGE_UP || k == APP_KEY_PAGE_DOWN) { vertical(k == APP_KEY_PAGE_UP ? -rows : rows); return; }
    want = -1;
    switch (k) {
    case APP_KEY_LEFT: if (caret) caret--; break;
    case APP_KEY_RIGHT: if (caret < size) caret++; break;
    case APP_KEY_HOME: caret = start_of(caret); break;
    case APP_KEY_END: caret = end_of(caret); break;
    case APP_KEY_DELETE: erase(caret); break;
    case '\b': if (caret) erase(caret - 1); break;
    case '\t': do insert(' '); while (!problem && column_of(caret) % TAB); break;       /* problem: no room for more */
    default: if (k == '\n' || (k >= 32 && k < 127)) insert((char)k);
    }
}
static void draw_text(struct rect r) {
    int rows = r.h / APP_LINE, cols = r.w / FONT_W - GUTTER - 2, line = line_of(caret), column = column_of(caret);
    a.parts++;                              /* part 0: the text itself */
    if (a.e.type == APP_WHEEL) { top -= a.e.y * 3; follow = false; }
    if (follow) {
        if (line < top) top = line;
        if (line >= top + rows) top = line - rows + 1;
        if (column < left) left = column;
        if (column >= left + cols) left = column - cols + 1;
    }
    int lines = line_of(size) + 1;
    if (top > lines - 1) top = lines - 1;
    if (top < 0) top = 0;
    int at = line_start(top), x0 = r.x + (GUTTER + 1) * FONT_W;
    for (int i = 0; i < rows && top + i < lines; i++) {
        int y = r.y + i * APP_LINE, c = 0;
        bool here = top + i == line;
        struct app_str n = {0};
        app_add_number(&n, (uint64_t)(top + i + 1), GUTTER - 1, ' ');
        if (here) gfx_fill(&a.s, (struct rect){ 0, y - 1, a.w, APP_LINE }, C_RAISED);
        app_text(&a, r.x, y, n.s, here ? C_TEXT : C_LINE);
        if (a.pressed && a.my >= y - 1 && a.my < y - 1 + APP_LINE && a.mx < r.x + r.w) {
            caret = at_column(at, left + (a.mx - x0 + FONT_W / 2 > 0 ? (a.mx - x0 + FONT_W / 2) / FONT_W : 0));
            want = -1;
            a.focus = 0;
            app_redraw(&a);
        }
        for (;; at++) {
            if (at == caret && a.active && mode == EDIT && c >= left && c <= left + cols)
                gfx_fill(&a.s, (struct rect){ x0 + (c - left) * FONT_W - 1, y - 1, 2, APP_LINE }, a.look.colour);
            if (at == size || text[at] == '\n') break;
            char ch = text[at];
            if (ch != '\t' && c >= left && c < left + cols) {
                bool odd = ch < 32 || ch > 126;
                gfx_glyph(&a.s, x0 + (c - left) * FONT_W, y, odd ? '.' : ch, odd ? C_ALERT : C_TEXT, 1);
            }
            c = step(c, ch);
        }
        at++;
    }
}
/* Answers to the questions. A new file asks for its name before it is saved; then the user closes again. */
static void unsaved(bool keep) {
    bool to_close = leaving;
    leave_mode();
    if (!keep) changed = false;
    if (keep && !save()) return;
    if (to_close) a.closing = true; else ask(ASK_OPEN, a.look.touch ? "/home/" : "/");
}
static void path_given(void) {
    struct file_stat st;
    problem = NULL;
    if (mode == ASK_OPEN) { if (open_file(field.text)) leave_mode(); }
    else if (!replace && sys_stat(field.text, &st) == 0) {
        if (st.type == FILE_DIRECTORY) problem = "That is a folder.";
        else { replace = true; problem = "That file exists. Once more replaces it."; }
    } else {
        app_copy(path, field.text, sizeof path);
        if (save()) leave_mode(); else path[0] = '\0';
    }
}
/* Questions take the place of the status line. */
static void question(int y) {
    int cancel = a.w - 16 - app_button_width("Cancel");
    bool no = false;
    if (mode == ASK_LEAVE) {
        int discard = cancel - 8 - app_button_width("Discard"), keep = discard - 8 - app_button_width("Save");
        app_text_fit(&a, 16, y + 6, (keep - 24) / FONT_W, "There are unsaved changes.", C_BRIGHT);
        bool yes = app_button(&a, keep, y, 0, "Save", APP_MAIN);
        bool drop = app_button(&a, discard, y, 0, "Discard", APP_DANGER);
        no = app_button(&a, cancel, y, 0, "Cancel", APP_PLAIN) || app_key_is(&a, APP_KEY_ESC, 0);
        if (yes || drop) unsaved(yes);
    } else {
        const char *label = mode == ASK_OPEN ? "Open" : replace ? "Replace" : "Save";
        int ok = cancel - 8 - app_button_width(label);
        if (app_field(&a, 16, y, ok - 24, &field, "Path, such as /home/note")) replace = false;
        bool go = field.enter;
        go = app_button(&a, ok, y, 0, label, APP_MAIN) || go;
        no = app_button(&a, cancel, y, 0, "Cancel", APP_PLAIN) || app_key_is(&a, APP_KEY_ESC, 0);
        if (go) path_given();
        app_redraw(&a);
        if (!go && !no && a.e.type == APP_NONE) a.again = false;
    }
    if (no) { problem = NULL; leave_mode(); }
}

/* ---- on a phone ---- */
static bool beside(int y, int n, int i, const char *label, enum app_kind kind) {
    struct rect r = app_beside(&a, y, n, i);
    return app_button(&a, r.x, r.y, r.w, label, kind);
}
static void sheet(void) {
    int high = 2 * TOUCH_SIDE + (mode == ASK_LEAVE ? 44 + TOUCH_HIGH : 62 + 2 * TOUCH_HIGH + TOUCH_GAP), y = app_sheet(&a, high), cols = (a.w - 2 * TOUCH_SIDE) / FONT_W;
    bool no;
    app_text(&a, TOUCH_SIDE, y, mode == ASK_LEAVE ? "There are unsaved changes." : mode == ASK_OPEN ? "Open a file" : "Save as", C_BRIGHT);
    if (mode == ASK_LEAVE) {
        y += 44;
        no = beside(y, 3, 0, "Cancel", APP_PLAIN);
        bool drop = beside(y, 3, 1, "Discard", APP_DANGER), keep = beside(y, 3, 2, "Save", APP_MAIN);
        if (keep || drop) { unsaved(keep); return; }
    } else {
        app_wrap(&a, TOUCH_SIDE, y + APP_LINE + 2, cols, 2, problem ? problem : "Its path, such as /home/note.", problem ? C_ALERT : C_DIM);
        y += 62;
        if (app_field(&a, TOUCH_SIDE, y, a.w - 2 * TOUCH_SIDE, &field, "/home/note")) replace = false;
        bool go = field.enter;
        y += TOUCH_HIGH + TOUCH_GAP;
        no = beside(y, 2, 0, "Cancel", APP_PLAIN);
        go = beside(y, 2, 1, mode == ASK_OPEN ? "Open" : replace ? "Replace" : "Save", APP_MAIN) || go;
        if (go) { path_given(); app_dirty_all(&a); return; }
    }
    if (no || app_key_is(&a, APP_KEY_ESC, 0) || app_outside(&a, high)) { problem = NULL; leave_mode(); }
}
/* The second line of the title: where the caret is, or what has just happened. */
static struct app_str place;
static void status(void) {
    static int caret_was = -1, size_was;    /* counting lines takes a while in a long file */
    struct app_str was = place;
    if (said.n) { place = said; caret_was = -1; }
    else if (caret != caret_was || size != size_was) {
        place = (struct app_str){0};
        app_add(&place, "line ");
        app_add_number(&place, (uint64_t)line_of(caret) + 1, 1, ' ');
        app_add(&place, ", column ");
        app_add_number(&place, (uint64_t)column_of(caret) + 1, 1, ' ');
        caret_was = caret;
        size_was = size;
    }
    if (!same(was.s, place.s)) app_dirty(&a, (struct rect){ TOUCH_SIDE, 29, a.w - TOUCH_SIDE, FONT_H });
}
static int phone(void) {
    a.sparing = true;
    while (app_next(&a, APP_FOREVER)) {
        int was = mode, name = 0;
        const char *trouble = problem;
        bool was_changed = changed;
        if (a.closing) {
            if (!changed) break;
            a.closing = false;
            leaving = true;
            ask(ASK_LEAVE, "");
        }
        const struct rect r = { TOUCH_SIDE, TOUCH_HEAD + 7, a.w - 2 * TOUCH_SIDE, a.h - TOUCH_HEAD - 7 };
        const int rows = r.h / APP_LINE;
        wide = r.w / FONT_W < WIDE_MOST ? r.w / FONT_W : WIDE_MOST;
        a.keyboard = mode == EDIT;
        bool open = false;
        if (mode != EDIT) app_quiet(&a);
        else if (a.e.type == APP_KEY) {
            if (app_key_is(&a, 's', APP_CTRL)) save();
            else if (app_key_is(&a, 'o', APP_CTRL)) open = true;
            else if (!(a.e.mods & APP_CTRL)) { key(a.e.key); a.e.type = APP_NONE; }
        } else if (a.e.type == APP_WHEEL) { rows_scroll(a.e.x, rows); follow = false; }
        else if (a.pressed && a.my >= TOUCH_HEAD) { caret = rows_at(r, a.mx, a.my); want = -1; follow = true; problem = NULL; said.s[said.n = 0] = '\0'; }
        if (follow) rows_follow(rows);
        rows_compose(&a, r, a.active && mode == EDIT);
        rows_draw(&a, r);
        status();
        for (int i = 0; path[i]; i++) if (path[i] == '/') name = i + 1;
        const int button = 60, x = a.w - TOUCH_CORNER - 2 * button - TOUCH_GAP;
        app_head(&a, TOUCH_SIDE, a.w - x + TOUCH_GAP, path[0] ? path + name : "new file", "");
        app_text_fit(&a, TOUCH_SIDE, 29, (x - TOUCH_SIDE - TOUCH_GAP) / FONT_W, place.s, C_DIM);
        if (app_button(&a, x, 6, button, "Open", APP_PLAIN)) open = true;
        if (app_button(&a, x + button + TOUCH_GAP, 6, button, "Save", changed ? APP_MAIN : APP_PLAIN)) save();
        if (open) { leaving = false; if (changed) ask(ASK_LEAVE, ""); else ask(ASK_OPEN, path[0] ? path : "/home/"); }
        if (was != EDIT) { app_loud(&a); sheet(); }
        else if (mode == EDIT && problem) app_say(&a, a.h, problem, C_ALERT);
        if (was_changed != changed) app_dirty(&a, (struct rect){ 0, 0, a.w, TOUCH_HEAD });
        if ((int)mode != was || problem != trouble) app_dirty_all(&a);
        if (a.closing) app_redraw(&a);
    }
    app_shut(&a);
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (!app_open(&a, "editor", 720, 500, APP_RESIZABLE)) return 1;
    a.keep_tab = true;
    retitle();
    if (*arg) open_file(arg);
    if (a.look.touch) return phone();
    while (app_next(&a, APP_FOREVER)) {
        if (a.closing) {
            if (!changed) break;
            a.closing = false;
            leaving = true;
            ask(ASK_LEAVE, "");
        }
        bool editing = mode == EDIT, want_open = false;
        if (editing && a.e.type == APP_KEY) {
            if (app_key_is(&a, 's', APP_CTRL)) save();
            else if (app_key_is(&a, 'o', APP_CTRL)) want_open = true;
            else if (!(a.e.mods & APP_CTRL)) { key(a.e.key); a.e.type = APP_NONE; }
        }
        if (a.pressed) follow = false;
        struct rect r = { 8, 52, a.w - 16, a.h - 52 - 48 };
        draw_text(r);
        /* the top row */
        int x = a.w - 16 - app_button_width("Save");
        int end = app_text_fit(&a, 16, 14, (x - 130) / FONT_W, path[0] ? path : "new file", C_BRIGHT);
        if (changed) app_text(&a, end + 16, 14, "changed", a.look.colour);
        if (mode == EDIT) {
            if (app_button(&a, x, 8, 0, "Save", changed ? APP_MAIN : APP_PLAIN)) { save(); a.focus = 0; }
            if (app_button(&a, x - 8 - app_button_width("Open"), 8, 0, "Open", APP_PLAIN)) { want_open = true; a.focus = 0; }
        }
        if (want_open) { leaving = false; if (changed) ask(ASK_LEAVE, ""); else ask(ASK_OPEN, path[0] ? path : "/"); }
        app_line(&a, 43);
        app_line(&a, a.h - 45);
        if (mode != EDIT) {
            a.parts = 0;
            question(a.h - 36);
            if (problem) {
                int n = app_length(problem) * FONT_W + 24;
                app_box(&a, (struct rect){ 16, a.h - 84, n, 30 }, C_LINE, C_RAISED);
                app_text(&a, 28, a.h - 77, problem, C_ALERT);
            }
            if (a.closing) app_redraw(&a);
            continue;
        }
        struct app_str s = {0};
        app_add(&s, "line ");
        app_add_number(&s, (uint64_t)line_of(caret) + 1, 1, ' ');
        app_add(&s, ", column ");
        app_add_number(&s, (uint64_t)column_of(caret) + 1, 1, ' ');
        app_text(&a, 16, a.h - 30, s.s, C_DIM);
        const char *note = problem ? problem : said.s;
        app_text(&a, a.w - 16 - app_length(note) * FONT_W, a.h - 30, note, problem ? C_ALERT : C_DIM);
    }
    app_shut(&a);
    return 0;
}
