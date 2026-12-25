/* The windows: who owns them, which is in front, and where keys and the pointer go.
 * A program never sees kernel memory or another window: it hands over copies of its pixels, and
 * a window number means nothing in a process that does not own the window. */
#include "block.h"
#include "app.h"
#include "perm.h"
#include "phone.h"

struct window app_windows[APP_WINDOWS];
int app_order[APP_WINDOWS], app_open_count;
size_t app_pages;
bool app_allowed;
#define APP_PAGE_LIMIT     2048u            /* 32 MiB for all windows together... */
#define APP_PROCESS_PAGES  PROC_PAGE_LIMIT  /* ...4 MiB for those of one program, not part of its own 4 MiB */
#define NOT_ANSWERING      (2u * TICK_HZ)   /* after this long, asking again to close ends the program */

/* ---- the lock ---- */
static uint64_t next_ticket, serving;
void app_lock(void) {
    uint64_t flags = irq_save(), mine = next_ticket++;
    while (serving != mine) thread_block(&serving);     /* whoever has it always gives it back: see file.h */
    irq_restore(flags);
}
void app_unlock(void) {
    uint64_t flags = irq_save();
    serving++;
    thread_wake(&serving);
    irq_restore(flags);
}

/* ---- events ---- */
static const void *channel_of(const struct process *p) { return (const char *)p + 1; }
/* Close, resize, focus and settings changes are kept as one bit each, so they can never be lost.
 * Keys and buttons wait in a queue; when it is full, new ones are dropped. */
static void post_flag(struct window *w, enum app_event_type type) {
    if (!w->owner) return;
    uint64_t flags = irq_save();
    w->waiting |= 1u << type;
    thread_wake(channel_of(w->owner));
    irq_restore(flags);
}
static void post(struct window *w, struct app_event e) {
    const unsigned size = sizeof w->queue / sizeof *w->queue;
    if (!w->owner) return;
    uint64_t flags = irq_save();
    struct app_event *last = w->count ? &w->queue[(w->first + w->count - 1) % size] : NULL;
    e.window = (uint32_t)(w - app_windows);
    if (e.type == APP_POINTER) {            /* of moves only the newest counts; where a button changed always does */
        e.reserved = e.buttons != w->buttons;
        w->buttons = e.buttons;
    }
    if (last && e.type == APP_POINTER && last->type == APP_POINTER && !e.reserved && !last->reserved) *last = e;
    else if (w->count < size) w->queue[(w->first + w->count++) % size] = e;
    thread_wake(channel_of(w->owner));
    irq_restore(flags);
}
static bool take(const struct process *p, struct app_event *out) {     /* interrupts masked */
    const unsigned size = sizeof app_windows->queue / sizeof *app_windows->queue;
    for (int i = 1; i < APP_WINDOWS; i++) {
        struct window *w = &app_windows[i];
        if (!w->used || w->owner != p) continue;
        if (w->count) {                     /* first what the user did, so a close does not overtake typing */
            *out = w->queue[w->first];
            out->reserved = 0;
            w->first = (w->first + 1) % size;
            w->count--;
            return true;
        }
        for (uint32_t type = APP_CLOSE; type <= APP_LOOK; type++) {
            if (!(w->waiting >> type & 1)) continue;
            w->waiting &= ~(1u << type);
            if (type == APP_CLOSE) { w->closing = true; w->refused = false; }
            *out = (struct app_event){ .type = type, .window = (uint32_t)i };
            if (type == APP_RESIZE) { out->x = w->want_w; out->y = w->want_h; }
            if (type == APP_FOCUS) out->x = app_focused() == i;
            return true;
        }
    }
    return false;
}

/* ---- order and focus: the front window that is not hidden has the keyboard ----
 * Going backwards through the windows puts a visible one behind hidden ones, so the last in the list may be hidden. */
int app_focused(void) {
    for (int i = app_open_count - 1; i >= 0; i--) if (!app_windows[app_order[i]].hidden) return app_order[i];
    return -1;
}
static void focus_moved(int before) {
    int now = app_focused();
    if (now == before) return;
    if (SCREEN_UPRIGHT) phone_touch_forget();           /* the finger and half a key belong to the window that was there */
    if (before >= 0 && app_windows[before].used) { app_damage_window(&app_windows[before]); post_flag(&app_windows[before], APP_FOCUS); }
    if (now >= 0) { app_damage_window(&app_windows[now]); post_flag(&app_windows[now], APP_FOCUS); }
    app_tabs_changed = true;
}
static int place_of(int id) {
    for (int i = 0; i < app_open_count; i++) if (app_order[i] == id) return i;
    return -1;
}
static void move_in_order(int id, int to) {
    int at = place_of(id);
    for (; at < to; at++) app_order[at] = app_order[at + 1];
    for (; at > to; at--) app_order[at] = app_order[at - 1];
    app_order[to] = id;
}
void app_raise(int id) {
    int before = app_focused();
    app_windows[id].hidden = false;
    move_in_order(id, app_open_count - 1);
    app_damage_window(&app_windows[id]);
    focus_moved(before);
    if (SCREEN_UPRIGHT) phone_list_show(false);
    app_tabs_changed = true;
}
void app_hide(int id) {                      /* hidden windows are at the back, so the next one gets the keys */
    int before = app_focused();
    app_damage_window(&app_windows[id]);
    app_windows[id].hidden = true;
    move_in_order(id, 0);
    focus_moved(before);
    app_tabs_changed = true;
}
static void next_window(bool backwards) {
    if (app_open_count < 2) { if (app_open_count) app_raise(app_order[0]); return; }
    if (!backwards) { app_raise(app_order[0]); return; }
    int before = app_focused();
    if (before >= 0) { move_in_order(before, 0); app_damage_window(&app_windows[before]); }
    int now = app_order[app_open_count - 1];
    app_windows[now].hidden = false;
    app_damage_window(&app_windows[now]);
    focus_moved(before);
}

/* ---- opening and closing ---- */
static int holding = -1, dragging = -1, resizing = -1, inside = -1;     /* windows the pointer is busy with */
static int grab_x, grab_y;

static bool room_for(const struct process *p, size_t pages, size_t instead) {
    size_t mine = 0;
    int count = 0;
    for (int i = 1; i < APP_WINDOWS; i++) if (app_windows[i].used && app_windows[i].owner == p) { mine += app_windows[i].pages; count++; }
    return (instead || count < APP_PER_PROCESS) && mine - instead + pages <= APP_PROCESS_PAGES &&
           app_pages - instead + pages <= APP_PAGE_LIMIT && pmm_free_count() > pages + pmm_total() / 16;
}
static int larger(int a, int b) { return a > b ? a : b; }
static bool size_ok(int64_t w, int64_t h) {
    int most_w = APP_MAX_W, most_h = APP_MAX_H;
    if (SCREEN_UPRIGHT) { most_w = larger(most_w, SCREEN_W); most_h = larger(most_h, phone_space(false)); }     /* what APP_RESIZE offers is always good */
    return w >= APP_MIN_W && h >= APP_MIN_H && w <= most_w && h <= most_h;
}
static int new_picture(struct window *w, const struct process *p, int width, int height) {
    size_t pages = ((size_t)width * (size_t)height * 4 + PAGE_MASK) / PAGE_SIZE;
    if (!room_for(p, pages, w->pages)) return E_LIMIT;
    uint64_t pa = pmm_alloc_contig(pages);
    if (!pa) return E_NOMEM;
    app_pages += pages;
    if (w->pa) {
        for (size_t i = 0; i < w->pages; i++) pmm_free(w->pa + i * PAGE_SIZE);
        app_pages -= w->pages;
    }
    w->pa = pa;
    w->pages = pages;
    w->w = width;
    w->h = height;
    gfx_surface(&w->s, (uint32_t *)P2V(pa), width, height, width, &w->changes);
    gfx_fill(&w->s, w->s.clip, C_PANEL);
    w->changes.n = 0;
    return 0;
}
static int clamp(int v, int low, int high) { return v > high ? high : v < low ? low : v; }
static void set_title(char *to, const char *from) {
    int n = 0;
    for (; n < APP_TITLE_MAX - 1 && from[n]; n++) to[n] = from[n] >= 32 && from[n] < 127 ? from[n] : '?';
    to[n] = '\0';
}
struct rect app_inside(const struct window *w) {
    return SCREEN_UPRIGHT ? (struct rect){ 0, PHONE_STATUS, w->w, w->h } : (struct rect){ w->x + 1, w->y + TITLE_H + 1, w->w, w->h };
}
static void place(struct window *w, int slot) {
    if (SCREEN_UPRIGHT) { w->x = 0; w->y = PHONE_STATUS; return; }
    if (w->flags & APP_CENTRED) {
        w->x = (SCREEN_W - APP_FRAME_W(w)) / 2;
        w->y = BAR_H + (SCREEN_H - BAR_H - APP_FRAME_H(w)) * 2 / 5;
        return;
    }
    int step = (slot - 1) % 6;              /* a little lower and further right each time, where it fits */
    w->x = clamp(140 + step * 36, GAP, SCREEN_W - GAP - APP_FRAME_W(w));
    w->y = clamp(92 + step * TITLE_H, BAR_H + 1, SCREEN_H - GAP - APP_FRAME_H(w));
    if (w->x < 0) w->x = 0;
    if (w->y < BAR_H + 1) w->y = BAR_H + 1;
}
static void tell_size(struct window *w) {   /* the size it has, on a phone */
    uint64_t flags = irq_save();
    w->want_w = w->w;
    w->want_h = w->h;
    irq_restore(flags);
    post_flag(w, APP_RESIZE);
}
void app_show_keyboard(int id, bool on) {
    struct window *w = &app_windows[id];
    if (!SCREEN_UPRIGHT || w->keyboard == on) return;
    w->keyboard = on;
    w->h = w->s.h = phone_space(on);        /* the pixels stay: what was there is right until the program has drawn again */
    gfx_clip(&w->s, (struct rect){ 0, 0, w->w, w->h });
    app_damage_window(w);
    if (app_focused() == id) app_damage((struct rect){ 0, PHONE_STATUS + phone_space(true), SCREEN_W, PHONE_KEYS });
    app_tabs_changed = true;                /* the button for it looks different */
    if (id) tell_size(w); else term_set_rows(console_term(), phone_rows(w->h));
}
static void take_wants(int id, unsigned wants) {
    struct window *w = &app_windows[id];
    bool had = w->wants & APP_WANTS_TEXT, text = wants & APP_WANTS_TEXT;
    w->wants = wants;
    if (!had) w->put_away = false;          /* a new question, so the keyboard comes even if it was put away before */
    if (text && !w->put_away) app_show_keyboard(id, true);
    if (had && !text) app_show_keyboard(id, false);
}
static int64_t open_window(struct process *p, uint64_t in) {
    struct app_window want;
    if (!uvm_copy_in(process_root(p), &want, in, sizeof want)) return E_FAULT;
    if (!size_ok(want.w, want.h) || (want.flags & ~(APP_RESIZABLE | APP_CENTRED))) return E_INVAL;
    want.title[APP_TITLE_MAX - 1] = '\0';
    if (!app_allowed) return E_IO;
    app_lock();
    int id = 0, others = 0, before = app_focused();
    for (int i = APP_WINDOWS - 1; i > 0; i--) if (!app_windows[i].used) id = i; else others += app_windows[i].owner == p;
    int64_t rc = E_LIMIT;
    if (id) {
        struct window *w = &app_windows[id];
        *w = (struct window){ .owner = p, .flags = want.flags };
        /* On a phone every window has the size of the space, and its picture always has room for all of it. */
        rc = SCREEN_UPRIGHT ? new_picture(w, p, SCREEN_W, phone_space(false)) : new_picture(w, p, want.w, want.h);
        if (!rc) {
            set_title(w->title, want.title);
            place(w, id);
            /* Keys may only move to a new window when the user expects one: the program has just been
             * started, or already has the keyboard. Any other window waits behind the front one. */
            bool front = before < 0 || app_windows[before].owner == p || (!others && ticks() - app_process_started(p) < 10 * TICK_HZ);
            uint64_t flags = irq_save();
            w->used = true;
            irq_restore(flags);
            app_order[app_open_count++] = id;
            if (!front) move_in_order(id, place_of(before));       /* right behind it */
            else if (SCREEN_UPRIGHT) phone_list_show(false);
            post_flag(w, APP_FOCUS);
            if (SCREEN_UPRIGHT) tell_size(w);
            app_damage_window(w);
            focus_moved(before);
            app_tabs_changed = true;
            rc = id;
        }
    }
    app_unlock();
    return rc;
}
static void close_window(int id) {
    struct window *w = &app_windows[id];
    int before = app_focused(), at = place_of(id);
    app_damage_window(w);
    for (; at < app_open_count - 1; at++) app_order[at] = app_order[at + 1];
    app_open_count--;
    uint64_t flags = irq_save();
    w->used = false;
    irq_restore(flags);
    for (size_t i = 0; i < w->pages; i++)
        if (pmm_free(w->pa + i * PAGE_SIZE) != PMM_OK) panic("window picture freed twice");
    app_pages -= w->pages;
    if (holding == id) holding = -1;
    if (dragging == id) dragging = -1;
    if (resizing == id) resizing = -1;
    if (inside == id) inside = -1;
    if (app_hot / 4 == id) app_hot = 0;
    focus_moved(before);
    app_tabs_changed = true;
}
void app_process_exit(struct process *p, int status) {
    bool any = false;                       /* only p itself opens or closes its windows, so no lock is needed to look */
    for (int i = 1; i < APP_WINDOWS; i++) any = any || (app_windows[i].used && app_windows[i].owner == p);
    if (!any) return;
    app_lock();
    for (int i = 1; i < APP_WINDOWS; i++) if (app_windows[i].used && app_windows[i].owner == p) close_window(i);
    app_unlock();
    if (status == STATUS_FAULT)
        app_note_about("", app_process_name(p), " stopped because of a fault.");
}
void app_console_window(uint32_t *px) {
    struct window *w = &app_windows[0];
    *w = (struct window){ .used = true, .x = MAIN_X, .y = MAIN_Y, .w = MAIN_W - 2, .h = MAIN_H - TITLE_H - 2 };
    if (SCREEN_UPRIGHT) *w = (struct window){ .used = true, .y = PHONE_STATUS, .w = SCREEN_W, .h = phone_space(false) };
    gfx_surface(&w->s, px, w->w, w->h, w->w, &w->changes);
    gfx_fill(&w->s, w->s.clip, C_PANEL);
    set_title(w->title, "console");
    app_order[0] = 0;
    app_open_count = 1;
    app_tabs_changed = true;
}
void app_look_changed(void) {
    for (int i = 0; i < APP_WINDOWS; i++) if (app_windows[i].used) { post_flag(&app_windows[i], APP_LOOK); app_damage_window(&app_windows[i]); }
    app_tabs_changed = app_toasts_changed = true;           /* both show the colour too */
}

/* ---- pictures ---- */
/* How many points from the left are the same in both. The highest byte of a point means nothing. */
#define COLOURS 0x00ffffff00ffffffUL
static int same_points(const uint32_t *a, const uint32_t *b, int n) {
    int i = 0;
    if (!(((uintptr_t)a ^ (uintptr_t)b) & 7)) {
        if (n && (uintptr_t)a & 4 && !((a[0] ^ b[0]) & 0xffffff)) i = 1;
        for (; !((uintptr_t)(a + i) & 7) && i + 8 <= n; i += 8) {
            const block_eight *x = (const block_eight *)(const void *)(a + i), *y = (const block_eight *)(const void *)(b + i);
            if (((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3])) & COLOURS) break;
        }
    }
    while (i < n && !((a[i] ^ b[i]) & 0xffffff)) i++;
    return i;
}
/* Takes over n points of a row, place at..at+n. first..last grows to the span that is really different,
 * so that redrawing the same thing is cheap. */
void app_take_points(uint32_t *to, const uint32_t *from, int at, int n, int *first, int *last) {
    for (int i = 0, end; (i += same_points(to + i, from + i, n - i)) < n; i = end) {
        if (at + i < *first) *first = at + i;
        for (end = i; end < n && (to[end] ^ from[end]) & 0xffffff; end++) to[end] = from[end] & 0xffffff;
        if (at + end - 1 > *last) *last = at + end - 1;
    }
}
/* Copies n pixels from the process to one row of its window. False if they are not its memory. */
static bool copy_row(uint64_t root, uint32_t *to, uint64_t user, int n, int *first, int *last) {
    for (int done = 0; done < n;) {
        uint64_t pa;
        if (!uvm_lookup(root, user, false, &pa)) return false;
        int part = (int)((PAGE_SIZE - (user & PAGE_MASK)) / 4);
        if (part > n - done) part = n - done;
        app_take_points(to + done, (const uint32_t *)P2V(pa), done, part, first, last);
        done += part;
        user += (uint64_t)part * 4;
    }
    return true;
}
static int64_t draw(struct process *p, struct window *w, uint64_t in) {
    struct app_pixels a;
    if (!uvm_copy_in(process_root(p), &a, in, sizeof a)) return E_FAULT;
    if (a.w < 0 || a.h < 0 || a.stride < 1 || a.stride > 4 * APP_MAX_W || (a.pixels & 3) || a.pixels >> 36) return E_INVAL;
    int64_t x0 = a.x < 0 ? 0 : a.x, x1 = (int64_t)a.x + a.w, y0 = a.y < 0 ? 0 : a.y, y1 = (int64_t)a.y + a.h;
    if (x1 > w->w) x1 = w->w;
    if (y1 > w->h) y1 = w->h;
    if (x0 >= x1 || y0 >= y1) return 0;
    int64_t rc = 0;
    int first = w->w, last = -1, top = -1, bottom = -1;
    app_lock();
    for (int64_t y = y0; y < y1 && !rc; y++) {
        int was_first = first, was_last = last, row_first = w->w, row_last = -1;
        if (!copy_row(process_root(p), w->s.px + y * w->s.stride + x0, a.pixels + (uint64_t)(y * a.stride + x0) * 4, (int)(x1 - x0), &row_first, &row_last)) rc = E_FAULT;
        if (row_last < 0) continue;
        if (top < 0) top = (int)y;
        bottom = (int)y;
        first = was_first < row_first ? was_first : row_first;
        last = was_last > row_last ? was_last : row_last;
    }
    if (top >= 0) dirty_add(&w->changes, (struct rect){ (int)x0 + first, top, last - first + 1, bottom - top + 1 });
    app_unlock();
    return rc;
}
static void move_to(struct window *w, int x, int y) {   /* enough of the title always stays on the screen to get it back */
    if (SCREEN_UPRIGHT) return;             /* there is only one place */
    app_damage_window(w);
    w->x = clamp(x, 96 - APP_FRAME_W(w), SCREEN_W - 96);
    w->y = clamp(y, BAR_H + 1, SCREEN_H - TITLE_H);
    app_damage_window(w);
}
static int64_t resize(struct process *p, struct window *w, uint64_t width, uint64_t height) {
    if (width > INT32_MAX || height > INT32_MAX || !size_ok((int64_t)width, (int64_t)height)) return E_INVAL;
    if (SCREEN_UPRIGHT) return 0;           /* it has the size of the space already, and keeps it */
    app_lock();
    app_damage_window(w);
    int rc = new_picture(w, p, (int)width, (int)height);
    move_to(w, w->x, w->y);                 /* a narrower one could be off the screen altogether */
    app_unlock();
    return rc;
}

bool app_owns_window(uint64_t pid) {
    bool found = false;
    app_lock();
    for (int i = 1; i < APP_WINDOWS; i++) found = found || (app_windows[i].used && app_windows[i].owner && app_process_pid(app_windows[i].owner) == pid);
    app_unlock();
    return found;
}

/* ---- system calls ---- */
static int64_t event(struct process *p, uint64_t out, uint64_t limit, uint64_t h) {
    struct app_event e = { .type = APP_INPUT };
    struct handle *pipe = h == ~0UL ? NULL : handle_get(p, h);
    bool ready = false, any = pipe != NULL;
    if (h != ~0UL && (!pipe || !pipe_ready(pipe, &ready))) return E_BADH;
    for (int i = 1; i < APP_WINDOWS; i++) any = any || (app_windows[i].used && app_windows[i].owner == p);
    if (!any) return E_BADH;                /* nothing could ever happen */
    uint64_t pa;                            /* refuse a bad place before taking an event */
    if (!uvm_lookup(process_root(p), out, true, &pa) || !uvm_lookup(process_root(p), out + sizeof e - 1, true, &pa)) return E_FAULT;
    uint64_t start = ticks(), end = limit > UINT64_MAX - start ? UINT64_MAX : start + limit;
    uint64_t flags = irq_save();
    bool got = false;
    for (int i = 1; i < APP_WINDOWS; i++)   /* it is here again with a window that it was asked to close */
        if (app_windows[i].used && app_windows[i].owner == p && app_windows[i].closing) { app_windows[i].closing = false; app_windows[i].refused = true; }
    while (!process_killed()) {
        if ((got = take(p, &e))) break;
        if (pipe && pipe_ready(pipe, &ready) && (got = ready)) break;
        uint64_t now = ticks();
        if (now >= end) break;
        uint64_t wait = end - now;
        thread_block_for(channel_of(p), pipe && wait > 2 ? 2 : wait);  /* a pipe does not wake us, so look often */
    }
    irq_restore(flags);
    if (!got) return 0;
    return uvm_copy_out(process_root(p), out, &e, sizeof e) ? 1 : E_FAULT;
}
static struct window *own(const struct process *p, uint64_t id) {
    return id > 0 && id < APP_WINDOWS && app_windows[id].used && app_windows[id].owner == p ? &app_windows[id] : NULL;
}
int64_t app_syscall(struct process *p, uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    char text[APP_NOTE_MAX];
    int rc;
    switch (nr) {
    case SYS_APP_OPEN:  return open_window(p, a0);
    case SYS_APP_EVENT: return event(p, a0, a1, a2);
    case SYS_APP_LOOK:  return app_look_call(p, a0, a1);
    case SYS_APP_NOTES: return app_notes_read(p, a0, a1);
    case SYS_APP_NOTIFY:
        if ((rc = copy_user_string(text, a0, APP_NOTE_MAX))) return rc;
        return *text ? app_note(p, text) : E_INVAL;
    case SYS_APP_STOP:
        if (a1 == 1) return proc_interrupt_below(a0, app_process_pid(p));
        if (a1) return E_INVAL;
        if (!perm_check(PERM_SYSTEM)) return E_PERM;
        if (a0 == app_process_pid(p)) return E_INVAL;
        perm_audit(AUDIT_USE, process_tree(p), process_pid(p), "%s: asks to stop pid %lu", process_name(p), a0);
        return proc_kill(a0, 0);
    }
    struct window *w = own(p, a0);
    if (!w) return E_BADH;
    switch (nr) {
    case SYS_APP_DRAW:  return draw(p, w, a1);
    case SYS_APP_WANTS:
        if (a1 & ~(uint64_t)(APP_WANTS_TEXT | APP_WANTS_DRAGS)) return E_INVAL;
        app_lock();
        take_wants((int)a0, (unsigned)a1);
        app_unlock();
        return 0;
    case SYS_APP_SIZE:  return resize(p, w, a1, a2);
    case SYS_APP_TITLE:
        if ((rc = copy_user_string(text, a1, APP_TITLE_MAX))) return rc;
        app_lock();
        set_title(w->title, text);
        app_damage((struct rect){ w->x, w->y, APP_FRAME_W(w), TITLE_H + 1 });      /* the line under it reaches one row further */
        app_unlock();
        return 0;
    case SYS_APP_CLOSE:
        app_lock();
        close_window((int)a0);
        app_unlock();
        return 0;
    }
    return E_NOSYS;
}

/* ---- what the user can do with a window ---- */
void app_ask_to_close(int id) {
    struct window *w = &app_windows[id];
    if (SCREEN_UPRIGHT && id == app_home()) return;     /* there is nothing behind it */
    if (!w->owner) { app_hide(id); return; }
    if ((w->waiting >> APP_CLOSE & 1) && ticks() - w->asked > NOT_ANSWERING) {
        app_note_about("", app_process_name(w->owner), " did not answer and was stopped.");
        proc_kill(app_process_pid(w->owner), 0);
        return;
    }
    if (!(w->waiting >> APP_CLOSE & 1)) w->asked = ticks();
    w->closing = w->refused = false;
    post_flag(w, APP_CLOSE);
}
static void ask_for_size(struct window *w, int width, int height) {
    if (!w->owner || !(w->flags & APP_RESIZABLE) || SCREEN_UPRIGHT) return;
    width = clamp(width, APP_MIN_W * 2, APP_MAX_W);
    height = clamp(height, APP_MIN_H * 2, APP_MAX_H);
    if (!(w->waiting >> APP_RESIZE & 1) && width == w->w && height == w->h) return;
    uint64_t flags = irq_save();
    w->want_w = width;
    w->want_h = height;
    irq_restore(flags);
    post_flag(w, APP_RESIZE);
}

/* ---- keys ---- */
static const char *wanted;
const char *app_take_wanted(void) { const char *was = wanted; wanted = NULL; return was; }
static int window_of(const char *name) {    /* of the built-in program with this name */
    for (int i = 1; i < APP_WINDOWS; i++) if (app_windows[i].used && app_process_is(app_windows[i].owner, name)) return i;
    return -1;
}
static void toggle(const char *name) {      /* a second press closes it again */
    int id = window_of(name);
    if (id < 0) wanted = name;
    else if (app_focused() == id) app_ask_to_close(id);
    else app_raise(id);
}
int app_home(void) { return window_of("launcher"); }
void app_go_home(void) {
    int id = app_home();
    if (id < 0) wanted = "launcher"; else app_raise(id);
}
enum { K_BACKSPACE = 14, K_TAB = 15, K_W = 17, K_ENTER = 28, K_ENTER_2 = 96, K_CTRL = 29, K_CTRL_R = 97, K_SHIFT = 42, K_SHIFT_R = 54, K_N = 49, K_M = 50, K_ALT = 56, K_SPACE = 57, K_F1 = 59, K_ALT_R = 100, K_HOME = 102, K_UP = 103,
       K_PAGE_UP = 104, K_LEFT = 105, K_RIGHT = 106, K_END = 107, K_DOWN = 108, K_PAGE_DOWN = 109, K_DELETE = 111 };
static bool alt[2];
static bool shortcut(unsigned code, bool shift) {
    int top = app_focused();
    struct window *w = top >= 0 ? &app_windows[top] : NULL;
    if (code >= K_F1 && code < K_F1 + 5) {  /* for hosts that keep Alt for themselves */
        static const uint8_t same_as[] = { K_SPACE, K_TAB, K_M, K_W, K_N };
        code = same_as[code - K_F1];
    } else if (!alt[0] && !alt[1]) return false;
    switch (code) {
    case K_SPACE: toggle("launcher"); return true;
    case K_N:     toggle("notices"); return true;
    case K_TAB:   next_window(shift); return true;
    }
    if (code >= 2 && code <= 10) {          /* Alt+1 to Alt+9: the numbers in the status bar */
        int id = (int)code - 2;
        if (app_windows[id].used) app_raise(id);
        return true;
    }
    if (!w) return true;
    int dx = (code == K_RIGHT) - (code == K_LEFT), dy = (code == K_DOWN) - (code == K_UP);
    if (dx || dy) {
        if (!shift) move_to(w, w->x + dx * 32, w->y + dy * 32);
        else {                              /* on top of what is already asked for, so repeated keys add up */
            bool pending = w->waiting >> APP_RESIZE & 1;
            ask_for_size(w, (pending ? w->want_w : w->w) + dx * 32, (pending ? w->want_h : w->h) + dy * 32);
        }
    }
    if (code == K_M && SCREEN_UPRIGHT) app_go_home();
    else if (code == K_M) app_hide(top);
    if (code == K_W && !shift) app_ask_to_close(top);
    if (code == K_W && shift && w->owner) proc_kill(app_process_pid(w->owner), 0);     /* a program cannot refuse this */
    return true;
}
bool app_key(struct keys *k, unsigned code, unsigned value) {
    if (code == K_ALT) { alt[0] = value; return true; }
    if (code == K_ALT_R) { alt[1] = value; return true; }
    bool shift = k->shift[0] || k->shift[1], ctrl = k->ctrl[0] || k->ctrl[1];
    bool modifier = code == K_SHIFT || code == K_SHIFT_R || code == K_CTRL || code == K_CTRL_R;     /* also counted while Alt is down */
    if (app_open_count && value && !modifier && shortcut(code, shift)) return true;
    int top = app_focused();
    if (!top || !app_open_count) return false;          /* the console takes it from here */
    int key = key_event(k, code, value);    /* also keeps track of shift and control */
    switch (code) {
    case K_UP: key = APP_KEY_UP; break;
    case K_DOWN: key = APP_KEY_DOWN; break;
    case K_LEFT: key = APP_KEY_LEFT; break;
    case K_RIGHT: key = APP_KEY_RIGHT; break;
    case K_HOME: key = APP_KEY_HOME; break;
    case K_END: key = APP_KEY_END; break;
    case K_PAGE_UP: key = APP_KEY_PAGE_UP; break;
    case K_PAGE_DOWN: key = APP_KEY_PAGE_DOWN; break;
    case K_DELETE: key = APP_KEY_DELETE; break;
    }
    if (code == K_ENTER || code == K_ENTER_2) key = '\n';
    if (!value || key == KEY_NONE || top < 0) return true;
    /* Ctrl with a letter arrives as 1 to 26; Enter, Tab and backspace have keys of their own. */
    if (ctrl && key < 27 && code != K_BACKSPACE && code != K_TAB && code != K_ENTER && code != K_ENTER_2) key += 'a' - 1;
    post(&app_windows[top], (struct app_event){ .type = APP_KEY, .key = (uint32_t)key, .mods = (shift ? APP_SHIFT : 0) | (ctrl ? APP_CTRL : 0) });
    return true;
}

/* ---- the pointer ---- */
#define CORNER 16                           /* the part of the lower right corner that resizes */
static bool in(struct rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
static int window_at(int x, int y) {
    for (int i = app_open_count - 1; i >= 0; i--) {
        const struct window *w = &app_windows[app_order[i]];
        if (!w->hidden && in((struct rect){ w->x, w->y, APP_FRAME_W(w), APP_FRAME_H(w) }, x, y)) return app_order[i];
    }
    return -1;
}
void app_tell(int id, int x, int y, unsigned buttons) {
    struct window *w = &app_windows[id];
    struct rect r = app_inside(w);
    post(w, (struct app_event){ .type = APP_POINTER, .x = x - r.x, .y = y - r.y, .buttons = buttons });
}
void app_tell_gone(int id) { post(&app_windows[id], (struct app_event){ .type = APP_POINTER, .x = -1, .y = -1 }); }
void app_wheel(int id, int steps, int points) {         /* from a finger: a slow program gets one long way instead of many short ones */
    struct window *w = &app_windows[id];
    uint64_t flags = irq_save();
    struct app_event *last = w->count ? &w->queue[(w->first + w->count - 1) % (sizeof w->queue / sizeof *w->queue)] : NULL;
    bool joined = last && last->type == APP_WHEEL;
    if (joined) { last->x += points; last->y += steps; }
    irq_restore(flags);
    if (!joined) post(w, (struct app_event){ .type = APP_WHEEL, .x = points, .y = steps });
}
static void press(int x, int y, unsigned buttons) {
    for (int i = 0; i < APP_TOASTS; i++) if (app_toasts[i].until && in(app_toast_rect(i), x, y)) { app_toast_drop(i); return; }
    if (y <= BAR_H) {
        int id = app_tab_at(x);
        if (id == APP_TAB_NAME) toggle("launcher");
        else if (id >= 0) { if (id == app_focused()) app_hide(id); else app_raise(id); }
        return;
    }
    int id = window_at(x, y);
    if (id < 0) return;
    if (id != app_focused()) app_raise(id);
    struct window *w = &app_windows[id];
    int right = x - w->x - APP_FRAME_W(w), below = y - w->y - APP_FRAME_H(w);
    if (y - w->y <= TITLE_H) {
        if (app_tool_at(w, x, y)) return;   /* it acts when the button is let go */
        dragging = id;
        grab_x = x - w->x;
        grab_y = y - w->y;
    } else if (w->flags & APP_RESIZABLE && right >= -CORNER && below >= -CORNER) {
        resizing = id;
        grab_x = w->w - x;
        grab_y = w->h - y;
    } else { holding = id; app_tell(id, x, y, buttons); }
}
void app_pointer_event(int x, int y, unsigned buttons, int wheel) {
    static unsigned was;
    static int armed;                       /* the title button that was pressed: window * 4 + tool */
    if (SCREEN_UPRIGHT) { phone_pointer(x, y, buttons & 1, wheel); return; }
    bool down = buttons & 1, before = was & 1;
    int over = window_at(x, y), tool = y > BAR_H && over >= 0 ? app_tool_at(&app_windows[over], x, y) : 0;
    int hot = tool ? over * 4 + tool : 0;
    if (hot != app_hot) {
        int changed[] = { app_hot, hot };
        app_hot = hot;
        for (int i = 0; i < 2; i++) if (changed[i] && app_windows[changed[i] / 4].used) {
            const struct window *w = &app_windows[changed[i] / 4];
            app_damage((struct rect){ w->x, w->y, APP_FRAME_W(w), TITLE_H });
        }
    }
    if (dragging >= 0) {
        if (x - grab_x != app_windows[dragging].x || y - grab_y != app_windows[dragging].y) move_to(&app_windows[dragging], x - grab_x, y - grab_y);
        if (!down) dragging = -1;
    } else if (resizing >= 0) {
        ask_for_size(&app_windows[resizing], x + grab_x, y + grab_y);
        if (!down) resizing = -1;
    } else if (holding >= 0) {              /* it hears everything until all buttons are up */
        app_tell(holding, x, y, buttons);
        if (!buttons) holding = -1;
    } else if (buttons & ~was) {
        armed = down ? hot : 0;
        press(x, y, buttons);
    } else if (before && !down) {
        if (armed && armed == hot) { if (tool == 1) app_hide(over); else app_ask_to_close(over); }
        armed = 0;
    } else {
        int now = over == app_focused() && over > 0 && !tool && y - app_windows[over].y > TITLE_H ? over : -1;
        if (inside >= 0 && inside != now) app_tell_gone(inside);
        if (now >= 0) app_tell(now, x, y, buttons);
        inside = now;
    }
    if (wheel && over == 0) term_scroll(console_term(), wheel * 3);
    else if (wheel && over > 0) post(&app_windows[over], (struct app_event){ .type = APP_WHEEL, .y = wheel });
    was = buttons;
}
