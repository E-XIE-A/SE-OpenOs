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
int phone_button_at(int x, int y);          /* -1: none */
extern int phone_pressed;                   /* the button under the finger, or -1 */
void phone_screen_init(struct surface *desk);
void phone_draw(void);                      /* into the picture of the desk, and only what has changed */
void phone_show(struct rect r);             /* this part of the screen, from the pictures to the device */
#endif
