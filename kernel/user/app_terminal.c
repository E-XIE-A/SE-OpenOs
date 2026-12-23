/* A window with a shell in it. The shell reads and writes pipes; editing the line happens here.
 * "terminal /bin/NAME" types that path when the shell is ready. */
#include "app.h"
#define COLS  152
#define LINES 500
#define PAST  16
#define LEFT  14
#define TOP   10
struct line { char text[COLS]; uint8_t n; };
static struct line lines[LINES];
static int64_t last, back;                  /* line being written, and lines scrolled up */
static int cols, rows;
static char typed[240], past[PAST][240];
static int typed_n, caret, past_n, past_at;
static int64_t shell, to_shell = -1, from_shell = -1;
static struct app a;

static struct line *at(int64_t n) { return &lines[n % LINES]; }
static void next_line(void) {
    at(++last)->n = 0;
    if (back) back++;                       /* hold still while looking back */
}
static void put(const char *s, int64_t n) {
    for (; n-- > 0; s++) {
        if (*s == '\n') { next_line(); continue; }
        if (at(last)->n >= cols) next_line();
        int spaces = *s == '\t' ? 8 - at(last)->n % 8 : 1;
        while (spaces-- && at(last)->n < cols) at(last)->text[at(last)->n++] = *s == '\t' ? ' ' : *s < 32 || *s > 126 ? '.' : *s;
    }
}
static void say(const char *s) { put(s, app_length(s)); }
static bool start(void) {
    int32_t in[2], out[2];
    if (sys_pipe(in)) return false;
    if (sys_pipe(out)) return false;
    shell = sys_spawn_io("sh", "", in[0], out[1]);
    sys_close(in[0]);
    sys_close(out[1]);
    to_shell = in[1];
    from_shell = out[0];
    return shell > 0;
}
static void set_typed(const char *s) { app_copy(typed, s, sizeof typed); typed_n = caret = app_length(typed); }
static void enter(void) {
    if (typed_n && !(past_n && same(past[(past_n - 1) % PAST], typed))) app_copy(past[past_n++ % PAST], typed, sizeof typed);
    past_at = past_n;
    say(typed);
    next_line();
    write_all(to_shell, typed, (size_t)typed_n);
    write_all(to_shell, "\n", 1);
    set_typed("");
}
/* A name from a disk could hold anything, and the shell would read "; rm" as a second command. */
static bool plain(const char *s) {
    for (; *s; s++) if (!((*s | 32) >= 'a' && (*s | 32) <= 'z') && !(*s >= '0' && *s <= '9') && *s != '/' && *s != '_' && *s != '-' && *s != '.') return false;
    return true;
}
static bool at_prompt(void) { return at(last)->n == 4 && at(last)->text[0] == 's' && at(last)->text[1] == 'h' && at(last)->text[2] == '>'; }
static bool key(uint32_t k, uint32_t mods) {    /* false: end */
    if (mods & APP_CTRL) {
        if (k == 'c') {
            say(typed);
            say("^C");
            next_line();
            set_typed("");
            if (sys_app_stop(shell, 1) <= 0) write_all(to_shell, "\n", 1);      /* nothing was running: a new prompt */
        }
        if (k == 'l') { struct line now = *at(last); last += rows; for (int i = 0; i < rows; i++) at(last - i)->n = 0; *at(last - rows + 1) = now; last -= rows - 1; }
        if (k == 'd' && !typed_n) return false;
        return true;
    }
    int64_t most = last + 1 > rows ? last + 1 - rows : 0;
    if (most > LINES - rows - 1) most = LINES - rows - 1;
    if (k == APP_KEY_PAGE_UP) { back += rows - 2; if (back > most) back = most; return true; }
    if (k == APP_KEY_PAGE_DOWN) { back -= rows - 2; if (back < 0) back = 0; return true; }
    back = 0;
    int oldest = past_n > PAST ? past_n - PAST : 0;
    switch (k) {
    case '\n': enter(); break;
    case '\b': if (caret) { for (int i = --caret; i < typed_n; i++) typed[i] = typed[i + 1]; typed_n--; } break;
    case APP_KEY_DELETE: if (caret < typed_n) { for (int i = caret; i < typed_n; i++) typed[i] = typed[i + 1]; typed_n--; } break;
    case APP_KEY_LEFT: if (caret) caret--; break;
    case APP_KEY_RIGHT: if (caret < typed_n) caret++; break;
    case APP_KEY_HOME: caret = 0; break;
    case APP_KEY_END: caret = typed_n; break;
    case APP_KEY_UP: if (past_at > oldest) set_typed(past[--past_at % PAST]); break;
    case APP_KEY_DOWN: if (past_at < past_n) { past_at++; set_typed(past_at == past_n ? "" : past[past_at % PAST]); } break;
    default:
        if (k < 32 || k > 126 || typed_n >= (int)sizeof typed - 1) break;
        for (int i = typed_n++; i >= caret; i--) typed[i + 1] = typed[i];
        typed[caret++] = (char)k;
    }
    return true;
}
static void draw_line(int y, const struct line *l) {
    int prompt = l->n >= 3 && l->text[0] == 's' && l->text[1] == 'h' && (l->text[2] == '>' || l->text[2] == ':') ? 3 : 0;
    bool error = prompt && l->text[2] == ':';
    for (int i = 0; i < l->n && i < cols; i++)
        if (l->text[i] != ' ') gfx_glyph(&a.s, LEFT + i * FONT_W, y, l->text[i], i < prompt && !error ? a.look.colour : prompt && !error ? C_BRIGHT : C_TEXT, 1);
}
static void draw(void) {
    int after = at(last)->n, tail = (after + typed_n) / cols;       /* extra rows the typed text needs */
    int64_t bottom = last - back, first = bottom - rows + 1 + (back ? 0 : tail);
    if (first < 0) first = 0;
    for (int64_t n = first; n <= bottom; n++) draw_line(TOP + (int)(n - first) * APP_LINE, at(n));
    if (back) {
        struct app_str s = {0};
        app_add_number(&s, (uint64_t)back, 1, ' ');
        app_add(&s, " lines up");
        app_text(&a, a.w - LEFT - s.n * FONT_W, a.h - 22, s.s, C_DIM);
        return;
    }
    int y = TOP + (int)(last - first) * APP_LINE;
    for (int i = 0; i <= typed_n; i++) {
        int c = after + i, x = LEFT + c % cols * FONT_W, row = y + c / cols * APP_LINE;
        bool here = i == caret && a.active;
        if (here) gfx_fill(&a.s, (struct rect){ x, row - 1, FONT_W, APP_LINE }, a.look.colour);
        if (i < typed_n) gfx_glyph(&a.s, x, row, typed[i], here ? C_PANEL : C_BRIGHT, 1);
    }
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    const char *first = plain(arg) ? arg : "";
    if (!app_open(&a, "terminal", 680, 452, APP_RESIZABLE)) return 1;
    a.keep_tab = true;
    cols = 80;
    if (*arg && !*first) { say("That file name has unusual characters, so it was not typed."); next_line(); }
    if (!start()) { sys_app_notify("The shell could not start."); return 1; }
    a.input = from_shell;
    bool open = true;
    while (open && app_next(&a, 100) && !a.closing) {
        cols = (a.w - 2 * LEFT) / FONT_W;
        rows = (a.h - 2 * TOP) / APP_LINE;
        if (cols > COLS) cols = COLS;
        if (a.e.type == APP_KEY) open = key(a.e.key, a.e.mods);
        if (a.e.type == APP_WHEEL) {
            int64_t most = last + 1 > rows ? last + 1 - rows : 0;
            back += a.e.y * 3;
            if (back > most) back = most;
            if (back > LINES - rows - 1) back = LINES - rows - 1;
            if (back < 0) back = 0;
        }
        if (a.e.type == APP_INPUT) {
            char buf[512];
            int64_t n = sys_read(from_shell, buf, sizeof buf);
            if (n <= 0) break;              /* the shell has ended */
            put(buf, n);
            if (*first && at_prompt()) { set_typed(first); enter(); first = ""; }
        } else if (sys_wait_now(shell) != E_AGAIN) { shell = 0; break; }
        draw();
    }
    if (shell) {
        sys_app_stop(shell, 1);
        sys_kill(shell);
        sys_wait(shell);
    }
    app_shut(&a);
    return 0;
}
