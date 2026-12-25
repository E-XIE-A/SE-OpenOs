/* The text terminal. Every character the kernel prints is stored here as well as sent to the
 * serial port. Storing is cheap and never draws, so printing stays fast and cannot recurse;
 * the screen thread (or the panic screen) turns the cells into pixels. */
#include "phone.h"

uint32_t app_cursor = C_ACCENT;

void term_init(struct term *t, struct cell *cells, bool *wrapped, int cols, int rows, int lines) {
    *t = (struct term){ .cells = cells, .wrapped = wrapped, .cols = cols, .rows = rows, .lines = lines };
    for (int i = 0; i < cols * lines; i++) cells[i] = (struct cell){ ' ', INK_TEXT };
    for (int i = 0; i < lines; i++) wrapped[i] = false;
}
static struct cell *line_at(struct term *t, uint64_t line) { return t->cells + line % (uint64_t)t->lines * (uint64_t)t->cols; }
static int history(const struct term *t) {  /* how far back there is to look */
    uint64_t above = t->line + 1 > (uint64_t)t->rows ? t->line + 1 - (uint64_t)t->rows : 0;
    return above < (uint64_t)(t->lines - t->rows) ? (int)above : t->lines - t->rows;
}
static void next_line(struct term *t, bool wrapped) {
    t->line++;
    t->col = 0;
    struct cell *c = line_at(t, t->line);
    for (int i = 0; i < t->cols; i++) c[i] = (struct cell){ ' ', INK_TEXT };
    t->wrapped[t->line % (uint64_t)t->lines] = wrapped;
    if (t->back) t->back = t->back + 1 < history(t) ? t->back + 1 : history(t);     /* hold still while looking back */
}
void term_putc(struct term *t, char c) {
    switch (c) {
    case '\n': next_line(t, false); break;
    case '\r': t->col = 0; break;
    case '\t': t->col = (t->col / 8 + 1) * 8 < t->cols ? (t->col / 8 + 1) * 8 : t->cols; break;
    case '\b':
        if (t->col) t->col--;
        else if (t->line && t->wrapped[t->line % (uint64_t)t->lines]) {
            t->wrapped[t->line % (uint64_t)t->lines] = false;
            t->line--;                      /* back over the edge, as if it had not wrapped */
            t->col = t->cols - 1;
        }
        break;
    default:
        if (c < 32 || c > 126) c = '?';
        if (t->col >= t->cols) next_line(t, true);
        line_at(t, t->line)[t->col++] = (struct cell){ (uint8_t)c, t->ink };
    }
    t->version++;
}
void term_scroll(struct term *t, int lines) {
    uint64_t flags = irq_save();
    int64_t back = (int64_t)t->back + lines, most = history(t);
    t->back = back < 0 ? 0 : back > most ? (int)most : (int)back;
    t->version++;
    irq_restore(flags);
}

void term_set_rows(struct term *t, int rows) {
    uint64_t flags = irq_save();
    t->rows = rows;
    if (t->back > history(t)) t->back = history(t);
    t->version++;
    irq_restore(flags);
}

/* ---- colouring: plain lines get a little emphasis where it helps ---- */
static int find(const struct cell *row, int cols, const char *word) {
    int n = 0;
    while (word[n]) n++;
    for (int at = 0; at + n <= cols; at++) {
        int i = 0;
        while (i < n && row[at + i].ch == (uint8_t)word[i]) i++;
        if (i == n) return at;
    }
    return -1;
}
static void paint(struct cell *row, int from, int to, enum ink ink) {
    for (int i = from; i < to; i++) if ((row[i].ink & 0x7f) == INK_TEXT) row[i].ink = (uint8_t)((row[i].ink & INK_CURSOR) | ink);
}
static void emphasise(struct cell *row, int cols) {
    if (row[0].ch == ' ') return;
    if (find(row, cols, "KERNEL PANIC") >= 0 || find(row, cols, "KERNEL FAULT") >= 0) paint(row, 0, cols, INK_ALERT);
    else if (find(row, cols, "openos>") == 0) { paint(row, 0, 7, INK_ACCENT); paint(row, 7, cols, INK_BRIGHT); }
    else if (find(row, cols, "sh>") == 0) { paint(row, 0, 3, INK_ACCENT); paint(row, 3, cols, INK_BRIGHT); }
    else if (find(row, cols, "[ok]") == 0) paint(row, 0, 4, INK_DIM);
    else if (find(row, cols, "PASS:") == 0) paint(row, 0, 5, INK_DIM);
    else if (find(row, cols, "FAIL:") == 0) paint(row, 0, cols, INK_ALERT);
}

void term_row(struct term *t, int row, struct cell *out) {
    uint64_t flags = irq_save();            /* a consistent copy: printing can happen at any time */
    uint64_t top = t->line + 1 > (uint64_t)t->rows ? t->line + 1 - (uint64_t)t->rows : 0;
    uint64_t line = top - (uint64_t)t->back + (uint64_t)row;
    if (line <= t->line) memcpy(out, line_at(t, line), sizeof *out * (size_t)t->cols);
    else for (int i = 0; i < t->cols; i++) out[i] = (struct cell){ ' ', INK_TEXT };
    if (line == t->line && !t->back) out[t->col < t->cols ? t->col : t->cols - 1].ink |= INK_CURSOR;
    irq_restore(flags);
    emphasise(out, t->cols);
}

void term_draw(struct term *t, struct surface *s, int x, int y, struct cell *shown) {
    static const uint32_t colors[INK_COUNT] = {
        [INK_TEXT] = C_TEXT, [INK_BRIGHT] = C_BRIGHT, [INK_DIM] = C_DIM, [INK_ACCENT] = C_ACCENT, [INK_ALERT] = C_ALERT };
    struct cell now[TERM_COLS];
    for (int r = 0; r < t->rows; r++, y += TERM_LINE_H) {
        term_row(t, r, now);
        struct cell *old = shown ? shown + r * t->cols : NULL;
        int from = 0, to = t->cols;
        if (old) {                          /* only the part of the row that changed */
            while (from < to && old[from].ch == now[from].ch && old[from].ink == now[from].ink) from++;
            while (to > from && old[to - 1].ch == now[to - 1].ch && old[to - 1].ink == now[to - 1].ink) to--;
            if (from == to) continue;
        }
        gfx_fill(s, (struct rect){ x + from * FONT_W, y, (to - from) * FONT_W, TERM_LINE_H }, C_PANEL);
        for (int i = from; i < to; i++) {
            uint32_t color = colors[(now[i].ink & 0x7f) < INK_COUNT ? now[i].ink & 0x7f : INK_TEXT];
            if (color == C_ACCENT) color = app_look.colour;
            if (shown && now[i].ink & INK_CURSOR) {
                gfx_fill(s, (struct rect){ x + i * FONT_W, y, FONT_W, TERM_LINE_H }, app_cursor);
                color = C_PANEL;
            }
            if (now[i].ch != ' ') gfx_glyph(s, x + i * FONT_W, y + (TERM_LINE_H - FONT_H) / 2, (char)now[i].ch, color, 1);
            if (old) old[i] = now[i];
        }
    }
}

/* ---- the kernel console ---- */
static struct cell console_cells[TERM_COLS * TERM_LINES];
static bool console_wrapped[TERM_LINES];
static struct term console;

struct term *console_term(void) {
    if (!console.cells) {                   /* main.c asks for the size of the screen before it prints anything */
        int cols = SCREEN_UPRIGHT ? PHONE_COLS : TERM_COLS;
        term_init(&console, console_cells, console_wrapped, cols, SCREEN_UPRIGHT ? phone_rows(phone_space(false)) : TERM_ROWS, TERM_LINES);
    }
    return &console;
}
void console_ink(enum ink ink) { console_term()->ink = (uint8_t)ink; }
/* Interrupts are masked here. If storing a character ever faults, the fault report comes back
 * through this function: give up on the mirror then, and let the serial port carry on. */
void screen_putc(char c) {
    static volatile bool busy, broken;
    if (busy) broken = true;
    if (broken) return;
    busy = true;
    struct term *t = console_term();
    if (c != '\n' || t->line || t->col) term_putc(t, c);        /* no empty line at the very top */
    busy = false;
}
