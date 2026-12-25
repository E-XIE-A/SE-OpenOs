/* Every colour and measurement of the screen. tests/screen_qemu.py reads this file too. */
#ifndef SE_OPENOS_THEME_H
#define SE_OPENOS_THEME_H

/* Near-black greys with a trace of blue, one copper accent. Red is kept for failure. */
#define C_DESK    0x090b0du
#define C_PANEL   0x101316u
#define C_EDGE    0x22272cu
#define C_BRIGHT  0xe3e6e8u
#define C_TEXT    0xaeb5bbu
#define C_DIM     0x78818au
#define C_ACCENT  0xd4925cu
#define C_ALERT   0xe2675du

#define GAP       24                        /* around and between panels */
#define PAD       16                        /* inside panels */
#define BAR_H     40
#define TITLE_H   36
#define MAIN_X    GAP
#define MAIN_Y    (BAR_H + GAP)
#define MAIN_W    904
#define MAIN_H    712
#define TERM_X    (MAIN_X + PAD)
#define TERM_Y    (MAIN_Y + TITLE_H + 14)
#define SIDE_X    (MAIN_X + MAIN_W + GAP)
#define SIDE_W    304
#define SIDE_COLS 34
#define MEM_Y     MAIN_Y
#define MEM_H     212
#define GRAPH_H   72
#define LIST_Y    (MEM_Y + MEM_H + GAP)
#define LIST_H    (MAIN_H - MEM_H - GAP)
#define LIST_ROW  20

/* A phone (a screen that is higher than wide): a status bar, one window, the keyboard when it is wanted, and
 * a bar with four buttons. */
#define PHONE_STATUS 32
#define PHONE_BAR    52
#define PHONE_ROW    46                     /* one row of the keyboard */
#define PHONE_KEYS   (5 * PHONE_ROW + 4)
#define C_KEY        0x20262bu              /* keys with a character, other keys, and a key under the finger */
#define C_KEY_DARK   0x13171au
#define C_KEY_DOWN   0x4a545cu
#define PHONE_TOAST  90                     /* a message: up to three lines */
#define C_EDGE_DIM   0x3b434au              /* a button that does nothing now */
#define PHONE_CORNER 56                     /* nothing to tap or read at the top right: the app around the emulator may have a button there */
#endif
