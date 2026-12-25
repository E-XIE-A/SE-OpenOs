/* The screen, the text terminal on it, and the keyboard. */
#ifndef SE_OPENOS_SCREEN_H
#define SE_OPENOS_SCREEN_H
#include "gfx.h"
#include "kernel.h"

/* The size is chosen when the system starts: "screen=375x667" on the kernel's command line, else this one.
 * Everything is measured in points. A point is zoom x zoom pixels on the device, so a sharp little
 * screen shows the same picture as a big one. A screen that is higher than wide belongs to a phone. */
#define SCREEN_MAX_W 1280
#define SCREEN_MAX_H 1200
#define PHONE_MAX_W 640
#define PHONE_MAX_H SCREEN_MAX_H
extern int screen_w, screen_h, screen_zoom;
#define SCREEN_W screen_w
#define SCREEN_H screen_h
#define SCREEN_UPRIGHT (screen_h > screen_w)
/* Takes "screen=WIDTHxHEIGHT" from the front of the command line and returns the rest of it.
 * A size that makes no sense is reported and changes nothing. */
const char *screen_option(const char *args);
const char *clock_option(const char *args);      /* the same for "clock=local", which may come after it: app_note.c */
/* Part of one row, in points, to its place on the device. */
void screen_row(const struct surface *device, const uint32_t *row, int x, int y, int w);

/* fwcfg.c: QEMU's firmware configuration device, used to switch on ramfb */
/* False when there is no screen. With fb_pa 0 it only looks for one. */
bool ramfb_start(uint64_t fb_pa, unsigned w, unsigned h);

/* term.c: a grid of characters with history. Printing only stores characters; drawing happens later. */
enum ink { INK_TEXT, INK_BRIGHT, INK_DIM, INK_ACCENT, INK_ALERT, INK_COUNT };
#define INK_CURSOR 0x80u
struct cell { uint8_t ch, ink; };
struct term {
    struct cell *cells;                     /* lines * cols, used as a ring */
    bool *wrapped;                          /* per line: continues the line above */
    int cols, rows, lines;                  /* rows are visible, lines are kept */
    uint64_t line;                          /* number of the line being written, from 0 */
    int col, back;                          /* back: lines scrolled up from the end */
    uint8_t ink;
    volatile uint32_t version;              /* changes whenever the picture would */
};
#define TERM_COLS   109
#define TERM_ROWS   36
#define TERM_LINES  512
#define TERM_LINE_H 18
#define TERM_CELLS  (TERM_COLS * TERM_ROWS) /* on the screen, at most */
void term_init(struct term *t, struct cell *cells, bool *wrapped, int cols, int rows, int lines);
void term_putc(struct term *t, char c);
void term_scroll(struct term *t, int lines);                    /* positive looks back */
void term_set_rows(struct term *t, int rows);                   /* the end stays in sight */
void term_row(struct term *t, int row, struct cell *out);       /* one visible row, coloured */
/* Draw rows that differ from shown (TERM_ROWS * TERM_COLS cells), or everything
 * and no cursor when shown is NULL. */
void term_draw(struct term *t, struct surface *s, int x, int y, struct cell *shown);
/* The console on a phone: as many letters in a line as fit, with a little room around them. */
#define PHONE_TEXT 4
#define PHONE_COLS ((SCREEN_W - 6) / FONT_W < TERM_COLS ? (SCREEN_W - 6) / FONT_W : TERM_COLS)
struct term *console_term(void);
void console_ink(enum ink ink);             /* colour for what is printed next */
void screen_putc(char c);                   /* called by lib.c for every character printed */

/* kbd.c: virtio keyboard */
enum { KEY_NONE = 0, KEY_PAGE_UP = 0x100, KEY_PAGE_DOWN };
struct keys { bool shift[2], ctrl[2], caps; };
int key_event(struct keys *k, unsigned code, unsigned value);   /* a character, a KEY_ value or KEY_NONE */
#define KBD_QUEUE 64u           /* all that QEMU offers: what does not fit while the PC is busy is lost */
struct kbd_event { uint16_t type, code; uint32_t value; };
struct kbd_used { uint16_t flags; volatile uint16_t idx; struct { volatile uint32_t id, len; } ring[KBD_QUEUE]; };
/* Next finished buffer: its number, -1 when there is none, -2 when the device broke the rules. */
int kbd_take(const struct kbd_used *used, uint16_t *seen, uint64_t *posted);
bool kbd_init(void);
void kbd_poll(void);                        /* passes typed characters to input_push */
void kbd_key(struct keys *k, unsigned code, unsigned value);    /* one event of a keyboard, real or on the screen */
bool kbd_code_of(char c, unsigned *code, bool *shift);          /* the key that has this character */
bool kbd_pressed(void);                     /* has any key gone down? For the panic screen. */
void input_push(char c);
int input_pop(void);                        /* -1 when nothing is waiting */

/* desktop.c */
void screen_init(bool home);                /* home: a phone starts with its home screen, else with the console */
bool screen_active(void);
void screen_panic(void);                    /* show the end of the console, wait for a key */
extern uint64_t panic_from;                 /* the line of the console with the start of the report, 0 = none */
const struct surface *screen_front(void);

void selftest_gfx(void (*check)(bool ok, const char *name));
#endif
