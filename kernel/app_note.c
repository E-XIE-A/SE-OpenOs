/* Short messages on the screen with a history, the user's settings, and the clock. */
#include "app.h"
#include "file.h"
#include "fs.h"
#include "theme.h"

/* ---- messages ---- */
#define SHOWN      (5u * TICK_HZ)
#define BURST      3                        /* messages in a row from one process... */
#define ONE_MORE   (2u * TICK_HZ)           /* ...then one for every two seconds */
static struct app_note notes[APP_NOTES];
static uint64_t next_number = 1;
struct app_toast app_toasts[APP_TOASTS];
static struct { uint64_t pid, since; unsigned sent; } senders[MAX_PROCS];

static bool may_send(uint64_t pid) {        /* interrupts masked */
    int slot = 0;
    for (int i = 0; i < MAX_PROCS; i++) {
        if (senders[i].pid == pid) { slot = i; break; }
        if (senders[i].since < senders[slot].since) slot = i;           /* else forget the one that was quiet longest */
    }
    uint64_t now = ticks();
    if (senders[slot].pid != pid) { senders[slot].pid = pid; senders[slot].sent = 0; senders[slot].since = now; }
    uint64_t earned = (now - senders[slot].since) / ONE_MORE;
    if (earned) {
        senders[slot].sent = senders[slot].sent > earned ? senders[slot].sent - (unsigned)earned : 0;
        senders[slot].since += earned * ONE_MORE;
    }
    if (senders[slot].sent >= BURST) return false;
    senders[slot].sent++;
    return true;
}
static struct rect toast_area(void) {
    struct rect top = app_toast_rect(APP_TOASTS - 1), low = app_toast_rect(0);
    if (SCREEN_UPRIGHT) return (struct rect){ low.x, low.y, low.w, PHONE_TOAST };       /* one that has gone may have been higher */
    return (struct rect){ low.x, top.y, low.w, low.y + low.h - top.y };
}
int app_note(const struct process *from, const char *text) {
    struct app_note n = {0};
    const char *name = from ? app_process_name(from) : "system";
    for (int i = 0; i < NAME_MAX - 1 && name[i]; i++) n.from[i] = name[i];
    for (int i = 0; i < APP_NOTE_MAX - 1 && text[i]; i++) n.text[i] = text[i] >= 32 && text[i] < 127 ? text[i] : '.';
    uint64_t flags = irq_save();
    bool ok = !from || may_send(app_process_pid(from));
    if (ok) {
        n.number = next_number++;
        n.ticks = ticks();
        notes[n.number % APP_NOTES] = n;
    }
    irq_restore(flags);
    if (!ok) return E_AGAIN;
    flags = irq_save();
    for (int i = APP_TOASTS - 1; i > 0; i--) app_toasts[i] = app_toasts[i - 1];
    app_toasts[0] = (struct app_toast){ n.ticks + SHOWN, n };
    app_toasts_changed = true;
    irq_restore(flags);
    return 0;
}
void app_note_about(const char *before, const char *name, const char *after) {
    char text[APP_NOTE_MAX];
    const char *const part[] = { before, name, after };
    int n = 0;
    for (int i = 0; i < 3; i++) for (const char *s = part[i]; *s && n < APP_NOTE_MAX - 1; s++) text[n++] = *s;
    text[n] = '\0';
    app_note(NULL, text);
}
bool app_toasts_changed;
void app_toast_drop(int place) {
    uint64_t flags = irq_save();
    for (int i = place; i < APP_TOASTS - 1; i++) app_toasts[i] = app_toasts[i + 1];
    app_toasts[APP_TOASTS - 1].until = 0;
    app_toasts_changed = true;
    irq_restore(flags);
}
void app_toast_tick(void) {
    for (int i = APP_TOASTS - 1; i >= 0; i--) if (app_toasts[i].until && ticks() >= app_toasts[i].until) app_toast_drop(i);
    if (!app_toasts_changed) return;
    app_toasts_changed = false;
    app_damage(toast_area());
}
int64_t app_notes_read(struct process *p, uint64_t from, uint64_t out) {
    uint64_t flags = irq_save(), oldest = next_number > APP_NOTES ? next_number - APP_NOTES : 1;
    if (from < oldest) from = oldest;
    struct app_note n = {0};
    bool any = from < next_number;
    if (any) n = notes[from % APP_NOTES];
    irq_restore(flags);
    if (!any) return 0;
    return uvm_copy_out(process_root(p), out, &n, sizeof n) ? (int64_t)from + 1 : E_FAULT;
}

/* ---- settings ---- */
static const uint32_t accents[APP_ACCENTS] = { C_ACCENT, 0x9db07au, 0x7fa6c2u, 0xb796b8u, 0xc9b36eu };
static const char *const accent_names[APP_ACCENTS] = { "copper", "moss", "steel", "heather", "straw" };
static const char *const clock_names[APP_CLOCKS] = { "uptime", "24", "12" };
struct app_look app_look = { 0, APP_CLOCK_UPTIME, 3, C_ACCENT, 0 };

static bool word_is(const char *s, size_t n, const char *word) {
    size_t i = 0;
    while (i < n && word[i] && s[i] == word[i]) i++;
    return i == n && !word[i];
}
static void choose(const char *s, size_t n, const char *const *names, uint32_t count, uint32_t *out) {
    for (uint32_t i = 0; i < count; i++) if (word_is(s, n, names[i])) *out = i;
}
/* Lines of name=value, at most one screen of them. The file may hold anything at all. */
bool app_look_parse(const char *text, size_t n, struct app_look *out) {
    bool any = false;
    for (size_t at = 0; at < n;) {
        size_t end = at, equals = n;
        for (; end < n && text[end] != '\n'; end++) if (text[end] == '=' && equals == n) equals = end;
        if (equals < end) {
            const char *name = text + at, *value = text + equals + 1;
            size_t name_n = equals - at, value_n = end - equals - 1;
            any = true;
            if (word_is(name, name_n, "accent")) choose(value, value_n, accent_names, APP_ACCENTS, &out->accent);
            else if (word_is(name, name_n, "clock")) choose(value, value_n, clock_names, APP_CLOCKS, &out->clock);
            else if (word_is(name, name_n, "pointer") && value_n == 1 && *value >= '1' && *value < '1' + APP_SPEEDS) out->speed = (uint32_t)(*value - '0');
        }
        at = end + 1;
    }
    out->colour = accents[out->accent];
    return any;
}
int app_look_set(const struct app_look *to) {
    if (to->accent >= APP_ACCENTS || to->clock >= APP_CLOCKS || to->speed < 1 || to->speed > APP_SPEEDS) return E_INVAL;
    app_look = (struct app_look){ to->accent, to->clock, to->speed, accents[to->accent], SCREEN_UPRIGHT };
    app_look_new = true;
    return 0;
}
bool app_look_new;
void app_look_load(void) {
    char text[512];
    app_look.touch = SCREEN_UPRIGHT;
    if (SCREEN_UPRIGHT) app_look.clock = APP_CLOCK_24;      /* a phone shows the time, unless the settings say otherwise */
    void *f;
    app_look.touch = SCREEN_UPRIGHT;        /* also if nothing was ever saved */
    if (file_open("/etc/settings", OPEN_READ, &f)) return;
    int64_t n = file_ops.read(f, text, sizeof text);
    file_ops.release(f);
    struct app_look look = app_look;
    if (n > 0 && app_look_parse(text, (size_t)n, &look)) app_look_set(&look);
}
int64_t app_look_call(struct process *p, uint64_t in, uint64_t out) {
    struct app_look look;
    if (in) {
        if (!uvm_copy_in(process_root(p), &look, in, sizeof look)) return E_FAULT;
        app_lock();
        int rc = app_look_set(&look);
        if (!rc) app_look_changed();
        app_unlock();
        if (rc) return rc;
    }
    look = app_look;
    return !out || uvm_copy_out(process_root(p), out, &look, sizeof look) ? 0 : E_FAULT;
}

/* ---- the clock of the QEMU board (PL031) ----
 * UTC, unless whoever starts the board has set it to the time of the place and says so: "clock=local". */
bool app_clock_local;
const char *clock_option(const char *args) {
    const char *s = args;
    for (const char *n = "clock=local"; *n; n++, s++) if (*s != *n) return args;
    if (*s && *s != ' ') return args;
    app_clock_local = true;
    while (*s == ' ') s++;
    return s;
}
uint32_t app_clock_seconds(void) { return mmio32(RTC_BASE); }
static size_t two(char *out, uint32_t v, char pad) { out[0] = v < 10 ? pad : (char)('0' + v / 10 % 10); out[1] = (char)('0' + v % 10); return 2; }
size_t app_clock_text(char out[16], uint32_t seconds, uint32_t clock) {
    uint32_t minute = seconds / 60 % 60, hour = seconds / 3600 % 24;
    size_t n = two(out, clock == APP_CLOCK_12 ? (hour + 11) % 12 + 1 : hour, clock == APP_CLOCK_12 ? ' ' : '0');
    out[n++] = ':';
    n += two(out + n, minute, '0');
    if (clock == APP_CLOCK_12) { out[n++] = ' '; out[n++] = hour < 12 ? 'a' : 'p'; out[n++] = 'm'; }
    out[n] = '\0';
    return n;
}
