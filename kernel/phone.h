/* The phone: what is different on a screen that is higher than wide (SCREEN_UPRIGHT). One window fills
 * the space between a status bar and a bar with four buttons, without a frame. The keyboard is drawn
 * by the kernel, above that bar; the window that uses it is lower by as much. A program can only change
 * the picture of its own window, and that is never shown anywhere but in the space. */
#ifndef SE_OPENOS_PHONE_H
#define SE_OPENOS_PHONE_H
#include "app.h"
#include "theme.h"

/* ---- phone_screen.c: the bars, messages, the list of open windows ---- */
enum phone_button { PHONE_CLOSE, PHONE_HOME, PHONE_LIST, PHONE_KEYBOARD, PHONE_BUTTONS };
static inline int phone_space(bool keyboard) { return SCREEN_H - PHONE_STATUS - PHONE_BAR - (keyboard ? PHONE_KEYS : 0); }
static inline int phone_rows(int height) {   /* lines of the console in so many points */
    int rows = (height - 2 * PHONE_TEXT) / TERM_LINE_H, most = TERM_CELLS / PHONE_COLS;
    return rows < most ? rows : most;
}
int phone_front(void);                      /* the window that can be seen, or -1 */
int phone_button_at(int x, int y);          /* -1: none */
extern int phone_pressed;                   /* the button under the finger, or -1 */
void phone_screen_init(struct surface *desk);
void phone_draw(void);                      /* into the picture of the desk, and only what has changed */
void phone_show(struct rect r);             /* this part of the screen, from the pictures to the device */

/* ---- phone_keys.c: the keyboard. A key is its row * PHONE_KEY_MOST + its place in the row; times are in ticks ---- */
#define PHONE_PAGES 3                       /* letters, digits, signs */
#define PHONE_KEY_ROWS 5
#define PHONE_KEY_MOST 12
#define PHONE_DOUBLE 40u                    /* two taps on Shift within this time lock it */
#define PHONE_REPEAT_FIRST 45u
#define PHONE_REPEAT_NEXT 6u
#define PHONE_LIT 10u                       /* a key looks pressed for at least this long */
struct rect phone_key_cell(int page, int key);
int phone_key_at(int page, int x, int y);   /* -1: not on the keyboard */
char phone_key_kind(int page, int key);     /* a printable character, or less than 32 */
void phone_keys_touch(int x, int y);        /* the finger is here now */
void phone_keys_lift(int x, int y);         /* it was lifted here: this key counts, wherever the finger went down */
void phone_keys_forget(void);
void phone_keys_tick(void);
void phone_keys_draw(struct surface *desk, bool all);

/* ---- phone_list.c: the open windows ---- */
bool phone_list_shown(void);
void phone_list_show(bool on);
int phone_list_ids(int out[APP_WINDOWS]);   /* how many windows it has, and which */
struct rect phone_list_card(int i);
void phone_list_scroll(int points);
void phone_list_press(int x, int y);
void phone_list_tap(int x, int y);
void phone_list_tick(void);
bool phone_list_draw(struct surface *desk, bool all);

/* ---- phone_touch.c: the finger ---- */
void phone_pointer(int x, int y, bool press, int wheel);
void phone_touch_forget(void);              /* another window is in front */
void phone_touch_tick(void);
#endif
