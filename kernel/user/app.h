/* Library for programs with a window. A program is a loop that draws its whole window again for
 * every event; a button is drawn and asked in the same call:
 *
 *     struct app a;
 *     if (!app_open(&a, "hello", 320, 120, 0)) return 1;
 *     while (app_next(&a, APP_FOREVER) && !a.closing) {
 *         app_text(&a, 16, 16, "Hello.", C_TEXT);
 *         if (app_button(&a, 16, 56, 0, "Close", APP_PLAIN)) break;
 *     }
 *     app_shut(&a);
 *
 * The keyboard always works: Tab and Shift+Tab move between the parts, Enter or Space presses. */
#ifndef OPENOS_APP_H
#define OPENOS_APP_H
#include "openos.h"
#include "../gfx.h"
#include "../theme.h"

#define C_RAISED  0x171b1fu                 /* buttons and fields */
#define C_LINE    0x3b434au                 /* their edges under the pointer */
#define APP_ROW   28                        /* height of buttons and fields */
#define APP_LINE  18                        /* height of a line of text */
#define APP_FOREVER (~0UL)

/* ---- system calls ---- */
static inline int64_t sys_app_open(const struct app_window *w) { return syscall(SYS_APP_OPEN, (uintptr_t)w, 0); }
static inline int64_t sys_app_draw(int64_t win, const struct app_pixels *p) { return syscall(SYS_APP_DRAW, (uint64_t)win, (uintptr_t)p); }
static inline int64_t sys_app_size(int64_t win, int w, int h) { return syscall4(SYS_APP_SIZE, (uint64_t)win, (uint64_t)w, (uint64_t)h, 0); }
static inline int64_t sys_app_title(int64_t win, const char *t) { return syscall(SYS_APP_TITLE, (uint64_t)win, (uintptr_t)t); }
static inline int64_t sys_app_close(int64_t win) { return syscall(SYS_APP_CLOSE, (uint64_t)win, 0); }
static inline int64_t sys_app_event(struct app_event *e, uint64_t ticks, int64_t h) { return syscall4(SYS_APP_EVENT, (uintptr_t)e, ticks, (uint64_t)h, 0); }
static inline int64_t sys_app_notify(const char *text) { return syscall(SYS_APP_NOTIFY, (uintptr_t)text, 0); }
static inline int64_t sys_app_notes(uint64_t from, struct app_note *n) { return syscall(SYS_APP_NOTES, from, (uintptr_t)n); }
static inline int64_t sys_app_look(const struct app_look *to, struct app_look *now) { return syscall(SYS_APP_LOOK, (uintptr_t)to, (uintptr_t)now); }
static inline int64_t sys_app_wants(int64_t win, unsigned what) { return syscall(SYS_APP_WANTS, (uint64_t)win, what); }      /* APP_WANTS_ bits */
static inline int64_t sys_app_stop(int64_t pid, uint64_t below) { return syscall(SYS_APP_STOP, (uint64_t)pid, below); }

/* ---- the window ---- */
struct app {
    int64_t window, input;                  /* input: a pipe to watch as well, or -1 */
    int w, h;
    struct surface s;                       /* draw here with gfx.h, in window coordinates */
    struct app_event e;                     /* what happened; APP_NONE: nothing, just draw. Set it to APP_NONE when used up. */
    struct app_look look;                   /* look.colour is the accent */
    bool closing;                           /* the user wants to close the window; clear it to refuse */
    bool active;                            /* this window has the keyboard */
    bool keep_tab;                          /* the program wants the Tab key itself */
    int mx, my;                             /* the pointer; -1, -1 when it is elsewhere */
    bool held, pressed, released;           /* its left button: now, and in this event */
    int focus, parts;                       /* part with the keyboard, and parts drawn so far */
    int64_t pages;
    int pushed, parts_before;
    bool again, first;
};
bool app_open(struct app *a, const char *title, int w, int h, unsigned flags);      /* prints a message when it fails */
/* Shows what was drawn, waits for the next event, and clears the picture. False: the window is lost. */
bool app_next(struct app *a, uint64_t ticks);
void app_shut(struct app *a);
void app_redraw(struct app *a);             /* something changed after it was drawn: draw once more now */
void app_focus_here(struct app *a);         /* the next part drawn gets the keyboard */
bool app_key_is(struct app *a, uint32_t key, uint32_t mods);    /* true once, for a key that no part has used */

/* ---- parts ---- */
enum app_kind { APP_PLAIN, APP_MAIN, APP_DANGER, APP_OFF };
int app_text(struct app *a, int x, int y, const char *s, uint32_t color);           /* where it ended */
int app_text_fit(struct app *a, int x, int y, int cols, const char *s, uint32_t color);     /* ends in ".." when too long */
bool app_button(struct app *a, int x, int y, int w, const char *label, enum app_kind kind); /* w 0 = as wide as needed */
int app_button_width(const char *label);
struct app_field { char text[PATH_MAX]; int n, caret, from; bool enter; };
void app_field_set(struct app_field *f, const char *text);
bool app_field(struct app *a, int x, int y, int w, struct app_field *f, const char *hint);  /* true when the text changed; f->enter: Enter was pressed */
struct app_list { int selected, top; };
typedef void app_row(struct app *a, int index, struct rect r, uint32_t ink);
/* A list with a selection. Returns the row that was opened with Enter or a second click, or -1. */
int app_list(struct app *a, struct rect r, struct app_list *l, int count, app_row *row);
void app_line(struct app *a, int y);        /* a thin line across the window */
void app_box(struct app *a, struct rect r, uint32_t edge, uint32_t fill);

/* ---- starting other programs ---- */
int64_t app_start(const char *program, const char *arg);        /* pid or error; app_next collects it when it ends */
int64_t app_start_file(const char *path);   /* the same for a program file: one from /bin gets a terminal */
int app_read_text(const char *path, char *text, int size);      /* the first size - 1 bytes; how many there were */

/* ---- text and files ---- */
struct app_str { char s[160]; int n; };
void app_add(struct app_str *t, const char *s);
void app_add_number(struct app_str *t, uint64_t v, int width, char pad);
void app_add_size(struct app_str *t, uint64_t bytes);
void *memset(void *to, int value, size_t n);
void *memcpy(void *to, const void *from, size_t n);
int app_length(const char *s);
void app_copy(char *to, const char *from, int size);
const char *app_reason(int64_t error);
int64_t app_read_file(const char *path, char *buf, size_t size);    /* its length; E_LIMIT when it does not fit */
/* Writes a new file next to the old one and then puts it in its place in one step, so there is
 * always a complete file: the old one until everything is stored, then the new one. */
int64_t app_save_file(const char *path, const char *data, size_t n);
#endif
