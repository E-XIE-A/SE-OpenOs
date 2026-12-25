/* Keyboard: a virtio-input device on QEMU's virtio-mmio bus, polled from the screen thread.
 * The device is not trusted: every buffer number, length and key code is checked before use. */
#include "app.h"

#define SLOTS     P2V(0x0a000000UL)
#define SLOT(i)   (SLOTS + (uint64_t)(i) * 0x200)
#define SLOT_N    32
#define REG(off)  mmio32(base + (off))
enum { MAGIC = 0x000, VERSION = 0x004, DEVICE = 0x008, FEATURES = 0x010, FEATURES_SEL = 0x014, ACCEPT = 0x020,
       ACCEPT_SEL = 0x024, QUEUE_SEL = 0x030, QUEUE_MAX = 0x034, QUEUE_NUM = 0x038, QUEUE_READY = 0x044,
       NOTIFY = 0x050, STATUS = 0x070, QUEUE_DESC = 0x080, QUEUE_AVAIL = 0x090, QUEUE_USED = 0x0a0, CONFIG = 0x100 };
#define barrier() __asm__ volatile("dsb sy" ::: "memory")

struct desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
struct ring {                               /* one page shared with the device */
    struct desc desc[KBD_QUEUE];
    struct { uint16_t flags; volatile uint16_t idx; uint16_t ring[KBD_QUEUE]; } avail;
    struct kbd_used used __attribute__((aligned(16)));
    struct kbd_event event[KBD_QUEUE];
};
_Static_assert(sizeof(struct ring) <= PAGE_SIZE && sizeof(struct kbd_event) == 8, "ring layout");
static struct ring *ring;                   /* NULL when there is no working keyboard */
static uint64_t base;
static uint16_t seen;
static uint64_t posted;                     /* bit per buffer the device currently owns */
static struct keys keys;

/* ---- characters waiting for the console ----
 * kernel/input.c may replace these two; the queue below is enough on its own. */
static char queue[64];
static volatile unsigned queue_in, queue_out;
__attribute__((weak)) void input_push(char c) {
    uint64_t flags = irq_save();
    if (queue_in - queue_out < sizeof queue) queue[queue_in++ % sizeof queue] = c;     /* full: drop it */
    irq_restore(flags);
}
__attribute__((weak)) int input_pop(void) {
    uint64_t flags = irq_save();
    int c = queue_in != queue_out ? (unsigned char)queue[queue_out++ % sizeof queue] : -1;
    irq_restore(flags);
    return c;
}

/* ---- keys to characters (US layout, Linux key codes) ---- */
enum { K_CTRL_L = 29, K_SHIFT_L = 42, K_SHIFT_R = 54, K_CAPS = 58, K_CTRL_R = 97, K_PAGE_UP = 104, K_PAGE_DOWN = 109 };
static const char plain[] =
    "\0\x1b" "1234567890-=\b\t" "qwertyuiop[]\r\0" "asdfghjkl;'`\0\\" "zxcvbnm,./\0*\0 ";
static const char shifted[] =
    "\0\x1b" "!@#$%^&*()_+\b\t" "QWERTYUIOP{}\r\0" "ASDFGHJKL:\"~\0|" "ZXCVBNM<>?\0*\0 ";
_Static_assert(sizeof plain == 59 && sizeof shifted == 59, "key tables cover codes 0 to 57");

int key_event(struct keys *k, unsigned code, unsigned value) {
    bool down = value != 0;                 /* 1 press, 2 repeat, 0 release */
    switch (code) {
    case K_SHIFT_L: k->shift[0] = down; return KEY_NONE;
    case K_SHIFT_R: k->shift[1] = down; return KEY_NONE;
    case K_CTRL_L:  k->ctrl[0] = down; return KEY_NONE;
    case K_CTRL_R:  k->ctrl[1] = down; return KEY_NONE;
    case K_CAPS:    if (value == 1) k->caps = !k->caps; return KEY_NONE;
    case K_PAGE_UP: return down ? KEY_PAGE_UP : KEY_NONE;
    case K_PAGE_DOWN: return down ? KEY_PAGE_DOWN : KEY_NONE;
    case 96:        return down ? '\r' : KEY_NONE;      /* keypad Enter */
    }
    if (!down || code >= sizeof plain - 1) return KEY_NONE;
    bool shift = k->shift[0] || k->shift[1];
    char c = plain[code];
    bool letter = c >= 'a' && c <= 'z';
    if ((letter || c == '\\') && (k->ctrl[0] || k->ctrl[1])) return c & 0x1f;
    return (letter ? shift != k->caps : shift) ? shifted[code] : c;
}

bool kbd_code_of(char c, unsigned *code, bool *shift) {
    for (unsigned i = 1; i < sizeof plain - 1; i++) {
        if (i == 55 || (plain[i] != c && shifted[i] != c)) continue;    /* 55: the star of the number pad */
        *code = i;
        *shift = plain[i] != c;
        return c >= 32;
    }
    return false;
}

/* ---- the queue ---- */
int kbd_take(const struct kbd_used *used, uint16_t *next, uint64_t *owned) {
    uint16_t waiting = (uint16_t)(used->idx - *next);
    if (!waiting) return -1;
    if (waiting > KBD_QUEUE) return -2;
    barrier();
    uint32_t id = used->ring[*next % KBD_QUEUE].id, len = used->ring[*next % KBD_QUEUE].len;    /* read once */
    if (id >= KBD_QUEUE || !(*owned >> id & 1) || len != sizeof(struct kbd_event)) return -2;
    *owned &= ~(1ull << id);
    ++*next;
    return (int)id;
}
static void give(unsigned id) {             /* let the device fill this buffer */
    ring->desc[id] = (struct desc){ V2P(&ring->event[id]), sizeof(struct kbd_event), 2 /* device writes */, 0 };
    ring->avail.ring[ring->avail.idx % KBD_QUEUE] = (uint16_t)id;
    posted |= 1ull << id;
    barrier();
    ring->avail.idx++;
    barrier();
}
static bool next_event(struct kbd_event *e) {
    if (!ring) return false;
    int id = kbd_take(&ring->used, &seen, &posted);
    if (id == -1) return false;
    if (id < 0) {
        REG(STATUS) = 0;                    /* stop it before giving up on it */
        ring = NULL;
        kprintf("keyboard: the device misbehaved and was turned off\n");
        return false;
    }
    *e = ring->event[id];
    give((unsigned)id);
    REG(NOTIFY) = 0;
    return true;
}
void kbd_key(struct keys *k, unsigned code, unsigned value) {
    if (app_key(k, code, value)) return;    /* for a window, or a shortcut */
    int key = key_event(k, code, value);
    if (key == KEY_PAGE_UP) term_scroll(console_term(), console_term()->rows - 2);
    else if (key == KEY_PAGE_DOWN) term_scroll(console_term(), 2 - console_term()->rows);
    else if (key != KEY_NONE) {
        term_scroll(console_term(), -TERM_LINES);                       /* typing returns to the end */
        input_push((char)key);
    }
}
void kbd_poll(void) {
    struct kbd_event e;
    for (unsigned i = 0; i < 2 * KBD_QUEUE && next_event(&e); i++)      /* bounded: a busy device must not hold us */
        if (e.type == 1) kbd_key(&keys, e.code, e.value);
}
bool kbd_pressed(void) {
    struct kbd_event e;
    bool pressed = false;
    for (unsigned i = 0; i < 2 * KBD_QUEUE && next_event(&e); i++) pressed |= e.type == 1 && e.value == 1;
    return pressed;
}

/* ---- finding and starting the device ---- */
static uint8_t config(unsigned off) { return *(volatile uint8_t *)(uintptr_t)(base + CONFIG + off); }
static bool has_letter_keys(void) {         /* a mouse is a virtio-input device too */
    *(volatile uint8_t *)(uintptr_t)(base + CONFIG) = 0x11;             /* which event codes... */
    *(volatile uint8_t *)(uintptr_t)(base + CONFIG + 1) = 1;            /* ...of type "key" */
    barrier();
    return config(2) > 30 / 8 && (config(8 + 30 / 8) >> 30 % 8 & 1);    /* 30 is the A key */
}
static void set_address(unsigned reg, const volatile void *p) {
    REG(reg) = (uint32_t)V2P(p);
    REG(reg + 4) = (uint32_t)(V2P(p) >> 32);
}
static bool start(void) {
    REG(STATUS) = 0;
    REG(STATUS) = 1;                        /* seen */
    REG(STATUS) = 1 | 2;                    /* have a driver */
    REG(FEATURES_SEL) = 1;
    if (!(REG(FEATURES) & 1)) return false; /* modern devices only */
    REG(ACCEPT_SEL) = 0;
    REG(ACCEPT) = 0;
    REG(ACCEPT_SEL) = 1;
    REG(ACCEPT) = 1;
    REG(STATUS) = 1 | 2 | 8;                /* features agreed? */
    if (!(REG(STATUS) & 8)) return false;
    REG(QUEUE_SEL) = 0;
    if (REG(QUEUE_READY) || REG(QUEUE_MAX) < KBD_QUEUE) return false;
    uint64_t pa = pmm_alloc();
    if (!pa) return false;
    ring = (struct ring *)P2V(pa);
    REG(QUEUE_NUM) = KBD_QUEUE;
    set_address(QUEUE_DESC, ring->desc);
    set_address(QUEUE_AVAIL, &ring->avail);
    set_address(QUEUE_USED, &ring->used);
    seen = 0;
    posted = 0;
    for (unsigned i = 0; i < KBD_QUEUE; i++) give(i);
    REG(QUEUE_READY) = 1;
    REG(STATUS) = 1 | 2 | 8 | 4;            /* go */
    REG(NOTIFY) = 0;
    return true;
}
bool kbd_init(void) {
    if (!vmm_mapped(SLOTS)) vmm_map(SLOTS, VM_DEVICE);     /* mapping again would briefly take it from other drivers */
    for (int i = 0; i < SLOT_N; i++) {
        base = SLOT(i);
        if (REG(MAGIC) != 0x74726976 || REG(VERSION) != 2 || REG(DEVICE) != 18 || !has_letter_keys()) continue;
        if (start()) return true;
        REG(STATUS) = 0x80;                 /* given up */
    }
    return false;
}
