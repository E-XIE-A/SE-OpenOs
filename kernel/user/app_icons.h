/* Icons for the home screen: plain shapes on a square of 56 points with round corners. All drawn here, for SE OpenOS. */
#ifndef OPENOS_APP_ICONS_H
#define OPENOS_APP_ICONS_H
#include "app.h"
#define ICON 56
#define I_INK   0x14181cu
/* Muted, and as far apart as the five accent colours. */
enum { I_COPPER = 0xd4925c, I_MOSS = 0x9db07a, I_STEEL = 0x7fa6c2, I_HEATHER = 0xb796b8, I_STRAW = 0xc9b36e, I_ROSE = 0xc98a86, I_TEAL = 0x79b0a6, I_STONE = 0x9aa3ab, I_PLAIN = 0x2a3137 };
struct icon { const char *name; uint32_t ground; void (*draw)(struct surface *s, int x, int y, uint32_t ground); };

static inline void i_box(struct surface *s, int x, int y, int w, int h, int r, uint32_t c) { gfx_round(s, (struct rect){ x, y, w, h }, r, c); }
static inline void i_disc(struct surface *s, int x, int y, int r, uint32_t c) { i_box(s, x - r, y - r, 2 * r, 2 * r, r, c); }
static inline void i_stroke(struct surface *s, int x0, int y0, int x1, int y1, uint32_t c) {        /* round and four points wide */
    int dx = x1 - x0, dy = y1 - y0, n = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    for (int i = 0; i <= n; i += 2) i_disc(s, x0 + dx * i / (n ? n : 1), y0 + dy * i / (n ? n : 1), 2, c);
}
static void i_files(struct surface *s, int x, int y, uint32_t g) {
    i_box(s, x + 13, y + 16, 14, 10, 3, I_INK);
    i_box(s, x + 13, y + 20, 30, 21, 4, I_INK);
    gfx_fill(s, (struct rect){ x + 17, y + 26, 22, 2 }, g);
}
static void i_editor(struct surface *s, int x, int y, uint32_t g) {
    i_box(s, x + 16, y + 12, 24, 32, 4, I_INK);
    for (int i = 0; i < 4; i++) gfx_fill(s, (struct rect){ x + 21, y + 19 + 6 * i, i == 3 ? 8 : 14, 2 }, g);
}
static void i_terminal(struct surface *s, int x, int y, uint32_t g) {
    (void)g;
    i_stroke(s, x + 16, y + 19, x + 25, y + 28, I_INK);
    i_stroke(s, x + 25, y + 28, x + 16, y + 37, I_INK);
    i_box(s, x + 29, y + 35, 13, 4, 2, I_INK);
}
static void i_monitor(struct surface *s, int x, int y, uint32_t g) {
    (void)g;
    static const uint8_t high[4] = { 11, 19, 14, 27 };
    for (int i = 0; i < 4; i++) i_box(s, x + 13 + 8 * i, y + 42 - high[i], 6, high[i], 2, I_INK);
}
static void i_settings(struct surface *s, int x, int y, uint32_t g) {
    static const uint8_t knob[3] = { 34, 20, 30 };
    for (int i = 0; i < 3; i++) {
        i_box(s, x + 13, y + 16 + 11 * i, 30, 3, 1, I_INK);
        i_disc(s, x + knob[i], y + 17 + 11 * i, 6, g);
        i_disc(s, x + knob[i], y + 17 + 11 * i, 4, I_INK);
    }
}
static void i_notices(struct surface *s, int x, int y, uint32_t g) {
    (void)g;
    for (int i = 0; i < 3; i++) {
        i_disc(s, x + 16, y + 18 + 10 * i, 3, I_INK);
        i_box(s, x + 23, y + 16 + 10 * i, i == 1 ? 14 : 20, 4, 2, I_INK);
    }
}
static void i_clock(struct surface *s, int x, int y, uint32_t g) {
    i_disc(s, x + 28, y + 28, 16, I_INK);
    i_disc(s, x + 28, y + 28, 12, g);
    i_box(s, x + 27, y + 19, 3, 11, 1, I_INK);
    i_box(s, x + 27, y + 27, 9, 3, 1, I_INK);
}
static void i_calculator(struct surface *s, int x, int y, uint32_t g) {     /* + - x = */
    (void)g;
    i_box(s, x + 13, y + 18, 12, 3, 1, I_INK);
    i_box(s, x + 17, y + 14, 3, 12, 1, I_INK);
    i_box(s, x + 32, y + 18, 12, 3, 1, I_INK);
    i_stroke(s, x + 15, y + 33, x + 23, y + 41, I_INK);
    i_stroke(s, x + 23, y + 33, x + 15, y + 41, I_INK);
    i_box(s, x + 32, y + 33, 12, 3, 1, I_INK);
    i_box(s, x + 32, y + 39, 12, 3, 1, I_INK);
}
static void i_lights(struct surface *s, int x, int y, uint32_t g) {
    (void)g;
    for (int i = 0; i < 9; i++) i_disc(s, x + 17 + i % 3 * 11, y + 17 + i / 3 * 11, 4, 0xb2 >> i & 1 ? 0xfbeec6u : I_INK);
}
static void i_draw(struct surface *s, int x, int y, uint32_t g) {
    (void)g;
    static const uint8_t way[][2] = { { 14, 36 }, { 18, 25 }, { 24, 20 }, { 28, 26 }, { 28, 34 }, { 33, 37 }, { 38, 31 }, { 41, 20 } };
    for (unsigned i = 1; i < sizeof way / sizeof *way; i++) i_stroke(s, x + way[i - 1][0], y + way[i - 1][1], x + way[i][0], y + way[i][1], I_INK);
    i_disc(s, x + 41, y + 18, 4, I_INK);
}
static const struct icon icons[] = {
    { "files", I_COPPER, i_files }, { "editor", I_STRAW, i_editor }, { "terminal", I_STONE, i_terminal }, { "settings", I_STEEL, i_settings },
    { "monitor", I_MOSS, i_monitor }, { "notices", I_HEATHER, i_notices }, { "calculator", I_TEAL, i_calculator }, { "clock", I_STEEL, i_clock },
    { "draw", I_ROSE, i_draw }, { "lights", I_COPPER, i_lights } };
#endif
