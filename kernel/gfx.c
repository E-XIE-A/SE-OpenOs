/* Clipped drawing. Every shape is cut to the clip rectangle once, in 64-bit arithmetic,
 * so the pixel loops below never need to check. */
#include "gfx.h"
#include "block.h"

static int64_t lo(int64_t a, int64_t b) { return a < b ? a : b; }
static int64_t hi(int64_t a, int64_t b) { return a > b ? a : b; }

/* The part of a x..x+w, y..y+h box that lies inside limit. False when nothing does. */
static bool cut(struct rect limit, int64_t x, int64_t y, int64_t w, int64_t h, struct rect *out) {
    if (w <= 0 || h <= 0 || limit.w <= 0 || limit.h <= 0) return false;
    int64_t x0 = hi(x, limit.x), x1 = lo(x + w, (int64_t)limit.x + limit.w);
    int64_t y0 = hi(y, limit.y), y1 = lo(y + h, (int64_t)limit.y + limit.h);
    if (x0 >= x1 || y0 >= y1) return false;
    *out = (struct rect){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
    return true;
}
static uint32_t *row(const struct surface *s, int y) { return s->px + (ptrdiff_t)y * s->stride; }

/* ---- changed areas ---- */
static int64_t area(struct rect r) { return (int64_t)r.w * r.h; }
static struct rect join(struct rect a, struct rect b) {
    int64_t x0 = lo(a.x, b.x), x1 = hi((int64_t)a.x + a.w, (int64_t)b.x + b.w);
    int64_t y0 = lo(a.y, b.y), y1 = hi((int64_t)a.y + a.h, (int64_t)b.y + b.h);
    return (struct rect){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
}
/* Expects rectangles that are already inside a surface. */
void dirty_add(struct dirty *d, struct rect r) {
    if (r.w <= 0 || r.h <= 0) return;
    int best = -1;
    int64_t least = 0;
    for (int i = 0; i < d->n; i++) {
        int64_t growth = area(join(d->r[i], r)) - area(d->r[i]);
        if (best < 0 || growth < least) { best = i; least = growth; }
    }
    /* Join when that copies nothing extra, or when the list is full. */
    if (best >= 0 && (least <= area(r) || d->n == DIRTY_MAX)) d->r[best] = join(d->r[best], r);
    else d->r[d->n++] = r;
}
static void touch(struct surface *s, struct rect r) { if (s->dirty) dirty_add(s->dirty, r); }

void gfx_present(struct surface *front, struct surface *back) {
    struct dirty todo = *back->dirty;
    back->dirty->n = 0;
    for (int i = 0; i < todo.n; i++) gfx_blit(front, todo.r[i].x, todo.r[i].y, back, todo.r[i]);
}

/* ---- shapes ---- */
void gfx_surface(struct surface *s, uint32_t *px, int w, int h, int stride, struct dirty *dirty) {
    *s = (struct surface){ px, w, h, stride, { 0, 0, w, h }, dirty };
}
void gfx_clip(struct surface *s, struct rect r) {
    if (!cut((struct rect){ 0, 0, s->w, s->h }, r.x, r.y, r.w, r.h, &s->clip)) s->clip = (struct rect){ 0, 0, 0, 0 };
}

static void fill(struct surface *s, int64_t x, int64_t y, int64_t w, int64_t h, uint32_t color) {
    struct rect r;
    if (!cut(s->clip, x, y, w, h, &r)) return;
    for (int j = 0; j < r.h; j++) {
        block_points(row(s, r.y + j) + r.x, color, (size_t)r.w);
    }
    touch(s, r);
}
void gfx_fill(struct surface *s, struct rect r, uint32_t color) { fill(s, r.x, r.y, r.w, r.h, color); }

static uint32_t mix(uint32_t under, uint32_t over, unsigned alpha) {
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        uint32_t u = under >> shift & 0xff, o = over >> shift & 0xff;
        out |= (u * (255 - alpha) + o * alpha + 127) / 255 << shift;
    }
    return out;
}
void gfx_blend(struct surface *s, struct rect box, uint32_t color, unsigned alpha) {
    struct rect r;
    if (!alpha || !cut(s->clip, box.x, box.y, box.w, box.h, &r)) return;
    if (alpha > 255) alpha = 255;
    for (int j = 0; j < r.h; j++) {
        uint32_t *p = row(s, r.y + j) + r.x;
        for (int i = 0; i < r.w; i++) p[i] = mix(p[i], color, alpha);
    }
    touch(s, r);
}

static bool inside(const struct surface *s, int64_t x, int64_t y) {
    return x >= s->clip.x && y >= s->clip.y && x < (int64_t)s->clip.x + s->clip.w && y < (int64_t)s->clip.y + s->clip.h;
}
static int64_t limit(int v) { return v < -LINE_LIMIT ? -LINE_LIMIT : v > LINE_LIMIT ? LINE_LIMIT : v; }
/* a / b rounded to the nearest whole number, halves upwards; b > 0 */
static int64_t nearest(int64_t a, int64_t b) {
    int64_t n = 2 * a + b, d = 2 * b, q = n / d;
    return n % d < 0 ? q - 1 : q;
}
/* Walks only the visible part of the longer axis, so a huge line costs no more than a short one
 * and lands on the same pixels it would without clipping. */
void gfx_line(struct surface *s, int ax, int ay, int bx, int by, uint32_t color) {
    int64_t x0 = limit(ax), y0 = limit(ay), x1 = limit(bx), y1 = limit(by);
    int64_t dx = x1 - x0, dy = y1 - y0;
    bool steep = hi(dy, -dy) > hi(dx, -dx);
    if (steep ? dy < 0 : dx < 0) {          /* walk forwards */
        int64_t t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dx = -dx;
        dy = -dy;
    }
    struct rect c = s->clip, seen = { 0, 0, 0, 0 };
    if (c.w <= 0 || c.h <= 0) return;
    int64_t from = steep ? hi(y0, c.y) : hi(x0, c.x);
    int64_t to = steep ? lo(y1, (int64_t)c.y + c.h - 1) : lo(x1, (int64_t)c.x + c.w - 1);
    for (int64_t v = from; v <= to; v++) {
        int64_t x = steep ? x0 + nearest((v - y0) * dx, dy) : v;
        int64_t y = steep ? v : dx ? y0 + nearest((v - x0) * dy, dx) : y0;
        if (!inside(s, x, y)) continue;
        row(s, (int)y)[x] = color;
        struct rect dot = { (int)x, (int)y, 1, 1 };
        seen = seen.w ? join(seen, dot) : dot;
    }
    touch(s, seen);
}

/* How much of a corner pixel the curve covers, 0..255, from 16 sample points. */
static unsigned corner(int i, int j, int radius) {
    int n = 0, r = 8 * radius;
    for (int k = 0; k < 16; k++) {
        int dx = r - (8 * i + 1 + 2 * (k & 3)), dy = r - (8 * j + 1 + 2 * (k >> 2));
        n += dx * dx + dy * dy <= r * r;
    }
    return (unsigned)n * 255 / 16;
}
void gfx_round(struct surface *s, struct rect b, int radius, uint32_t color) {
    if (b.w <= 0 || b.h <= 0) return;
    int r = (int)lo(hi(radius, 0), lo(ROUND_MAX, lo(b.w, b.h) / 2));
    int64_t x = b.x, y = b.y, w = b.w, h = b.h;
    fill(s, x + r, y, w - 2 * r, r, color);
    fill(s, x, y + r, w, h - 2 * r, color);
    fill(s, x + r, y + h - r, w - 2 * r, r, color);
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            unsigned alpha = corner(i, j, r);
            for (int side = 0; alpha && side < 4; side++) {
                int64_t px = side & 1 ? x + w - 1 - i : x + i, py = side & 2 ? y + h - 1 - j : y + j;
                if (inside(s, px, py)) gfx_blend(s, (struct rect){ (int)px, (int)py, 1, 1 }, color, alpha);
            }
        }
}

/* The two surfaces must not share pixels. */
void gfx_blit(struct surface *dst, int x, int y, const struct surface *src, struct rect from) {
    struct rect a, r;
    if (!cut((struct rect){ 0, 0, src->w, src->h }, from.x, from.y, from.w, from.h, &a)) return;
    int64_t left = (int64_t)x + a.x - from.x, top = (int64_t)y + a.y - from.y;
    if (!cut(dst->clip, left, top, a.w, a.h, &r)) return;
    int sx = (int)(a.x + (r.x - left)), sy = (int)(a.y + (r.y - top));
    for (int j = 0; j < r.h; j++) {
        block_copy(row(dst, r.y + j) + r.x, row(src, sy + j) + sx, (size_t)r.w * 4);
    }
    touch(dst, r);
}

/* ---- text ---- */
static void glyph(struct surface *s, int64_t x, int64_t y, char c, uint32_t color, int scale) {
    int index = (unsigned char)c - FONT_FIRST;
    struct rect r;
    if (index < 0 || index >= FONT_COUNT) index = '?' - FONT_FIRST;
    if (!cut(s->clip, x, y, (int64_t)FONT_W * scale, (int64_t)FONT_H * scale, &r)) return;
    for (int j = 0; j < r.h; j++) {
        unsigned bits = font_glyphs[index][(r.y + j - y) / scale];
        uint32_t *p = row(s, r.y + j) + r.x;
        if (scale == 1) {                   /* nearly all text: only the points up to the last one */
            for (bits = bits << (r.x - x) & 0xff00u >> r.w & 0xffu; bits; bits = bits << 1 & 0xffu, p++) if (bits & 0x80u) *p = color;
            continue;
        }
        for (int i = 0; bits && i < r.w; i++)
            if (bits & 0x80u >> (r.x + i - x) / scale) p[i] = color;
    }
    touch(s, r);
}
static int sane_scale(int scale) { return scale < 1 ? 1 : scale > 8 ? 8 : scale; }
void gfx_glyph(struct surface *s, int x, int y, char c, uint32_t color, int scale) {
    glyph(s, x, y, c, color, sane_scale(scale));
}
void gfx_text(struct surface *s, int x, int y, const char *text, uint32_t color, int scale) {
    scale = sane_scale(scale);
    int64_t right = (int64_t)s->clip.x + s->clip.w;
    for (int64_t at = x; *text && at < right; text++, at += FONT_W * scale) glyph(s, at, y, *text, color, scale);
}
