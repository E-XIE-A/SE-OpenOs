/* Windows, the pointer, notifications, settings and programs from the disk: kernel side.
 * What programs see is in syscall.h; how a program uses it is in user/app.h. */
#ifndef SE_OPENOS_APP_H
#define SE_OPENOS_APP_H
#include "handle.h"
#include "screen.h"

/* ---- app_load.c: a private copy of a program file ---- */
#define APP_PROGRAM_MAX (1024u * 1024u)
struct app_image { uint8_t *data; size_t size; };       /* data NULL = nothing to free */
int app_image_read(const char *path, struct app_image *out);    /* 0 or an error; checks only the size */
void app_image_free(struct app_image *image);
const char *app_base_name(const char *path);

/* proc.c */
bool app_owns_window(uint64_t pid);         /* app_window.c, for tests */
bool app_builtin(const char *name, struct app_image *out);      /* for tests: read-only, never to be freed */
uint64_t app_process_pid(const struct process *p);
uint64_t app_process_started(const struct process *p);          /* in ticks */
const char *app_process_name(const struct process *p);
bool app_process_is(const struct process *p, const char *name); /* the built-in program of that name, not a file */

/* ---- app_window.c: the windows ----
 * Everything about windows belongs to the app lock, which sleeps. It is handed over in the order
 * of asking, so a program that never stops drawing cannot keep the screen thread out. */
void app_lock(void);
void app_unlock(void);
struct window {
    bool used, hidden;
    struct process *owner;                  /* NULL: the kernel console */
    int x, y, w, h;                         /* place of the frame, size of the picture inside it */
    struct surface s;                       /* the picture, in kernel memory */
    struct dirty changes;
    uint64_t pa;
    size_t pages;
    uint32_t flags;
    char title[APP_TITLE_MAX], note[32];    /* note: at the right of the title */
    struct app_event queue[32];             /* interrupts masked */
    unsigned buttons;                       /* as last told */
    unsigned first, count, waiting;         /* waiting: 1 << type of events that are kept outside the queue */
    int want_w, want_h;
    unsigned wants;                         /* APP_WANTS_ bits: only a phone looks at them */
    bool keyboard, put_away;                /* on a phone: the keyboard is shown under this window; the user has put it away */
    bool closing, refused;                  /* it has taken a close request; and it has gone on without closing */
    uint64_t asked;                         /* when the last close request was made */
};
#define APP_FRAME_W(win) ((win)->w + 2)
#define APP_FRAME_H(win) ((win)->h + TITLE_H + 2)
extern struct window app_windows[APP_WINDOWS];                  /* number 0 is the console */
extern int app_order[APP_WINDOWS], app_open_count;              /* back to front */
int app_focused(void);                                          /* window number, -1 = none */
const char *app_name_of(int id);                                /* of its program, or "console": a program cannot choose it */
struct rect app_inside(const struct window *w);                 /* where its picture is on the screen */
/* What the user can do with a window: phone_touch.c uses these too. */
void app_raise(int id);
void app_hide(int id);
void app_ask_to_close(int id);              /* a program decides itself; one that has not answered the last time is stopped */
void app_go_home(void);                     /* on a phone: the launcher to the front. It is started when it is not there */
int app_home(void);                         /* the window of the launcher, or -1 */
void app_show_keyboard(int id, bool on);    /* on a phone: under this window */
void app_tell(int id, int x, int y, unsigned buttons);          /* the pointer, at a place on the screen */
void app_tell_gone(int id);                 /* the pointer is not in this window any more */
void app_wheel(int id, int steps, int points);
int64_t app_syscall(struct process *p, uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2);
void app_process_exit(struct process *p, int status);           /* takes its windows away */
void app_console_window(uint32_t *px);                          /* the picture has the size of the main panel's inside */
void app_look_changed(void);                                    /* tells every window */
/* Input, from the screen thread or a test, holding the lock. */
bool app_key(struct keys *k, unsigned code, unsigned value);    /* false: it is for the console */
void app_pointer_event(int x, int y, unsigned buttons, int wheel);
const char *app_take_wanted(void);                              /* a program the user asked for with a key, or NULL */
void app_take_points(uint32_t *to, const uint32_t *from, int at, int n, int *first, int *last);     /* also for the tests */
extern size_t app_pages;                                        /* in all program windows together */
extern bool app_allowed;                                        /* false: no screen, so no windows */

/* ---- app_screen.c: putting it all on the screen ---- */
void app_damage(struct rect r);                                 /* this part of the screen must be drawn again */
void app_damage_window(const struct window *w);
void app_screen_init(struct surface *front, struct surface *desk, uint32_t *scene);
void app_present(void);                                         /* draw what has changed */
/* Copies r, a part of the screen, to the device, with the pointer. The first pixel of "from" is at x, y. */
void app_show(const struct surface *from, int x, int y, struct rect r);
extern uint64_t app_copied;                 /* pixels copied to the device since the start */
void app_draw_toast(struct surface *s, int place);
void app_draw_tabs(struct surface *desk);                       /* the list of windows in the status bar */
#define APP_TAB_NAME (-2)
int app_tab_at(int x);                                          /* window number, APP_TAB_NAME for the name of the system, or -1 */
int app_tool_at(const struct window *w, int x, int y);          /* the buttons in a title: 0 none, 1 minimise, 2 close */
extern bool app_tabs_changed;
extern uint32_t app_cursor;                 /* term.c: colour of the console's cursor */
extern int app_hot;                                             /* title button under the pointer: window * 4 + tool */
struct rect app_toast_rect(int place);
/* Pixels of one row as they appear, pointer included. For tests. */
void app_compose_row(uint32_t *out, const uint32_t *scene, int x, int y, int w);

/* ---- app_pointer.c: virtio tablets and mice ---- */
struct app_pointer { bool present; int x, y; unsigned buttons; bool hidden; };     /* hidden: a finger needs no arrow */
extern struct app_pointer app_pointer;
struct app_pointer_state { int x, y, wheel, rest_x, rest_y; unsigned buttons; int32_t max[2]; bool steps; };      /* steps: a mouse was the last to move it */
void app_pointer_feed(struct app_pointer_state *s, unsigned type, unsigned code, uint32_t value, unsigned speed);
void app_pointer_init(void);
void app_pointer_poll(void);
bool app_pointer_pressed(void);             /* has a button gone down? For the panic screen: it touches nothing else */

/* ---- app_note.c: notifications and settings ---- */
#define APP_NOTES 32
#define APP_TOASTS 3
int app_note(const struct process *from, const char *text);     /* 0, or E_AGAIN when a program sends too many; NULL = the system */
void app_note_about(const char *before, const char *name, const char *after);      /* from the system */
struct app_toast { uint64_t until; struct app_note note; };     /* until 0 = none */
extern struct app_toast app_toasts[APP_TOASTS];                 /* the newest first */
extern bool app_toasts_changed;
void app_toast_tick(void);
void app_toast_drop(int place);
int64_t app_notes_read(struct process *p, uint64_t from, uint64_t out);
extern struct app_look app_look;
extern bool app_look_new;                   /* the desktop must be drawn in the new colours */
bool app_look_parse(const char *text, size_t n, struct app_look *out);  /* unknown lines are skipped, bad values change nothing */
void app_look_load(void);                                       /* from /etc/settings, at start */
int app_look_set(const struct app_look *to);
int64_t app_look_call(struct process *p, uint64_t in, uint64_t out);
uint32_t app_clock_seconds(void);                               /* seconds since 1970, UTC or... */
extern bool app_clock_local;                                    /* ...the time of the place */
size_t app_clock_text(char out[16], uint32_t seconds, uint32_t clock);     /* hours and minutes */

void selftest_app(void);
#endif
