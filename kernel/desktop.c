/* The desktop: a status bar and a side panel with memory and running programs, and the picture
 * in the console window. app_window.c has the windows and app_screen.c puts them on top.
 * One kernel thread draws it all, and only where something changed. */
#include "phone.h"

#define FB_BYTES   ((uint64_t)SCREEN_W * SCREEN_H * 4)
#define FB_PAGES   ((FB_BYTES + PAGE_MASK) / PAGE_SIZE)
#define CONSOLE_PAGES ((SCREEN_UPRIGHT ? (uint64_t)SCREEN_W * (uint64_t)phone_space(false) * 4 + PAGE_MASK : \
                       (uint64_t)(MAIN_W - 2) * (MAIN_H - TITLE_H - 2) * 4 + PAGE_MASK) / PAGE_SIZE)
#define FRAME      2u                       /* ticks between looks at the keyboard and console */
#define SAMPLE     TICK_HZ                  /* ticks between updates of the numbers */

static struct surface front, back;          /* front is what the device shows, back the desktop under the windows */
static struct dirty changes;
static bool active, have_keys;
static struct cell shown[TERM_ROWS * TERM_COLS];
int screen_w = 1280, screen_h = 800, screen_zoom = 1;

const char *screen_option(const char *args) {
    static const char name[] = "screen=";
    const char *s = args;
    int size[2] = { 0, 0 };
    for (const char *n = name; *n; n++, s++) if (*s != *n) return args;
    for (int i = 0; i < 2; i++) {
        while (*s >= '0' && *s <= '9' && size[i] <= SCREEN_MAX_H) size[i] = size[i] * 10 + (*s++ - '0');
        if (!i && *s++ != 'x') break;
    }
    /* On a phone each window fills the screen. A larger one would not fit into the memory that a program may use. */
    bool fits = size[1] > size[0] ? size[0] <= PHONE_MAX_W && size[1] <= PHONE_MAX_H : size[0] <= SCREEN_MAX_W && size[1] <= SCREEN_MAX_H;
    bool good = size[0] >= 320 && size[1] >= 480 && fits && (!*s || *s == ' ');
    if (good) { screen_w = size[0]; screen_h = size[1]; }
    else kprintf("The screen size after 'screen=' is not usable. It stays %dx%d.\n", screen_w, screen_h);
    for (s = args; *s && *s != ' ';) s++;
    while (*s == ' ') s++;
    return s;
}

void screen_row(const struct surface *device, const uint32_t *in, int x, int y, int w) {
    uint32_t *out = device->px + y * screen_zoom * device->stride + x * screen_zoom;
    if (screen_zoom == 1) { memcpy(out, in, (size_t)w * 4); return; }
    uint32_t *first = out;
    for (int i = 0; i < w; i++) for (int k = 0; k < screen_zoom; k++) *out++ = in[i];
    for (int k = 1; k < screen_zoom; k++) memcpy(first + k * device->stride, first, (size_t)(w * screen_zoom) * 4);
}

bool screen_active(void) { return active; }
const struct surface *screen_front(void) { return &front; }

/* ---- short strings ---- */
struct text { char s[48]; int n; };
static void put(struct text *t, char c) { if (t->n < (int)sizeof t->s - 1) { t->s[t->n++] = c; t->s[t->n] = '\0'; } }
static void put_str(struct text *t, const char *s) { while (*s) put(t, *s++); }
static void put_num(struct text *t, uint64_t v, int width, char pad) {
    char d[20];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = n; i < width; i++) put(t, pad);
    while (n) put(t, d[--n]);
}
static void pad_to(struct text *t, int col) { while (t->n < col && t->n < (int)sizeof t->s - 1) put(t, ' '); }
static void put_mib(struct text *t, uint64_t pages) {       /* one decimal place */
    uint64_t tenths = pages * PAGE_SIZE * 10 >> 20;
    put_num(t, tenths / 10, 1, ' ');
    put(t, '.');
    put(t, (char)('0' + tenths % 10));
}

/* A place on the screen that remembers its text and is only redrawn when that changes. */
struct field { struct text was; uint32_t color; };
static void show(struct field *f, int x, int y, int cols, uint32_t color, const struct text *t) {
    if (f->color == color && streq(f->was.s, t->s)) return;
    f->was = *t;
    f->color = color;
    gfx_fill(&back, (struct rect){ x, y, cols * FONT_W, FONT_H }, C_PANEL);
    gfx_text(&back, x, y, t->s, color, 1);
}

/* ---- fixed parts ---- */
static void panel(struct surface *s, int x, int y, int w, int h, uint32_t edge, const char *title, uint32_t ink) {
    gfx_round(s, (struct rect){ x, y, w, h }, 6, edge);
    gfx_round(s, (struct rect){ x + 1, y + 1, w - 2, h - 2 }, 5, C_PANEL);
    gfx_fill(s, (struct rect){ x + 1, y + TITLE_H, w - 2, 1 }, C_EDGE);
    gfx_text(s, x + PAD, y + (TITLE_H - FONT_H) / 2 + 1, title, ink, 1);
}
/* The mark: an open square with a cursor inside. */
static void mark(struct surface *s, int x, int y, uint32_t color) {
    gfx_fill(s, (struct rect){ x, y, 14, 2 }, color);
    gfx_fill(s, (struct rect){ x, y, 2, 14 }, color);
    gfx_fill(s, (struct rect){ x, y + 12, 14, 2 }, color);
    gfx_fill(s, (struct rect){ x + 12, y + 9, 2, 5 }, color);
    gfx_fill(s, (struct rect){ x + 5, y + 5, 4, 4 }, color);
}
#define BAR_TEXT ((BAR_H - FONT_H) / 2)
static void draw_frame(void) {
    gfx_fill(&back, (struct rect){ 0, 0, SCREEN_W, SCREEN_H }, C_DESK);
    gfx_fill(&back, (struct rect){ 0, 0, SCREEN_W, BAR_H }, C_PANEL);
    gfx_fill(&back, (struct rect){ 0, BAR_H, SCREEN_W, 1 }, C_EDGE);
    mark(&back, GAP, (BAR_H - 14) / 2, app_look.colour);
    gfx_text(&back, GAP + 26, BAR_TEXT, "SE OpenOS", C_BRIGHT, 1);
    gfx_text(&back, GAP + 26 + 10 * FONT_W, BAR_TEXT, "alpha " OPENOS_VERSION, C_DIM, 1);
    panel(&back, SIDE_X, MEM_Y, SIDE_W, MEM_H, C_EDGE, "memory", C_DIM);
    panel(&back, SIDE_X, LIST_Y, SIDE_W, LIST_H, C_EDGE, "processes", C_DIM);
}

/* ---- numbers, taken once a second ---- */
#define HISTORY ((SIDE_W - 2 * PAD) / 2)    /* two pixels each */
#define LIST_ROWS ((LIST_H - TITLE_H - 20) / LIST_ROW)
static uint64_t cpu_before[MAX_THREADS], sampled_at;
static uint32_t used_pages[HISTORY];
static int samples, busy_percent;
struct entry { struct text text; uint32_t color; };
static struct entry list[MAX_PROCS + MAX_THREADS + 4];
static int listed;

static void add(const struct text *t, uint32_t color) {
    if (listed < (int)(sizeof list / sizeof *list)) list[listed++] = (struct entry){ *t, color };
}
static int length(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void heading(const char *id, const char *name, const char *last) {
    struct text t = {0};
    pad_to(&t, 3 - length(id));
    put_str(&t, id);
    pad_to(&t, 5);
    put_str(&t, name);
    pad_to(&t, 18);
    put_str(&t, "cpu");
    pad_to(&t, SIDE_COLS - length(last));
    put_str(&t, last);
    add(&t, C_DIM);
}
static void entry_row(uint64_t id, const char *name, int percent, const struct text *last, uint32_t color) {
    struct text t = {0};
    put_num(&t, id, 3, ' ');
    pad_to(&t, 5);
    for (int i = 0; i < 11 && name[i]; i++) put(&t, name[i]);
    pad_to(&t, 17);
    put_num(&t, (uint64_t)percent, 3, ' ');
    put(&t, '%');
    pad_to(&t, SIDE_COLS - last->n);
    put_str(&t, last->s);
    add(&t, color);
}
static void sample(void) {
    int percent[MAX_THREADS] = {0};
    bool program[MAX_THREADS] = {0};
    uint64_t now = read_sysreg(cntvct_el0) / (read_sysreg(cntfrq_el0) / 1000000 ? read_sysreg(cntfrq_el0) / 1000000 : 1);
    uint64_t span = now - sampled_at ? now - sampled_at : 1;
    for (int i = 0; i < MAX_THREADS; i++) {
        struct thread_info t;
        if (!sched_info(i, &t)) { cpu_before[i] = 0; continue; }
        uint64_t spent = t.cpu_us >= cpu_before[i] ? t.cpu_us - cpu_before[i] : t.cpu_us;   /* a new thread in an old slot */
        uint64_t p = (spent * 100 + span / 2) / span;
        percent[i] = p > 100 ? 100 : (int)p;
        cpu_before[i] = t.cpu_us;
    }
    sampled_at = now;
    busy_percent = 100 - percent[1];        /* thread 1 is the idle thread */

    listed = 0;
    int programs = 0;
    for (int i = 0; i < MAX_PROCS; i++) {
        struct proc_row p;
        if (!proc_row(i, &p)) continue;
        if (!programs++) heading("pid", "name", "memory");
        struct text mem = {0};
        put_num(&mem, p.pages * PAGE_SIZE / 1024, 1, ' ');
        put_str(&mem, " KiB");
        if (p.tid >= 0 && p.tid < MAX_THREADS) program[p.tid] = true;
        entry_row(p.pid, p.name, p.tid >= 0 && p.tid < MAX_THREADS ? percent[p.tid] : 0, &mem, C_TEXT);
    }
    struct text blank = {0};
    if (!programs) { struct text t = {0}; put_str(&t, "no programs running"); add(&t, C_DIM); }
    add(&blank, C_DIM);
    heading("id", "thread", "state");
    for (int i = 0; i < MAX_THREADS; i++) {
        struct thread_info t;
        char name[12];
        uint64_t flags = irq_save();        /* the name may belong to a thread that is about to go */
        bool ok = sched_info(i, &t);
        for (int c = 0; ok && c < 12; c++) if (!(name[c] = c < 11 ? t.name[c] : '\0')) break;
        irq_restore(flags);
        if (!ok || program[i]) continue;
        struct text state = {0};
        put_str(&state, t.state);
        entry_row((uint64_t)i, name, percent[i], &state, C_TEXT);
    }
    for (int i = 1; i < HISTORY; i++) used_pages[i - 1] = used_pages[i];
    used_pages[HISTORY - 1] = (uint32_t)(pmm_total() - pmm_free_count());
    if (samples < HISTORY) samples++;
}

/* One "label value" pair of the status bar, ending at right. Returns where the next one ends. */
static int bar_item(int right, const char *label, const struct text *value) {
    int n = length(label), x = right - (n + 1 + value->n) * FONT_W;
    gfx_text(&back, x, BAR_TEXT, label, C_DIM, 1);
    gfx_text(&back, x + (n + 1) * FONT_W, BAR_TEXT, value->s, C_TEXT, 1);
    return x - 4 * FONT_W;
}
/* Built from the right, steadiest item first, so that nothing shifts as the CPU figure changes. */
static void draw_bar(void) {
    static struct text was[4];
    struct text now[4] = {0};
    uint64_t s = ticks() / TICK_HZ;
    if (app_look.clock == APP_CLOCK_UPTIME) {
        put_num(&now[0], s / 3600 % 100, 2, '0'); put(&now[0], ':');
        put_num(&now[0], s / 60 % 60, 2, '0'); put(&now[0], ':');
        put_num(&now[0], s % 60, 2, '0');
    } else {
        char time[16];
        app_clock_text(time, app_clock_seconds(), app_look.clock);
        put_str(&now[0], time);
    }
    put_mib(&now[1], used_pages[HISTORY - 1]);
    put_str(&now[1], " / ");
    put_num(&now[1], pmm_total() * PAGE_SIZE >> 20, 1, ' ');
    put_str(&now[1], " MiB");
    put_num(&now[2], (uint64_t)proc_count(), 1, ' ');
    put_num(&now[3], (uint64_t)busy_percent, 1, ' ');
    put(&now[3], '%');
    const char *const labels[] = { app_look.clock == APP_CLOCK_UPTIME ? "up" : app_clock_local ? "" : "utc", "mem", "processes", "cpu" };
    bool same = true;
    for (int i = 0; i < 4; i++) { same = same && streq(was[i].s, now[i].s); was[i] = now[i]; }
    if (same) return;
    gfx_fill(&back, (struct rect){ SCREEN_W - GAP - 64 * FONT_W, BAR_TEXT, GAP + 64 * FONT_W, FONT_H }, C_PANEL);
    int right = SCREEN_W - GAP;
    for (int i = 0; i < 4; i++) right = bar_item(right, labels[i], &now[i]);
}

static void draw_memory(void) {
    static struct field big, peak;
    const int x = SIDE_X + PAD, y = MEM_Y + TITLE_H + 14, gx = x, gy = y + 32 + 16, gw = HISTORY * 2;
    uint32_t used = used_pages[HISTORY - 1], most = used;
    struct text t = {0};
    put_mib(&t, used);
    if (!streq(big.was.s, t.s)) {           /* the unit follows the number, wherever that ends */
        big.was = t;
        gfx_fill(&back, (struct rect){ x, y, SIDE_W - 2 * PAD, 2 * FONT_H }, C_PANEL);
        gfx_text(&back, x, y, t.s, C_BRIGHT, 2);
        gfx_text(&back, x + t.n * 2 * FONT_W + 8, y + 10, "MiB used", C_DIM, 1);     /* on the same baseline */
    }
    for (int i = HISTORY - samples; i < HISTORY; i++) if (used_pages[i] > most) most = used_pages[i];
    uint64_t top = 1UL << 20;               /* a power of two with room above the line */
    while (top * 3 < (uint64_t)most * PAGE_SIZE * 4) top *= 2;

    gfx_fill(&back, (struct rect){ gx, gy, gw, GRAPH_H + 1 }, C_PANEL);
    for (int i = 0; i <= 2; i++) gfx_fill(&back, (struct rect){ gx, gy + i * GRAPH_H / 2, gw, 1 }, C_EDGE);
    int before = 0;
    for (int i = HISTORY - samples; i < HISTORY; i++) {
        int px = gx + i * 2, py = gy + GRAPH_H - (int)((uint64_t)used_pages[i] * PAGE_SIZE * GRAPH_H / top);
        gfx_blend(&back, (struct rect){ px, py, 2, gy + GRAPH_H - py }, app_look.colour, 28);
        if (i > HISTORY - samples) gfx_line(&back, px - 1, before, px + 1, py, app_look.colour);
        before = py;
    }
    struct text scale = {0};
    put_str(&scale, "scale 0-");
    put_num(&scale, top >> 20, 1, ' ');
    put_str(&scale, " MiB");
    t = (struct text){0};
    put_str(&t, "last 2 min");
    pad_to(&t, SIDE_COLS - scale.n);
    put_str(&t, scale.s);
    show(&peak, x, gy + GRAPH_H + 10, SIDE_COLS, C_DIM, &t);
}

static void draw_list(void) {
    static struct field rows[LIST_ROWS];
    for (int i = 0; i < LIST_ROWS; i++) {
        struct entry e = i < listed ? list[i] : (struct entry){ .color = C_TEXT };
        if (i == LIST_ROWS - 1 && listed > LIST_ROWS) {
            e = (struct entry){ .color = C_DIM };
            put_str(&e.text, "     and ");
            put_num(&e.text, (uint64_t)(listed - LIST_ROWS + 1), 1, ' ');
            put_str(&e.text, " more");
        }
        show(&rows[i], SIDE_X + PAD, LIST_Y + TITLE_H + 10 + i * LIST_ROW, SIDE_COLS, e.color, &e.text);
    }
}

static void draw_console(void) {
    static uint32_t version, color, accent;
    static bool first = true;
    struct term *t = console_term();
    struct window *w = &app_windows[0];
    app_cursor = app_focused() == 0 ? app_look.colour : C_EDGE;     /* only the window with the keyboard has a bright one */
    if (color != app_cursor || accent != app_look.colour) {
        color = app_cursor;
        accent = app_look.colour;
        first = true;
        memset(shown, 0xff, sizeof shown);
    }
    uint32_t v = t->version;                /* read first: anything printed later is drawn next time */
    if ((v == version && !first) || (SCREEN_UPRIGHT && phone_front())) return;     /* a phone shows it alone or not at all */
    first = false;
    version = v;
    if (SCREEN_UPRIGHT) term_draw(t, &w->s, (SCREEN_W - t->cols * FONT_W) / 2, PHONE_TEXT, shown);
    else term_draw(t, &w->s, TERM_X - MAIN_X - 1, TERM_Y - MAIN_Y - TITLE_H - 1, shown);
    struct text s = {0};
    if (t->back) {
        if (SCREEN_UPRIGHT) put_str(&s, ", ");
        put_num(&s, (uint64_t)t->back, 1, ' ');
        put_str(&s, SCREEN_UPRIGHT ? " lines up" : " lines up  (Page Down)");
    }
    if (streq(s.s, w->note)) return;
    for (size_t i = 0; i < sizeof w->note; i++) w->note[i] = i < sizeof w->note - 1 ? s.s[i] : '\0';
    app_damage((struct rect){ w->x, w->y, APP_FRAME_W(w), TITLE_H });
}

/* A program that the user asked for with a key or a button of the system. */
static void start_program(const char *name) {
    static int launcher;
    bool same = streq(name, "launcher");
    if (same && launcher > 0 && !proc_finished((uint64_t)launcher)) return;     /* it is on its way: a slow PC, and an impatient finger */
    int pid = proc_spawn_detached(name, "");
    if (pid < 0) app_note(NULL, "Too many programs are running.");
    if (same) launcher = pid;
}
static void screen_thread(void *arg) {
    (void)arg;
    uint64_t next = 0;
    for (;;) {
        app_lock();
        if (have_keys) kbd_poll();
        app_pointer_poll();
        if (SCREEN_UPRIGHT) phone_touch_tick();
        if (active) {
            if (app_look_new) {
                app_look_new = false;
                app_tabs_changed = true;
                if (!SCREEN_UPRIGHT) mark(&back, GAP, (BAR_H - 14) / 2, app_look.colour);
                next = 0;
            }
            draw_console();
            app_toast_tick();
            if (SCREEN_UPRIGHT) phone_draw();
            else if (ticks() >= next) {
                next = (ticks() / SAMPLE + 1) * SAMPLE;      /* on the second, so the clock never skips one */
                sample();
                draw_bar();
                draw_memory();
                draw_list();
            }
            if (!SCREEN_UPRIGHT) app_draw_tabs(&back);
            app_present();
        }
        const char *wanted = app_take_wanted();
        app_unlock();
        if (wanted) start_program(wanted);
        thread_sleep(FRAME);
    }
}

void screen_init(bool home) {
    uint64_t pa = 0;
    if (ramfb_start(0, 0, 0)) pa = pmm_alloc_contig(3 * FB_PAGES + CONSOLE_PAGES);
    app_look_load();
    if (pa) {
        gfx_surface(&front, (uint32_t *)P2V(pa), SCREEN_W, SCREEN_H, SCREEN_W, NULL);
        gfx_surface(&back, (uint32_t *)P2V(pa + FB_PAGES * PAGE_SIZE), SCREEN_W, SCREEN_H, SCREEN_W, &changes);
        app_screen_init(&front, &back, (uint32_t *)P2V(pa + 2 * FB_PAGES * PAGE_SIZE));
        app_console_window((uint32_t *)P2V(pa + 3 * FB_PAGES * PAGE_SIZE));
        if (SCREEN_UPRIGHT) {
            if (home) { app_hide(0); app_go_home(); }
            phone_screen_init(&back);
            phone_draw();
        }
        else { draw_frame(); app_draw_tabs(&back); }
        app_present();                      /* the first picture is ready before the screen is on */
        active = ramfb_start(pa, SCREEN_W, SCREEN_H);
        app_allowed = active;
        if (!active) {                      /* no screen after all: no windows either */
            app_open_count = 0;
            for (uint64_t i = 0; i < 3 * FB_PAGES + CONSOLE_PAGES; i++) pmm_free(pa + i * PAGE_SIZE);
        }
    }
    have_keys = kbd_init();
    if (active) kprintf("[ok] screen: %dx%d\n", SCREEN_W, SCREEN_H);
    if (have_keys) kprintf("[ok] keyboard\n");
    if (active) app_pointer_init();
    if (SCREEN_UPRIGHT && active) { app_windows[0].wants = APP_WANTS_TEXT; app_show_keyboard(0, true); }
    if ((active || have_keys) && thread_create("screen", screen_thread, NULL) < 0) panic("cannot start the screen thread");
}

/* ---- the panic screen ---- */
/* Everything else has stopped, perhaps halfway through a drawing, so this shares nothing with the
 * code above but the pixels: it draws straight to the front, from the stored characters. */
uint64_t panic_from;
static const char stopped[] = "SE OpenOS has stopped";
static void panic_wide(struct surface *s) {
    gfx_blend(s, (struct rect){ 0, BAR_H, SCREEN_W, SCREEN_H - BAR_H }, C_DESK, 150);    /* out of date from now on */
    gfx_fill(s, (struct rect){ 0, 0, SCREEN_W, BAR_H }, C_ALERT);
    gfx_fill(s, (struct rect){ 0, BAR_H, SCREEN_W, 1 }, C_DESK);
    mark(s, GAP, (BAR_H - 14) / 2, C_DESK);
    gfx_text(s, GAP + 26, BAR_TEXT, stopped, C_DESK, 1);
    static const char hint[] = "press any key to power off";
    gfx_text(s, SCREEN_W - GAP - ((int)sizeof hint - 1) * FONT_W, BAR_TEXT, hint, C_DESK, 1);
    panel(s, MAIN_X, MAIN_Y, MAIN_W, MAIN_H, C_ALERT, "kernel panic", C_ALERT);
    term_draw(console_term(), s, TERM_X, TERM_Y, NULL);
}
static void panic_phone(struct surface *s) {
    static const char hint[] = "Tap to power off";
    const int low = SCREEN_H - PHONE_BAR;
    gfx_fill(s, (struct rect){ 0, 0, SCREEN_W, SCREEN_H }, C_PANEL);
    gfx_fill(s, (struct rect){ 0, 0, SCREEN_W, PHONE_STATUS }, C_ALERT);
    mark(s, 14, (PHONE_STATUS - 14) / 2, C_DESK);
    gfx_text(s, 14 + 26, (PHONE_STATUS - FONT_H) / 2, stopped, C_DESK, 1);
    gfx_fill(s, (struct rect){ 0, low, SCREEN_W, 1 }, C_ALERT);
    gfx_text(s, (SCREEN_W - ((int)sizeof hint - 1) * FONT_W) / 2, low + (PHONE_BAR - FONT_H) / 2, hint, C_BRIGHT, 1);
    struct term *t = console_term();
    t->rows = phone_rows(phone_space(false));           /* the keyboard has gone too */
    if (panic_from && t->line - panic_from >= (uint64_t)t->rows) t->back = (int)(t->line - panic_from) + 1 - t->rows;   /* too long: its start says the most */
    term_draw(t, s, (SCREEN_W - t->cols * FONT_W) / 2, PHONE_STATUS + PHONE_TEXT, NULL);
}
void screen_panic(void) {
    static bool entered;
    if (!active || entered) return;         /* a fault while drawing this must not start it again */
    entered = true;
    struct surface s;
    bool same = screen_zoom == 1;           /* else it is drawn on the desktop's picture first and then enlarged */
    gfx_surface(&s, same ? front.px : back.px, SCREEN_W, SCREEN_H, same ? front.stride : back.stride, NULL);
    console_term()->back = 0;
    if (SCREEN_UPRIGHT) panic_phone(&s); else panic_wide(&s);
    for (int y = 0; !same && y < SCREEN_H; y++) screen_row(&front, s.px + y * s.stride, 0, y, SCREEN_W);

    while (uart_getc() >= 0 || (have_keys && kbd_pressed()) || app_pointer_pressed()) { }       /* forget what came before */
    while (uart_getc() < 0 && !(have_keys && kbd_pressed()) && !(SCREEN_UPRIGHT && app_pointer_pressed())) timer_pause();
}
