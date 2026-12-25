# Windows and programs with a screen (Alpha 3.0)

## Using it

`Run-Desktop.bat`, or `python3 tests/run_kernel_qemu.py --screen`. The console is window 1; every open window is listed, with its number, in the status bar.

| Keys | Do |
| --- | --- |
| Alt+Space, F1, or a click on "SE OpenOS" in the status bar | Open or close the launcher |
| Alt+Tab, F2 | Next window; with Shift, the previous one |
| Alt+1 to Alt+9 | The window with that number |
| Alt+M, F3 | Minimise |
| Alt+W, F4 | Close; the program may ask about unsaved work |
| Alt+Shift+W | Stop the program at once; it cannot refuse |
| Alt+N, F5 | Message history |
| Alt+arrows | Move; with Shift, resize |

The function keys are there for hosts that keep Alt+Tab for themselves. Inside a program, Tab moves between the parts and Enter or Space presses. Closing the console window only hides it.

Programs: `terminal`, `files`, `editor`, `monitor`, `settings`, `notices` and `launcher`. The launcher also lists the programs on the disk: those in `/apps` have a window of their own, and the commands in `/bin` open in a terminal, which types their path at its first prompt. It does not type a file name that means more than a name to the shell.

## Programs from the disk

`run /path/program`, `spawn` with a path that starts with `/`, the launcher and the file manager all start a program from the disk. The file is copied into kernel memory while the storage lock is held. The kernel checks who made it ([permissions and signing](PERMISSIONS-AND-SIGNING.md)), `elf_parse` checks its structure, and only then it is mapped. Later changes to the file have no effect. The limit is 1 MiB. A program that starts files needs the right to read them.

A name without `/` always means a built-in program.

## Writing a program

```c
#include "app.h"
int main(const char *arg, uint64_t leftovers) {
    struct app a;
    if (!app_open(&a, "hello", 320, 120, 0)) return 1;
    while (app_next(&a, APP_FOREVER) && !a.closing) {
        app_text(&a, 16, 16, "Hello.", C_TEXT);
        if (app_button(&a, 16, 56, 0, "Close", APP_PLAIN)) break;
    }
    app_shut(&a);
    return 0;
}
```

The program draws its whole window for every event. `user/app.h` has text, buttons, text fields, lists and safe file saving; `gfx.h` has the shapes. Add the name to `APPS` in the Makefile and to `programs.S` to build it in, or to `DISK_APPS` to put it on a disk, as `user/app_clock.c` does. Either way it needs a line in `perm_programs.h`.

## System calls

All of them need the permission `screen`, and `app_notes` also needs `inspect`. The exception is `app_stop`.

| Call | Does |
| --- | --- |
| `app_open(info)` | A new window; returns its number, which means nothing in another process |
| `app_draw(window, pixels)` | Copies a rectangle from the program's own picture. Anything outside the window is cut off |
| `app_size`, `app_title`, `app_close` | Change or close one of the program's windows |
| `app_event(event, ticks, handle)` | Waits for an event of any own window, for a time, or for a pipe to have data |
| `app_notify(text)`, `app_notes(number, note)` | Show a message; read the history |
| `app_look(new, current)` | Accent colour, clock format and pointer speed |
| `app_wants(window, bits)` | On a phone: this window takes text, or every step of the finger |
| `app_stop(pid, below)` | `below` 1: stop what a child started (the terminal's Ctrl+C). `below` 0: stop any program; needs the permission `system`, which the monitor has |

## On a phone

When the screen is higher than wide (`screen=375x667`), `app_look.touch` is 1 and everything is made for fingers. The same programs run, with these differences:

- One window at a time fills the space between the status bar and the bar with the buttons. There is no frame and no title. `app_open` and `app_size` still check the size they are given, but the window always gets the whole space. **Its first event is `APP_RESIZE` with the real size**, before anything is shown; another one comes whenever the space changes, for example when the keyboard opens. A program that answers `APP_RESIZE` with `app_size` as usual (`applib.c` does) needs nothing else.
- A **tap** arrives when the finger goes up: `APP_POINTER` with the left button, then without it at the same place, then with x and y -1, because the finger is gone. There is no pointer that hovers.
- A finger that moves up or down **scrolls**: one `APP_POINTER` without a button says where it is, then `APP_WHEEL` comes with the movement in points in `x` (positive: the finger went down, so the text goes down). `y` has the usual steps, one for every 50 points, and is often 0. Use `x` and keep the rest for a list that follows the finger. At the end x and y are -1 again.
- `app_wants(window, bits)` says what the window takes from now on. `APP_WANTS_TEXT`: the keyboard opens. Call it again without the bit when no text is wanted any more. Asking again and again does no harm: if the user has put the keyboard away, it comes back only after another tap in the window. `APP_WANTS_DRAGS`: no scrolling; the window gets the finger as a pointer with the left button held, step by step, as a game or a drawing needs it.
- The keys of the keyboard on the screen arrive like those of a real one.
- The `launcher` is the home screen. It is always there and is never asked to close, so it must not end after it has started a program.
- The user may see 320 to 430 points in width, and less than 250 in height while the keyboard is open. The top right corner (56 x 56 points of the screen) may be covered by a button of the app that runs the emulator.

## Limits and rules

- 16 windows in all, 4 for each process; pictures up to 1240 x 700. The pictures of one process may use 4 MiB and all together 32 MiB. This is on top of the 4 MiB process limit and is not shown in the process list.
- Pixels are copied, never shared, so a program cannot see kernel memory, the screen or another window.
- 32 keys and pointer events wait for each window; more are dropped. Close, resize, focus and settings changes are kept apart and never lost.
- A program's first window takes the keyboard only within 10 seconds of its start. Any other window opens behind the one in use, unless the program already has the keyboard.
- A program that has not looked at its events for 2 seconds is stopped when the user closes its window a second time.
- 3 messages in a row, then one every 2 seconds. The sender's name comes from the kernel.
- The lock on the windows is handed over in the order of asking, so a program that draws without a pause cannot stop the screen.

## How the screen is drawn

`desktop.c` draws the status bar and side panels, `app_screen.c` puts windows and messages over them in a second picture, and copies only what changed to the one the device shows. The pointer is mixed in during that copy, so each pixel is written once, with its final value. The panic screen uses none of this: it draws straight to the device's picture from the stored console text.

## Settings

`/etc/settings` holds `accent=` (copper, moss, steel, heather, straw), `clock=` (uptime, 24, 12) and `pointer=` (1 to 5, for a mouse). Unknown lines are skipped and bad values are ignored. The time of day is UTC, from QEMU's clock.

## Not done

No copy and paste, no undo in the editor, no selection of text, and files over 256 KiB cannot be edited. Terminal lines do not reflow when the window gets narrower. A signed program may carry the name of a built-in one, and the status bar then shows that name.
