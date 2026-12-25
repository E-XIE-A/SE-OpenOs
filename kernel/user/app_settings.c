/* Settings: applied at once and kept in /etc/settings. */
#include "app.h"
static struct app a;
static const char *note = "Changes apply at once.";
static bool bad;
static const uint32_t swatch[APP_ACCENTS] = { C_ACCENT, 0x9db07au, 0x7fa6c2u, 0xb796b8u, 0xc9b36eu };
static const char *const accents[APP_ACCENTS] = { "copper", "moss", "steel", "heather", "straw" };
static const char *const clocks[APP_CLOCKS] = { "uptime", "24", "12" };
static const char *const clock_labels[APP_CLOCKS] = { "Time running", "24 hours", "12 hours" };

static void keep(const struct app_look *to) {
    int64_t rc = sys_app_look(to, &a.look);
    struct app_str s = {0};
    app_add(&s, "accent=");
    app_add(&s, accents[a.look.accent]);
    app_add(&s, "\nclock=");
    app_add(&s, clocks[a.look.clock]);
    app_add(&s, "\npointer=");
    app_add_number(&s, a.look.speed, 1, ' ');
    app_add(&s, "\n");
    if (!rc) { sys_mkdir("/etc"); rc = app_save_file("/etc/settings", s.s, (size_t)s.n); }
    bad = rc < 0;
    note = rc ? "Applied, but not saved: no disk to write to." : "Saved in /etc/settings.";
    app_redraw(&a);
}
/* One of several: the chosen one is filled. Arrow keys move along the row, as Tab does. */
static bool choice(int x, int y, int w, const char *label, bool chosen, uint32_t colour) {
    int id = a.parts;
    bool hit = app_button(&a, x, y, w, label, APP_PLAIN);
    if (chosen) gfx_fill(&a.s, (struct rect){ x + 8, y + APP_ROW - 3, w - 16, 2 }, colour);
    if (a.focus == id && a.active && (app_key_is(&a, APP_KEY_RIGHT, 0) || app_key_is(&a, APP_KEY_DOWN, 0))) a.focus++;
    else if (a.focus == id && a.active && id > 0 && (app_key_is(&a, APP_KEY_LEFT, 0) || app_key_is(&a, APP_KEY_UP, 0))) a.focus--;
    return hit;
}
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    if (!app_open(&a, "settings", 560, 348, 0)) return 1;
    while (app_next(&a, APP_FOREVER) && !a.closing) {
        struct app_look to = a.look;
        bool go = false;
        app_text(&a, 24, 24, "Accent colour", C_BRIGHT);
        for (int i = 0; i < APP_ACCENTS; i++) {
            int x = 24 + i * 104;
            if (choice(x, 50, 96, "", (int)a.look.accent == i, swatch[i])) { to.accent = (uint32_t)i; go = true; }
            gfx_round(&a.s, (struct rect){ x + 9, 58, 11, 11 }, 3, swatch[i]);
            app_text(&a, x + 26, 56, accents[i], (int)a.look.accent == i ? C_BRIGHT : C_TEXT);
        }
        app_text(&a, 24, 108, "Clock in the status bar", C_BRIGHT);
        for (int i = 0; i < APP_CLOCKS; i++)
            if (choice(24 + i * 173, 134, 166, clock_labels[i], (int)a.look.clock == i, a.look.colour)) { to.clock = (uint32_t)i; go = true; }
        app_text(&a, 24, 168, sys_time_is_local() ? "The time of day is that of this device." : "The time of day is UTC.", C_DIM);
        app_text(&a, 24, 210, "Pointer speed", C_BRIGHT);
        for (int i = 1; i <= APP_SPEEDS; i++) {
            char label[2] = { (char)('0' + i), '\0' };
            if (choice(24 + (i - 1) * 104, 236, 96, label, (int)a.look.speed == i, a.look.colour)) { to.speed = (uint32_t)i; go = true; }
        }
        app_text(&a, 24, 270, "For a mouse. A tablet points directly.", C_DIM);
        app_line(&a, a.h - 41);
        app_text(&a, 24, a.h - 28, note, bad ? C_ALERT : C_DIM);
        if (go) keep(&to);
    }
    app_shut(&a);
    return 0;
}
