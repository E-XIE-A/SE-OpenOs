/* The launcher: type a few letters, press Enter. Programs on the disk are listed too: those in /apps
 * have a window, those in /bin get a terminal. On a phone it is the home screen, with an icon for each
 * program, and it stays open behind the others. */
#include "app_home.h"
struct item { char path[PATH_MAX], what[48]; const char *name; };       /* name: the part of path that is shown */
#define MOST 80
static struct item all[MOST];
static int total, shown[MOST], count;
static struct app a;
static struct app_field field;
static struct app_list list;

static struct item *add(const char *path, const char *what) {
    if (total == MOST) return NULL;
    struct item *it = &all[total++];
    app_copy(it->path, path, sizeof it->path);
    app_copy(it->what, what, sizeof it->what);
    it->name = it->path;
    return it;
}
static bool contains(const char *in, const char *part) {
    for (;; in++) {
        int i = 0;
        while (part[i] && (in[i] | 32) == (part[i] | 32)) i++;
        if (!part[i]) return true;
        if (!*in) return false;
    }
}
static void filter(void) {
    count = 0;
    for (int pass = 0; pass < 2; pass++)    /* a match in the name comes before one in the description */
        for (int i = 0; i < total; i++) {
            bool named = contains(all[i].name, field.text);
            if (pass ? !named && contains(all[i].what, field.text) : named) shown[count++] = i;
        }
    list = (struct app_list){0};
}
static void row(struct app *app, int i, struct rect r, uint32_t ink) {
    const struct item *it = &all[shown[i]];
    app_text_fit(app, r.x, r.y, 16, it->name, ink);
    app_text_fit(app, r.x + 18 * FONT_W, r.y, r.w / FONT_W - 18, it->what, C_DIM);
}
/* The window goes first, so that the new one never has to share the screen with it. */
static void start(const char *name) {
    app_shut(&a);
    int64_t pid = app_start_file(name);
    if (pid >= 0) return;
    struct app_str s = {0};
    app_add(&s, app_reason(pid));
    app_add(&s, " ");
    app_add(&s, name);
    s.s[APP_NOTE_MAX - 1] = '\0';
    sys_app_notify(s.s);
}
static void list_folder(const char *folder, const char *what) {
    struct dirent d;
    for (uint64_t i = 0; sys_list(folder, i, &d) == 1; i++) {
        char path[PATH_MAX];
        app_copy(path, folder, sizeof path);
        int n = app_length(path);
        path[n++] = '/';
        app_copy(path + n, d.name, (int)sizeof path - n);
        if (d.type == FILE_REGULAR) add(path, what);
    }
}
/* The add-ons that are switched on: /addons/on has their names, one in each line. */
static void list_addons(void) {
    static char on[2048];
    app_read_text("/addons/on", on, sizeof on);
    for (char *at = on; *at;) {
        char name[32], path[PATH_MAX], words[48];
        int n = 0;
        for (; *at && *at != '\n'; at++) if (n < (int)sizeof name - 1) name[n++] = *at;
        if (*at) at++;
        name[n] = '\0';
        struct app_str s = {0};
        app_add(&s, "/addons/"); app_add(&s, name); app_add(&s, "/"); app_add(&s, name);
        app_copy(path, s.s, sizeof path);
        struct file_stat st;
        if (!n || sys_stat(path, &st) || st.type != FILE_REGULAR) continue;
        app_copy(path + 9 + n, "about", 6);
        app_read_text(path, words, sizeof words);
        for (int i = 0; words[i]; i++) if (words[i] == '\n') words[i] = '\0';
        struct item *it = add(s.s, words[0] ? words : "an add-on");
        if (it) it->name = it->path + 9 + n;
    }
}
static void list_all(void) {
    total = 0;
    add("terminal", "a shell in a window");
    add("files", "browse, rename and delete files");
    add("editor", "write and change text files");
    add("monitor", "running programs, memory and cpu");
    add("settings", "accent colour, clock, pointer speed");
    add("notices", "messages from programs and the system");
    list_folder("/apps", "from the disk");
    list_addons();
}

/* ---- the home screen ---- */
static int first_name(const char *path) { int n = 0; for (int i = 0; path[i]; i++) if (path[i] == '/') n = i + 1; return n; }
static bool start_here(const char *path) {  /* this window stays */
    int64_t pid = app_start_file(path);
    if (pid < 0) sys_app_notify(app_reason(pid));
    return pid >= 0;
}
static void fill(struct home *h) {
    const char *names[MOST];
    list_all();
    for (int i = 0; i < total; i++) names[i] = all[i].path + first_name(all[i].path);
    home_fill(h, names, total);
    app_dirty_all(&a);
}
static int home(void) {
    static struct home h = { .starting = -1 };
    bool away = false;
    a.sparing = true;
    fill(&h);
    while (app_next(&a, a.active || h.starting >= 0 ? home_wait(&h) : APP_FOREVER)) {
        a.closing = false;                  /* there is nothing behind it */
        if (a.e.type == APP_FOCUS) {        /* back again: programs may have come or gone */
            if (a.active && away) fill(&h);
            away = !a.active;
        }
        int chosen = home_draw(&a, &h);
        if (chosen >= 0 && !start_here(all[chosen].path)) { h.starting = -1; app_dirty_all(&a); }
    }
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    struct app_look look = {0};
    sys_app_look(NULL, &look);
    list_all();
    if (!look.touch) list_folder("/bin", "from the disk, in a terminal");
    if (!app_open(&a, "launcher", 520, 404, APP_CENTRED)) return 1;
    if (look.touch) return home();
    app_field_set(&field, "");
    filter();
    while (app_next(&a, APP_FOREVER) && !a.closing) {
        if (app_key_is(&a, APP_KEY_ESC, 0)) break;
        if (a.focus == 0 && app_key_is(&a, APP_KEY_DOWN, 0) && list.selected < count - 1) list.selected++;
        if (a.focus == 0 && app_key_is(&a, APP_KEY_UP, 0) && list.selected > 0) list.selected--;
        if (app_field(&a, 16, 16, a.w - 32, &field, "Type to search, or the path of a program")) filter();
        bool enter = field.enter;
        struct rect r = { 8, 56, a.w - 16, 8 * 24 };
        int opened = app_list(&a, r, &list, count, row);
        bool path = field.text[0] == '/' && !count;
        if (enter && count) opened = list.selected;
        if (!count) app_text_fit(&a, 20, 60, 60, path ? "Enter runs this file." : "Nothing with that name.", C_DIM);
        const char *chosen = opened >= 0 && opened < count ? all[shown[opened]].path : enter && path ? field.text : NULL;
        if (chosen) { start(chosen); return 0; }
        app_line(&a, 280);
        static const char *const keys[][2] = {
            { "Alt+Space, F1", "this window" }, { "Alt+Tab, F2", "next window" }, { "Alt+M, F3", "minimise" },
            { "Alt+W, F4", "close" }, { "Alt+arrows", "move; with Shift, resize" }, { "Alt+N, F5", "notices" } };
        for (int i = 0; i < 6; i++) {
            app_text(&a, 20, 290 + i * APP_LINE, keys[i][0], C_TEXT);
            app_text(&a, 20 + 18 * FONT_W, 290 + i * APP_LINE, keys[i][1], C_DIM);
        }
    }
    app_shut(&a);
    return 0;
}
