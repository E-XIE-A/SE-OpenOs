/* The file manager. On a phone one tap opens, and the three dots at the end of a row ask what else to do. */
#include "app.h"
#define MOST 512
struct item { char name[FILE_NAME_MAX]; uint64_t size; bool folder; };
static struct item items[MOST];
static int count;
static bool more;
static char folder[PATH_MAX] = "/";
static struct app a;
static struct app_list list;
static struct app_field field;
static enum { BROWSE, NEW_FOLDER, RENAME, REMOVE, ITEM } mode;             /* ITEM: only on a phone */
static const char *problem;
static char said[96];

static bool join(char *out, const char *name) {
    int n = app_length(folder);
    if (n + 1 + app_length(name) >= PATH_MAX) { problem = "That path is too long."; return false; }
    app_copy(out, folder, PATH_MAX);
    if (n > 1) out[n++] = '/';
    app_copy(out + n, name, PATH_MAX - n);
    return true;
}
static bool before(const struct item *x, const struct item *y) {        /* folders first, then by name */
    if (x->folder != y->folder) return x->folder;
    const char *p = x->name, *q = y->name;
    while (*p && *p == *q) { p++; q++; }
    return *p < *q;
}
static void load(const char *select) {
    struct dirent d;
    int64_t rc = 0;
    count = 0;
    more = false;
    for (uint64_t i = 0; (rc = sys_list(folder, i, &d)) == 1; i++) {
        if (count == MOST) { more = true; break; }
        struct item it = { .size = d.size, .folder = d.type == FILE_DIRECTORY };
        app_copy(it.name, d.name, sizeof it.name);
        int at = count++;
        for (; at > 0 && before(&it, &items[at - 1]); at--) items[at] = items[at - 1];
        items[at] = it;
    }
    if (rc < 0) problem = app_reason(rc);
    for (int i = 0; select && i < count; i++) if (same(items[i].name, select)) list.selected = i;
}
static void go_up(void) {
    char was[FILE_NAME_MAX];
    int slash = 0;
    for (int i = 0; folder[i]; i++) if (folder[i] == '/') slash = i;
    if (!folder[1]) return;
    app_copy(was, folder + slash + 1, sizeof was);
    folder[slash ? slash : 1] = '\0';
    list = (struct app_list){0};
    load(was);
}
static void open_item(int i) {
    char path[PATH_MAX], start[4];
    if (i < 0 || i >= count || !join(path, items[i].name)) return;
    if (items[i].folder) {
        app_copy(folder, path, sizeof folder);
        list = (struct app_list){0};
        load(NULL);
        return;
    }
    int64_t h = sys_open(path, OPEN_READ), n = h < 0 ? h : sys_read(h, start, 4);
    if (h >= 0) sys_close(h);
    if (n < 0) { problem = app_reason(n); return; }
    bool program = n == 4 && start[0] == 0x7f && start[1] == 'E' && start[2] == 'L' && start[3] == 'F';
    int64_t pid = program ? app_start_file(path) : app_start("editor", path);
    if (pid < 0) problem = app_reason(pid);
}
static void new_file(void) {                /* the editor makes it when it is saved */
    char path[PATH_MAX];
    struct file_stat st;
    bool slash = false;
    for (int i = 0; i < field.n; i++) slash = slash || field.text[i] == '/';
    if (!join(path, field.text)) return;
    int64_t rc = !field.n || slash ? E_INVAL : sys_stat(path, &st) == 0 ? E_EXIST : app_start("editor", path);
    if (rc < 0) { problem = app_reason(rc); return; }
    mode = BROWSE;
    a.focus = 0;
}
static void finish(int64_t rc, const char *what, const char *name) {
    if (rc < 0) { problem = app_reason(rc); return; }
    struct app_str s = {0};
    app_add(&s, what);
    app_add(&s, name);
    app_copy(said, s.s, sizeof said);
    mode = BROWSE;
    a.focus = 0;
    load(name);
    app_redraw(&a);
}
static void act(void) {
    char path[PATH_MAX], to[PATH_MAX];
    if (mode == NEW_FOLDER && join(path, field.text)) finish(field.n ? sys_mkdir(path) : E_INVAL, "Created ", field.text);
    else if (mode == RENAME && join(path, items[list.selected].name) && join(to, field.text)) {
        struct file_stat st;                /* rename would replace a file without asking */
        bool taken = !same(path, to) && sys_stat(to, &st) == 0;
        for (int i = 0; i < field.n; i++) if (field.text[i] == '/') { finish(E_INVAL, "", ""); return; }
        finish(!field.n ? E_INVAL : taken ? E_EXIST : sys_rename(path, to), "Renamed to ", field.text);
    } else if (mode == REMOVE && join(path, items[list.selected].name)) finish(sys_remove(path), "Deleted ", items[list.selected].name);
}
static void ask(int what) {
    if (what != NEW_FOLDER && !count) return;
    mode = what;
    problem = NULL;
    said[0] = '\0';
    app_field_set(&field, what == RENAME ? items[list.selected].name : "");
    app_focus_here(&a);
}
static void icon(int x, int y, bool is_folder, uint32_t ink) {
    if (is_folder) {
        gfx_fill(&a.s, (struct rect){ x, y + 2, 6, 2 }, ink);
        gfx_fill(&a.s, (struct rect){ x, y + 4, 13, 9 }, ink);
        gfx_fill(&a.s, (struct rect){ x + 1, y + 6, 11, 6 }, C_PANEL);
    } else {
        gfx_fill(&a.s, (struct rect){ x + 1, y + 1, 10, 13 }, ink);
        gfx_fill(&a.s, (struct rect){ x + 2, y + 2, 8, 11 }, C_PANEL);
        for (int i = 0; i < 3; i++) gfx_fill(&a.s, (struct rect){ x + 4, y + 4 + 3 * i, 4, 1 }, ink);
    }
}
static void row(struct app *app, int i, struct rect r, uint32_t ink) {
    icon(r.x, r.y, items[i].folder, items[i].folder ? app->look.colour : C_DIM);
    app_text(app, r.x + 24, r.y, items[i].name, ink);
    struct app_str s = {0};
    if (items[i].folder) app_add(&s, "folder"); else app_add_size(&s, items[i].size);
    app_text(app, r.x + r.w - s.n * FONT_W, r.y, s.s, C_DIM);
}
static void bottom_row(int y) {
    if (mode == BROWSE) {
        int x = 16;
        enum app_kind any = count ? APP_PLAIN : APP_OFF;
        if (app_button(&a, x, y, 0, "Open", any)) open_item(list.selected);
        x += app_button_width("Open") + 8;
        if (app_button(&a, x, y, 0, "New folder", APP_PLAIN)) { ask(NEW_FOLDER); return; }
        x += app_button_width("New folder") + 8;
        if (app_button(&a, x, y, 0, "Rename", any)) { ask(RENAME); return; }
        x += app_button_width("Rename") + 8;
        if (app_button(&a, x, y, 0, "Delete", any)) { ask(REMOVE); return; }
        if (app_button(&a, a.w - 16 - app_button_width("Up"), y, 0, "Up", folder[1] ? APP_PLAIN : APP_OFF)) go_up();
        return;
    }
    const char *yes = mode == NEW_FOLDER ? "Create" : mode == RENAME ? "Rename" : "Delete";
    int cancel = a.w - 16 - app_button_width("Cancel"), ok = cancel - 8 - app_button_width(yes);
    bool go = false;
    if (mode == REMOVE) {
        struct app_str s = {0};
        app_add(&s, "Delete ");
        app_add(&s, items[list.selected].name);
        app_add(&s, "? This cannot be undone.");
        app_text_fit(&a, 16, y + 6, (ok - 24) / FONT_W, s.s, C_BRIGHT);
    } else {
        app_field(&a, 16, y, ok - 24, &field, mode == NEW_FOLDER ? "Name of the new folder" : "New name");
        go = field.enter;
    }
    /* Cancel comes first, so that Enter alone never deletes anything. */
    if (app_button(&a, cancel, y, 0, "Cancel", APP_PLAIN) || app_key_is(&a, APP_KEY_ESC, 0)) { mode = BROWSE; a.focus = 0; app_redraw(&a); return; }
    if (app_button(&a, ok, y, 0, yes, mode == REMOVE ? APP_DANGER : APP_MAIN) || go) act();
}
/* ---- on a phone ---- */
static void phone_row(struct app *app, int i, struct rect r, uint32_t ink) {
    int x = r.x, y = r.y + (r.h - 24) / 2;
    if (items[i].folder) {
        app_round(app, (struct rect){ x, y, 12, 8 }, 2, app->look.colour);
        app_round(app, (struct rect){ x, y + 4, 28, 19 }, 3, app->look.colour);
    } else {
        app_round(app, (struct rect){ x + 4, y - 1, 20, 26 }, 3, C_DIM);
        for (int k = 0; k < 3; k++) gfx_fill(&a.s, (struct rect){ x + 8, y + 5 + 5 * k, k == 2 ? 7 : 12, 2 }, C_PANEL);
    }
    struct app_str s = {0};
    if (items[i].folder) app_add(&s, "folder"); else app_add_size(&s, items[i].size);
    app_text_fit(app, x + 44, r.y + 11, (r.w - 44) / FONT_W, items[i].name, ink);
    app_text(app, x + 44, r.y + 29, s.s, C_DIM);
}
#define SHEET_TEXT 62                       /* a title, and two lines below it */
static int sheet_high(int of) {
    if (of == BROWSE) return 0;
    int parts = of == ITEM ? 44 + TOUCH_HIGH + TOUCH_GAP + TOUCH_HIGH : SHEET_TEXT + TOUCH_HIGH + (of == REMOVE ? 0 : TOUCH_HIGH + TOUCH_GAP);
    return parts + 2 * TOUCH_SIDE;
}
static bool beside(int y, int n, int i, const char *label, enum app_kind kind) {
    struct rect r = app_beside(&a, y, n, i);
    return app_button(&a, r.x, r.y, r.w, label, kind);
}
static void sheet(void) {
    const char *name = mode == NEW_FOLDER ? "" : items[list.selected].name;
    int high = sheet_high(mode), y = app_sheet(&a, high), cols = (a.w - 2 * TOUCH_SIDE) / FONT_W;
    struct app_str s = {0};
    if (mode == ITEM) {
        app_text_fit(&a, TOUCH_SIDE, y, cols, name, C_BRIGHT);
        if (items[list.selected].folder) app_add(&s, "folder"); else app_add_size(&s, items[list.selected].size);
        app_text(&a, TOUCH_SIDE, y + APP_LINE, s.s, C_DIM);
        y += 44;
        if (beside(y, 2, 0, "Open", APP_PLAIN)) { mode = BROWSE; open_item(list.selected); }
        else if (beside(y, 2, 1, "Rename", APP_PLAIN)) ask(RENAME);
        else if (beside(y += TOUCH_HIGH + TOUCH_GAP, 2, 0, "Cancel", APP_PLAIN) || app_outside(&a, high)) mode = BROWSE;
        else if (beside(y, 2, 1, "Delete", APP_DANGER)) ask(REMOVE);
        return;
    }
    app_add(&s, mode == NEW_FOLDER ? "New in this folder" : mode == RENAME ? "Rename " : "Delete ");
    app_add(&s, name);
    if (mode == REMOVE) app_add(&s, "?");
    app_text_fit(&a, TOUCH_SIDE, y, cols, s.s, C_BRIGHT);
    const char *more = problem ? problem : mode == REMOVE ? "This cannot be undone." : mode == RENAME ? "Another name for it." : "A name, then what it is.";
    app_wrap(&a, TOUCH_SIDE, y + APP_LINE + 2, cols, 2, more, problem ? C_ALERT : C_DIM);
    y += SHEET_TEXT;
    bool enter = false;
    if (mode != REMOVE) {
        app_field(&a, TOUCH_SIDE, y, a.w - 2 * TOUCH_SIDE, &field, "Name");
        enter = field.enter;
        y += TOUCH_HIGH + TOUCH_GAP;
    }
    int n = mode == NEW_FOLDER ? 3 : 2;
    if (beside(y, n, 0, "Cancel", APP_PLAIN) || app_key_is(&a, APP_KEY_ESC, 0) || app_outside(&a, high)) mode = BROWSE;
    else if (n == 3 && beside(y, n, 1, "Folder", APP_PLAIN)) act();
    else if (n == 3 && (beside(y, n, 2, "File", APP_MAIN) || enter)) new_file();
    else if (n == 2 && (beside(y, n, 1, mode == RENAME ? "Rename" : "Delete", mode == RENAME ? APP_MAIN : APP_DANGER) || enter)) act();
}
static int phone(void) {
    a.sparing = true;
    while (app_next(&a, app_wait()) && !a.closing) {
        int was = mode, foot = a.h - TOUCH_FOOT;
        const char *trouble = problem;
        if (a.e.type == APP_FOCUS && a.active && mode == BROWSE) { load(count ? items[list.selected].name : NULL); app_dirty_all(&a); }
        if ((a.e.type == APP_KEY || a.pressed) && (problem || said[0])) { problem = NULL; said[0] = '\0'; app_dirty_all(&a); }
        struct app_str s = {0};
        app_add_number(&s, (uint64_t)count, 1, ' ');
        app_add(&s, count == 1 ? " item" : " items");
        if (more) app_add(&s, ", and more that are not shown");
        int from = app_length(folder) > 37 ? app_length(folder) - 37 : 0;      /* of a long path the end matters */
        app_head(&a, TOUCH_SIDE, TOUCH_CORNER, folder + from, s.s);
        if (mode != BROWSE) app_quiet(&a);
        list.dots = true;
        list.marked = mode == ITEM || mode == RENAME || mode == REMOVE;
        int opened = app_list(&a, (struct rect){ 0, TOUCH_HEAD, a.w, foot - TOUCH_HEAD }, &list, count, phone_row);
        if (!count) app_text(&a, TOUCH_SIDE, TOUCH_HEAD + 20, problem ? "" : "This folder is empty.", C_DIM);
        app_line(&a, foot);
        bool up = beside(foot + 9, 2, 0, "Up", folder[1] ? APP_PLAIN : APP_OFF) || (mode == BROWSE && app_key_is(&a, '\b', 0));
        bool add = beside(foot + 9, 2, 1, "New", APP_PLAIN);
        if (mode != BROWSE) { app_loud(&a); sheet(); }
        else if (up) { go_up(); app_dirty_all(&a); }
        else if (add) ask(NEW_FOLDER);
        else if (opened >= 0) { open_item(opened); app_dirty_all(&a); }
        else if (list.asked >= 0) ask(ITEM);
        else if (problem || said[0]) app_say(&a, foot, problem ? problem : said, problem ? C_ALERT : C_TEXT);
        if ((int)mode != was) a.focus = 0;   /* the first part of the question: a field, or the harmless button */
        if ((int)mode != was || problem != trouble) app_dirty_all(&a);
    }
    app_shut(&a);
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (!app_open(&a, "files", 600, 440, APP_RESIZABLE)) return 1;
    if (*arg == '/') app_copy(folder, arg, sizeof folder);
    load(NULL);
    if (a.look.touch) return phone();
    while (app_next(&a, 100) && !a.closing) {
        if (a.e.type == APP_FOCUS && a.active && mode == BROWSE) load(count ? items[list.selected].name : NULL);
        if (a.e.type == APP_KEY || a.pressed) { problem = NULL; said[0] = '\0'; }
        int cols = (a.w - 32) / FONT_W;
        app_text_fit(&a, 16, 14, cols, folder, C_BRIGHT);
        app_line(&a, 43);
        struct rect r = { 8, 50, a.w - 16, a.h - 50 - 84 };
        if (mode == BROWSE) {
            int opened = app_list(&a, r, &list, count, row);
            if (opened >= 0) { open_item(opened); app_redraw(&a); }
            if (a.focus == 0) {
                if (app_key_is(&a, '\b', 0)) go_up();
                else if (app_key_is(&a, 'n', 0)) ask(NEW_FOLDER);
                else if (app_key_is(&a, 'r', 0)) ask(RENAME);
                else if (app_key_is(&a, APP_KEY_DELETE, 0)) ask(REMOVE);
                if (mode != BROWSE) a.focus = 0;
            }
        } else {                            /* shown, but it waits for the answer below */
            struct app_event e = a.e;
            bool pressed = a.pressed;
            a.pressed = false;
            a.e.type = APP_NONE;
            app_list(&a, r, &list, count, row);
            a.parts = 0;
            a.e = e;
            a.pressed = pressed;
        }
        if (!count && !problem) app_text(&a, 20, 58, "This folder is empty.", C_DIM);
        struct app_str s = {0};
        app_add_number(&s, (uint64_t)count, 1, ' ');
        app_add(&s, count == 1 ? " item" : " items");
        if (more) app_add(&s, ", and more that are not shown");
        app_text_fit(&a, 16, a.h - 76, cols, problem ? problem : said[0] ? said : s.s, problem ? C_ALERT : C_DIM);
        app_line(&a, a.h - 49);
        bottom_row(a.h - 38);
    }
    app_shut(&a);
    return 0;
}
