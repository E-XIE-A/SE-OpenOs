/* Drawing into a block of 32-bit pixels. No kernel dependencies, so tests can run it on a PC. */
#ifndef SE_OPENOS_GFX_H
#define SE_OPENOS_GFX_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FONT_W 8
#define FONT_H 16
#define FONT_FIRST 32
#define FONT_COUNT 95
extern const uint8_t font_glyphs[FONT_COUNT][FONT_H];   /* one byte per row, bit 7 on the left */

struct rect { int x, y, w, h; };            /* empty when w or h is not positive */

/* What has changed since the last gfx_present. Covers at least every changed pixel. */
#define DIRTY_MAX 12
struct dirty { int n; struct rect r[DIRTY_MAX]; };

/* All drawing is limited to clip, which gfx_clip keeps inside the surface.
 * Any coordinates are safe, including ones that would overflow an int. */
struct surface { uint32_t *px; int w, h, stride; struct rect clip; struct dirty *dirty; };

void gfx_surface(struct surface *s, uint32_t *px, int w, int h, int stride, struct dirty *dirty);
void gfx_clip(struct surface *s, struct rect r);
void gfx_fill(struct surface *s, struct rect r, uint32_t color);
void gfx_blend(struct surface *s, struct rect r, uint32_t color, unsigned alpha);   /* alpha 0..255 */
/* Both ends are drawn. Coordinates beyond +-LINE_LIMIT are moved to that limit. */
#define LINE_LIMIT (1 << 28)
void gfx_line(struct surface *s, int x0, int y0, int x1, int y1, uint32_t color);
#define ROUND_MAX 32
void gfx_round(struct surface *s, struct rect r, int radius, uint32_t color);       /* smooth corners */
void gfx_blit(struct surface *dst, int x, int y, const struct surface *src, struct rect from);
void gfx_glyph(struct surface *s, int x, int y, char c, uint32_t color, int scale);
void gfx_text(struct surface *s, int x, int y, const char *text, uint32_t color, int scale);
void dirty_add(struct dirty *d, struct rect r);
/* Copy the changed parts of back to the same place on front, then forget them. */
void gfx_present(struct surface *front, struct surface *back);
#endif
