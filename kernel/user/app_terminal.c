/* A window with a shell in it. The shell reads and writes pipes; editing the line happens here.
 * "terminal /bin/NAME" types that path when the shell is ready. On a phone there are buttons for the
 * keys that its keyboard does not have. */
#include "app.h"
#define COLS  152
#define LINES 500
#define ROWS  96
#define PAST  16
static int left = 14, top = 10;             /* margins */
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
/* The line is full. A phone has few columns, so there the word that did not fit goes to the next line as a whole. */
static void wrap(void) {
    struct line *l = at(last);
    int from = l->n;
    while (from > 0 && l->text[from - 1] != ' ') from--;
    next_line();
    if (!a.look.touch || l->n - from > cols / 2) return;
    for (int i = from; i < l->n; i++) at(last)->text[at(last)->n++] = l->text[i];
    l->n = (uint8_t)from;
}
static void put(const char *s, int64_t n) {
    for (; n-- > 0; s++) {
        if (*s == '\n') { next_line(); continue; }
        if (at(last)->n >= cols) { if (*s != ' ') wrap(); else { next_line(); if (a.look.touch) continue; } }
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

/* ---- what the window shows: first which character is where, then the pixels ---- */
enum { TEXT, BRIGHT, PROMPT, CARET };
struct cell { char c; uint8_t look; };
static struct cell cells[ROWS][COLS];
static bool changed_rows[ROWS];             /* on a phone: rows to draw again */
static void put_cell(int row, int col, char c, int look) {
    if (row < 0 || row >= ROWS || col >= COLS || (cells[row][col].c == c && cells[row][col].look == look)) return;
    cells[row][col] = (struct cell){ c, (uint8_t)look };
    changed_rows[row] = true;
}
static int put_line(int row, const struct line *l) {        /* where it ends */
    int prompt = l->n >= 3 && l->text[0] == 's' && l->text[1] == 'h' && (l->text[2] == '>' || l->text[2] == ':') ? 3 : 0, i = 0;
    bool error = prompt && l->text[2] == ':';
    for (; i < l->n && i < cols; i++) put_cell(row, i, l->text[i], i < prompt && !error ? PROMPT : prompt && !error ? BRIGHT : TEXT);
    return i;
}
static void blank(int row, int from) { for (int i = from; i < COLS; i++) put_cell(row, i, ' ', TEXT); }
static void compose(void) {
    int after = at(last)->n, tail = (after + typed_n) / cols;       /* extra rows the typed text needs */
    int64_t bottom = last - back, first = bottom - rows + 1 + (back ? 0 : tail);
    if (first < 0) first = 0;
    int row = 0;
    for (int64_t n = first; n < bottom + (back > 0); n++, row++) blank(row, put_line(row, at(n)));
    if (!back) {
        int col = put_line(row, at(last));
        for (int i = 0; i <= typed_n; i++, col++) {
            if (col == cols) { blank(row++, cols); col = 0; }
            put_cell(row, col, i < typed_n ? typed[i] : ' ', i == caret && a.active ? CARET : BRIGHT);
        }
        blank(row++, col);
    }
    for (; row < ROWS; row++) blank(row, 0);
}
static void draw(void) {
    for (int row = 0; row < ROWS; row++) {
        int y = top + row * APP_LINE;
        if (!app_seen(&a, (struct rect){ 0, y - 1, a.w, APP_LINE })) continue;
        for (int i = 0; i < cols; i++) {
            const struct cell *c = &cells[row][i];
            int x = left + i * FONT_W;
            if (c->look == CARET) gfx_fill(&a.s, (struct rect){ x, y - 1, FONT_W, APP_LINE }, a.look.colour);
            if (c->c != ' ') gfx_glyph(&a.s, x, y, c->c, c->look == CARET ? C_PANEL : c->look == PROMPT ? a.look.colour : c->look == BRIGHT ? C_BRIGHT : C_TEXT, 1);
        }
    }
    if (!back || a.look.touch) return;
    struct app_str s = {0};
    app_add_number(&s, (uint64_t)back, 1, ' ');
    app_add(&s, " lines up");
    app_text(&a, a.w - left - s.n * FONT_W, a.h - 22, s.s, C_DIM);
}
static void scroll(int64_t lines) {
    int64_t most = last + 1 > rows ? last + 1 - rows : 0;
    back += lines;
    if (back > most) back = most;
    if (back > LINES - rows - 1) back = LINES - rows - 1;
    if (back < 0) back = 0;
}
/* The strip below the text on a phone. False: end. */
static bool buttons(int y) {
    static const struct { const char *label; uint32_t key, mods; } all[] = { { "Stop", 'c', APP_CTRL }, { SIGN_UP, APP_KEY_UP, 0 }, { SIGN_DOWN, APP_KEY_DOWN, 0 }, { "Clear", 'l', APP_CTRL } };
    bool go_on = true;
    gfx_fill(&a.s, (struct rect){ 0, y, a.w, TOUCH_FOOT }, C_PANEL);        /* the last row may reach into it */
    app_line(&a, y);
    for (int i = 0; i < 4; i++) {
        struct rect r = app_beside(&a, y + 9, 4, i);
        if (app_button(&a, r.x, r.y, r.w, all[i].label, APP_PLAIN)) go_on = key(all[i].key, all[i].mods) && go_on;
    }
    return go_on;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    const char *first = plain(arg) ? arg : "";
    if (!app_open(&a, "terminal", 680, 452, APP_RESIZABLE)) return 1;
    const bool touch = a.look.touch;
    a.keep_tab = a.keyboard = true;
    a.sparing = touch;
    if (touch) { left = 4; top = 8; }
    cols = 80;
    if (*arg && !*first) { say("That file name has unusual characters, so it was not typed."); next_line(); }
    if (!start()) { sys_app_notify("The shell could not start."); return 1; }
    a.input = from_shell;
    bool open = true;
    while (open && app_next(&a, touch ? APP_FOREVER : 100) && !a.closing) {
        cols = (a.w - (touch ? left + 3 : 2 * left)) / FONT_W;
        rows = (a.h - 2 * top - (touch ? TOUCH_FOOT - top : 0)) / APP_LINE;
        if (cols > COLS) cols = COLS;
        if (rows > ROWS) rows = ROWS;
        if (a.e.type == APP_KEY) { open = key(a.e.key, a.e.mods); a.e.type = APP_NONE; }
        if (a.e.type == APP_WHEEL && !touch) scroll(a.e.y * 3);
        if (a.e.type == APP_WHEEL && touch) {               /* whole lines; the rest waits for the next step */
            static int points;
            points += a.e.x;
            scroll(points / APP_LINE);
            points %= APP_LINE;
        }
        if (a.e.type == APP_INPUT) {
            char buf[512];
            int64_t n = sys_read(from_shell, buf, sizeof buf);
            if (n <= 0) break;              /* the shell has ended */
            put(buf, n);
            if (*first && at_prompt()) { set_typed(first); enter(); first = ""; }
        } else if (!touch && sys_wait_now(shell) != E_AGAIN) { shell = 0; break; }      /* its pipe ends too, and that is an event */
        compose();
        for (int i = 0; i < ROWS; i++) {
            if (changed_rows[i]) app_dirty(&a, (struct rect){ 0, top + i * APP_LINE - 1, a.w, APP_LINE });
            changed_rows[i] = false;
        }
        draw();
        if (touch) open = buttons(a.h - TOUCH_FOOT) && open;
    }
    if (shell) {
        sys_app_stop(shell, 1);
        sys_kill(shell);
        sys_wait(shell);
    }
    app_shut(&a);
    return 0;
}
