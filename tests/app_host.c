/* A window for one program from kernel/user on Linux, with memory checks. Linked with tool_host.c, which has the
 * files. Used by tests/test_app_programs.py; tests/tool_build.py builds it.
 *
 * SCRIPT is a file with one command in each line. The next one happens when the program waits for an event:
 *   tap X Y           a finger, or the left button: down, up, gone        press X Y / drag X Y / release X Y   its parts
 *   scroll POINTS     positive: the finger moves down                     key NUMBER [MODS]    type TEXT
 *   text 0|1          the phone shows or hides its keyboard               focus 0|1            close
 *   wait TICKS        time passes, but the clock on the wall stands still later SECONDS        only that clock goes on
 *   shell TEXT        a pipe has this to read (\n is a new line)
 *   random SEED N     N random taps, keys, scrolls and sizes              note TEXT            a message arrives
 *   picture FILE      saves what the window shows (PPM)                   colour X Y RRGGBB    fails if the pixel there is another
 * Without TOUCH=1 the program is on a wide desktop. After every command the program is made to draw everything
 * again: nothing may look different then, or it forgot to draw something that had changed.
 * Standard error gets a line for each thing that the program asks for, and DREW: how many pixels it showed. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/gfx.h"
#include "../kernel/syscall.h"
#include "../kernel/theme.h"
#undef NAME_MAX
#define NAME_MAX 16
#define PHONE_W 375
#define PHONE_H (667 - PHONE_STATUS - PHONE_BAR)

static uint32_t *shown, *before;
static int w, h;
static struct app_event queue[64];
static int first, count;
static int64_t now = 1234, wall = 1798232700;   /* a Friday, 21:05 */
static FILE *script;
static bool touch, opened, nudged, checking, wants_text, over, focused = true;
static long drew;
static char piped[4096];
static int piped_n;
static struct app_note notes[40];
static int notes_n;
static struct app_look look = { 0, APP_CLOCK_24, 3, 0xd4925c, 0 };
static uint32_t dice;
static int rounds;

static void bad(const char *why) { fflush(stdout); fprintf(stderr, "HOST: %s\n", why); abort(); }
static uint32_t roll(uint32_t below) { dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5; return dice % below; }
static void put(struct app_event e) {
    e.window = 1;
    if (count == 64) return;                /* the kernel drops them too */
    if (getenv("TRACE")) fprintf(stderr, "  event %u: %d %d key %u mods %u buttons %u at %ld\n", e.type, e.x, e.y, e.key, e.mods, e.buttons, (long)now);
    queue[(first + count++) % 64] = e;
}
static void size(int to_w, int to_h) {      /* as in the kernel: the pixels that fit stay */
    uint32_t *next = calloc((size_t)to_w * (size_t)to_h, 4);
    for (int y = 0; y < h && y < to_h; y++) for (int x = 0; x < w && x < to_w; x++) next[y * to_w + x] = shown[y * w + x];
    free(shown); free(before);
    shown = next;
    before = calloc((size_t)to_w * (size_t)to_h, 4);
    w = to_w; h = to_h;
}
static void keyboard(bool on) {
    size(PHONE_W, PHONE_H - (on ? PHONE_KEYS : 0));
    put((struct app_event){ .type = APP_RESIZE, .x = w, .y = h });
}
static void pointer(int x, int y, unsigned buttons) { put((struct app_event){ .type = APP_POINTER, .x = x, .y = y, .buttons = buttons }); }
static void tap(int x, int y) { pointer(x, y, 1); pointer(x, y, 0); if (touch) pointer(-1, -1, 0); }
static void scroll(int points) {
    if (touch) pointer(w / 2, h / 2, 0);
    put((struct app_event){ .type = APP_WHEEL, .x = touch ? points : 0, .y = points / 50 });
    if (touch) pointer(-1, -1, 0);
}
static void key(uint32_t k, uint32_t mods) { put((struct app_event){ .type = APP_KEY, .key = k, .mods = mods }); }
static void something(void) {
    static const uint32_t odd[] = { APP_KEY_UP, APP_KEY_DOWN, APP_KEY_LEFT, APP_KEY_RIGHT, APP_KEY_HOME, APP_KEY_END, APP_KEY_PAGE_UP, APP_KEY_PAGE_DOWN, APP_KEY_DELETE, 27, '\t', '\n', '\b' };
    switch (roll(12)) {
    case 0: scroll((int)roll(300) - 150); break;
    case 1: key(odd[roll(sizeof odd / sizeof *odd)], roll(6) ? 0 : APP_SHIFT); break;
    case 2: key(32 + roll(95), 0); break;
    case 3: key('a' + roll(26), roll(3) ? 0 : APP_CTRL); break;
    case 4: if (touch && roll(2)) keyboard(roll(2)); else if (focused) now += roll(200); break;      /* behind the others a program may let its clock stand still */
    case 5: focused = roll(4) > 0; put((struct app_event){ .type = APP_FOCUS, .x = focused }); break;
    case 6: if (roll(2)) { snprintf(piped, sizeof piped, "%s%0*u\nsh> ", roll(2) ? "a line\n\ta tab and more than fits into one row of the window, so it goes on\n" : "", (int)roll(300) + 1, roll(1000)); piped_n = (int)strlen(piped); } break;
    default: tap((int)roll((uint32_t)w), (int)roll((uint32_t)h));
    }
}
static void picture(const char *name) {
    FILE *f = fopen(name, "wb");
    if (!f) bad("cannot write the picture");
    fprintf(f, "P6 %d %d 255\n", w, h);
    for (int i = 0; i < w * h; i++) { fputc(shown[i] >> 16 & 255, f); fputc(shown[i] >> 8 & 255, f); fputc(shown[i] & 255, f); }
    fclose(f);
}
static void note(const char *text) {
    struct app_note *to = &notes[notes_n % 40];
    *to = (struct app_note){ .number = (uint64_t)++notes_n, .ticks = (uint64_t)now };
    snprintf(to->from, sizeof to->from, "system");
    snprintf(to->text, sizeof to->text, "%.90s", text);
}
static void from_shell(const char *s) {
    for (piped_n = 0; *s && piped_n < (int)sizeof piped; s++) if (s[0] == '\\' && s[1] == 'n') { piped[piped_n++] = '\n'; s++; } else piped[piped_n++] = *s;
}
/* The next command. False: there are no more. */
static bool command(void) {
    char line[600];
    int x, y, k, mods = 0;
    unsigned c;
    if (rounds) { rounds--; something(); return true; }
    if (!script || !fgets(line, sizeof line, script)) return false;
    line[strcspn(line, "\n")] = '\0';
    fprintf(stderr, "- %s\n", line);
    if (sscanf(line, "tap %d %d", &x, &y) == 2) tap(x, y);
    else if (sscanf(line, "press %d %d", &x, &y) == 2 || sscanf(line, "drag %d %d", &x, &y) == 2) pointer(x, y, 1);
    else if (sscanf(line, "release %d %d", &x, &y) == 2) { pointer(x, y, 0); if (touch) pointer(-1, -1, 0); }
    else if (sscanf(line, "scroll %d", &x) == 1) scroll(x);
    else if (sscanf(line, "key %i %i", &k, &mods) >= 1) key((uint32_t)k, (uint32_t)mods);
    else if (sscanf(line, "text %d", &x) == 1) keyboard(x);
    else if (sscanf(line, "size %d %d", &x, &y) == 2) put((struct app_event){ .type = APP_RESIZE, .x = x, .y = y });
    else if (sscanf(line, "focus %d", &x) == 1) put((struct app_event){ .type = APP_FOCUS, .x = x });
    else if (sscanf(line, "wait %d", &x) == 1) now += x;
    else if (sscanf(line, "later %d", &x) == 1) { wall += x; now += 100 * x; }
    else if (sscanf(line, "random %u %d", &c, &x) == 2) { dice = c * 2654435761u | 1; rounds = x; }
    else if (sscanf(line, "colour %d %d %x", &x, &y, &c) == 3) {
        if (x < 0 || y < 0 || x >= w || y >= h) bad("that pixel is outside");
        if (shown[y * w + x] != c) { fprintf(stderr, "HOST: the pixel at %d,%d is %06x, not %06x\n", x, y, shown[y * w + x], c); exit(97); }
    }
    else if (!strncmp(line, "type ", 5)) for (const char *s = line + 5; *s; s++) key((uint32_t)*s, 0);
    else if (!strncmp(line, "picture ", 8)) picture(line + 8);
    else if (!strncmp(line, "note ", 5)) note(line + 5);
    else if (!strncmp(line, "shell ", 6)) from_shell(line + 6);
    else if (!strcmp(line, "close")) put((struct app_event){ .type = APP_CLOSE });
    else bad("a command that does not exist");
    return true;
}

/* The program has nothing left to do. */
static void settled(void) {
    if (!checking) {
        fprintf(stderr, "DREW %ld\n", drew);
        memcpy(before, shown, (size_t)w * (size_t)h * 4);
        checking = true;
        put((struct app_event){ .type = APP_LOOK });
        return;
    }
    for (int i = 0; i < w * h; i++) if (before[i] != shown[i]) {
        fprintf(stderr, "HOST: STALE at %d,%d: it showed %06x, and %06x after drawing everything\n", i % w, i / w, before[i], shown[i]);
        if (getenv("STALE")) { picture(getenv("STALE")); memcpy(shown, before, (size_t)w * (size_t)h * 4); char name[200]; snprintf(name, sizeof name, "%s.was", getenv("STALE")); picture(name); }
        abort();
    }
    checking = false;
    drew = 0;
}
static int64_t event(struct app_event *out, uint64_t ticks, int64_t handle) {
    if (!opened) return E_BADH;
    for (;;) {
        if (count) { *out = queue[first]; first = (first + 1) % 64; count--; return 1; }
        if (handle >= 0 && piped_n && !checking) { *out = (struct app_event){ .type = APP_INPUT }; return 1; }
        if (!ticks) return 0;
        if (!nudged && !checking) { nudged = true; return 0; }         /* as if its time were up: it may have to show the time */
        nudged = false;
        settled();
        if (checking) continue;             /* it draws everything once more now */
        if (over) { fprintf(stderr, "END of the script\n"); exit(96); }
        int64_t was = now;
        if (!command()) { over = true; put((struct app_event){ .type = APP_CLOSE }); }
        if (!count && (handle < 0 || !piped_n) && now - was >= (int64_t)(ticks > 1u << 30 ? 1u << 30 : ticks)) return 0;
    }
}
static int64_t draw(const struct app_pixels *p) {
    if (p->w < 0 || p->h < 0 || p->stride < 1) return E_INVAL;
    const uint32_t *px = (const uint32_t *)(uintptr_t)p->pixels;
    for (int y = p->y < 0 ? 0 : p->y; y < p->y + p->h && y < h; y++) for (int x = p->x < 0 ? 0 : p->x; x < p->x + p->w && x < w; x++) {
        shown[y * w + x] = px[y * p->stride + x] & 0xffffff;
        drew++;
    }
    return 0;
}
static int64_t processes(uint64_t i, struct proc_entry *e) {
    static const char *const names[] = { "launcher", "monitor", "terminal", "sh", "spin" };
    if (i == 4) return E_NOENT;             /* an empty place in the table */
    if (i > 5) return E_INVAL;
    int n = i < 4 ? (int)i : 4;
    *e = (struct proc_entry){ .pid = i == 1 ? 7 : i == 2 ? 8 : 3 * i + 1, .pages = 20 + 9 * i, .cpu_us = (uint64_t)now * (n == 4 ? 6200 : 100 * (uint64_t)n) };
    snprintf(e->name, sizeof e->name, "%s", names[n]);
    return 0;
}

bool host_pipes_may_stay = true;
int64_t host_pipe_read(char *to, size_t n) {
    if (n > (size_t)piped_n) n = (size_t)piped_n;
    memcpy(to, piped, n);
    memmove(piped, piped + n, (size_t)piped_n - n);
    piped_n -= (int)n;
    return (int64_t)n;
}
int64_t host_pipe_write(const char *from, size_t n) {
    fprintf(stderr, "PIPE ");
    for (size_t i = 0; i < n; i++) if (from[i] == '\n') fprintf(stderr, "\\n"); else fputc(from[i], stderr);
    fprintf(stderr, "\n");
    return (int64_t)n;
}
int64_t host_ticks(void) { return now; }
int64_t host_time(void) { return wall; }
int64_t host_more(uint64_t nr, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    (void)d;
    void *p = (void *)(uintptr_t)a, *q = (void *)(uintptr_t)b;
    switch (nr) {
    case SYS_APP_OPEN: {
        const struct app_window *want = p;
        if (opened) bad("a second window");
        if (want->w < APP_MIN_W || want->h < APP_MIN_H || want->w > APP_MAX_W || want->h > APP_MAX_H) return E_INVAL;
        opened = true;
        touch = getenv("TOUCH") != NULL;
        if (!script && getenv("SCRIPT") && !(script = fopen(getenv("SCRIPT"), "r"))) bad("no script");
        if (touch) keyboard(false); else size(want->w, want->h);
        put((struct app_event){ .type = APP_FOCUS, .x = 1 });
        return 1;
    }
    case SYS_APP_LOOK:
        look.touch = touch = getenv("TOUCH") != NULL;
        if (a) { look.accent = ((struct app_look *)p)->accent; look.clock = ((struct app_look *)p)->clock; look.speed = ((struct app_look *)p)->speed; fprintf(stderr, "LOOK %u %u\n", look.accent, look.clock); }
        if (b) *(struct app_look *)q = look;
        return 0;
    case SYS_APP_EVENT: return event(p, b, (int64_t)c);
    case SYS_APP_NOTIFY: fprintf(stderr, "NOTIFY %s\n", (const char *)p); return 0;
    case SYS_APP_NOTES: {
        const struct app_note *best = NULL;
        for (int i = 0; i < 40; i++) if (notes[i].number && notes[i].number >= a && (!best || notes[i].number < best->number)) best = &notes[i];
        if (best) *(struct app_note *)q = *best;
        return best ? (int64_t)best->number + 1 : 0;
    }
    case SYS_APP_STOP: fprintf(stderr, "STOP %lu %lu\n", (unsigned long)a, (unsigned long)b); return b ? 1 : 0;
    case SYS_PROCS: return processes(a, q);
    }
    if (a != 1 || !opened) return E_BADH;
    switch (nr) {
    case SYS_APP_DRAW: return draw(q);
    case SYS_APP_SIZE: if (!touch) size((int)b, (int)c); return 0;       /* a phone's window keeps its size */
    case SYS_APP_TITLE: fprintf(stderr, "TITLE %s\n", (const char *)q); return 0;
    case SYS_APP_CLOSE: opened = false; return 0;
    case SYS_APP_WANTS:
        fprintf(stderr, "WANTS %lu\n", (unsigned long)b);
        if (touch && wants_text != ((b & APP_WANTS_TEXT) != 0)) { wants_text = !wants_text; keyboard(wants_text); }
        return 0;
    }
    bad("system call not supported here");
    return 0;
}
