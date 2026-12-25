/* The editor's text on a phone: a long line goes on in the next row, if possible after a blank. A row is named by
 * the position of its first character, so nothing has to count the lines before it. For app_editor.c, which has
 * text, size, caret, want, follow and step(). */
#ifndef OPENOS_APP_ROWS_H
#define OPENOS_APP_ROWS_H
#define ROWS_MOST 96
#define WIDE_MOST 160
static int wide = 42;                       /* characters in a row */
static int seen, part;                      /* the first row in the window, and how many points of it are above */
static struct { char cell[ROWS_MOST][WIDE_MOST]; int rows, caret_row, caret_x, top, part; } page;     /* what the window shows */

static int next_row(int row) {              /* -1 after the last */
    int c = 0, blank = -1;
    for (int i = row; i < size; i++) {
        if (text[i] == '\n') return i + 1;
        c = step(c, text[i]);
        if (c > wide && text[i] != ' ') return blank > row ? blank : i > row ? i : i + 1;       /* blanks may stick out */
        if (text[i] == ' ' || text[i] == '\t') blank = i + 1;
    }
    return -1;
}
static int row_of(int at) {
    int row = start_of(at);
    for (int next; (next = next_row(row)) >= 0 && next <= at;) row = next;
    return row;
}
static int row_up(int row, int n) { for (; n > 0 && row > 0; n--) row = row_of(row - 1); return row; }
static int place_in(int row, int at) { int c = 0; for (int i = row; i < at; i++) c = step(c, text[i]); return c; }
static int at_place(int row, int place) {   /* the position in that row nearest to the place */
    int c = 0, next = next_row(row), last = next < 0 ? size : next - 1;
    while (row < last && step(c, text[row]) <= place) c = step(c, text[row++]);
    return row;
}
static void rows_move(int n) {              /* the caret, up or down */
    int row = row_of(caret), place = want >= 0 ? want : place_in(row, caret);
    if (n < 0) row = row_up(row, -n);
    for (int next; n > 0 && (next = next_row(row)) >= 0; n--) row = next;
    caret = at_place(row, place);
    want = place;
}
static void rows_scroll(int points, int rows) {
    part -= points;
    for (; part < 0 && seen > 0; part += APP_LINE) seen = row_of(seen - 1);
    if (part < 0) part = 0;
    int last = row_up(row_of(size), rows - 1);
    for (int next; part >= APP_LINE && seen < last && (next = next_row(seen)) >= 0; part -= APP_LINE) seen = next;
    if (seen >= last) { seen = last; part = 0; }
}
static void rows_follow(int rows) {         /* the caret into the window; does nothing if it is there */
    int row = row_of(caret), at = seen;
    if (row < seen || (row == seen && part)) { seen = row; part = 0; return; }
    for (int i = 0; i < rows && at >= 0; i++, at = next_row(at)) if (at == row) return;
    seen = row_up(row, rows - 1);
    part = 0;
}
/* Fills in what each row shows and names the places in r that are different from the last time. */
static void row_dirty(struct app *app, struct rect r, int i) {      /* the caret is one point further left and higher */
    if (i >= 0) app_dirty(app, (struct rect){ r.x - 1, r.y + i * APP_LINE - part - 1, r.w + 2, APP_LINE + 1 });
}
static void rows_compose(struct app *app, struct rect r, bool with_caret) {
    int row = seen, rows = 0, caret_row = -1, caret_x = 0, shown = (r.h + part + APP_LINE - 1) / APP_LINE;
    bool all = seen != page.top || part != page.part;
    char cell[WIDE_MOST];
    for (; rows < shown && rows < ROWS_MOST && row >= 0; rows++) {
        int next = next_row(row), last = next < 0 ? size : next, c = 0;
        for (int i = 0; i < WIDE_MOST; i++) cell[i] = ' ';
        for (int i = row; i <= last; i++) {
            if (i == caret && (i < last || next < 0)) { caret_row = rows; caret_x = c < wide ? c : wide; }
            if (i == last) break;
            if (text[i] != '\t' && text[i] != '\n' && c < wide) cell[c] = text[i] < 32 || text[i] > 126 ? '\x7f' : text[i];
            c = step(c, text[i]);
        }
        bool new = rows >= page.rows;
        for (int i = 0; i < WIDE_MOST; i++) { new = new || page.cell[rows][i] != cell[i]; page.cell[rows][i] = cell[i]; }
        if (new) row_dirty(app, r, rows);
        row = next;
    }
    for (int i = rows; i < page.rows; i++) row_dirty(app, r, i);
    if (!with_caret) caret_row = -1;
    if (caret_row != page.caret_row || caret_x != page.caret_x) { row_dirty(app, r, page.caret_row); row_dirty(app, r, caret_row); }
    if (all) app_dirty(app, (struct rect){ r.x - 1, r.y - 1, r.w + 2, r.h + 1 });
    page.rows = rows;
    page.caret_row = caret_row;
    page.caret_x = caret_x;
    page.top = seen;
    page.part = part;
}
static void rows_draw(struct app *app, struct rect r) {
    struct rect was = app->s.clip;
    if (!app_seen(app, r)) return;
    int y0 = r.y > was.y ? r.y : was.y, y1 = r.y + r.h < was.y + was.h ? r.y + r.h : was.y + was.h;
    gfx_clip(&app->s, (struct rect){ was.x, y0, was.w, y1 - y0 });      /* the first and the last row may stick out */
    for (int i = 0; i < page.rows; i++) {
        int y = r.y + i * APP_LINE - part;
        if (!app_seen(app, (struct rect){ r.x, y - 1, r.w, APP_LINE })) continue;
        for (int c = 0; c < wide; c++) {
            char ch = page.cell[i][c];
            if (ch != ' ') gfx_glyph(&app->s, r.x + c * FONT_W, y, ch == '\x7f' ? '.' : ch, ch == '\x7f' ? C_ALERT : C_TEXT, 1);
        }
        if (i == page.caret_row) gfx_fill(&app->s, (struct rect){ r.x + page.caret_x * FONT_W - 1, y - 1, 2, APP_LINE }, app->look.colour);
    }
    gfx_clip(&app->s, was);
}
static int rows_at(struct rect r, int x, int y) {      /* the position under a finger */
    int row = seen;
    for (int n = (y - r.y + part) / APP_LINE; n > 0; n--) {
        int next = next_row(row);
        if (next < 0) return size;
        row = next;
    }
    return at_place(row, x < r.x ? 0 : (x - r.x + FONT_W / 2) / FONT_W);
}
#endif
