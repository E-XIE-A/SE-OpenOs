/* The pointer: a virtio tablet (absolute places) or mouse (relative steps), polled from the screen
 * thread. The device is not trusted. virtio.c checks its buffers; here every event is a type, a
 * code and a value that may be anything, and the result is always a place on the screen. */
#include "app.h"
#include "virtio.h"

#define EVENTS 32u
struct event { uint16_t type, code; uint32_t value; };
enum { EV_KEY = 1, EV_REL = 2, EV_ABS = 3, REL_WHEEL = 8, BUTTON_LEFT = 0x110, BUTTON_MIDDLE = 0x112 };
struct app_pointer app_pointer;
static struct virtio_dev device;
static struct virtq queue;
static struct event *events;                /* one page shared with the device */
static uint8_t buffer_of[VIRTQ_MAX];        /* request id to buffer */
static struct app_pointer_state state;

/* ---- what the events mean ---- */
static int keep(int64_t v, int most) { return v < 0 ? 0 : v > most ? most : (int)v; }
void app_pointer_feed(struct app_pointer_state *s, unsigned type, unsigned code, uint32_t value, unsigned speed) {
    static const uint8_t factor[APP_SPEEDS + 1] = { 4, 2, 3, 4, 6, 9 };         /* quarters */
    if (type == EV_ABS && code < 2) {
        int size = code ? SCREEN_H : SCREEN_W;
        int64_t v = keep((int32_t)value, s->max[code]);
        *(code ? &s->y : &s->x) = keep(v * size / ((int64_t)s->max[code] + 1), size - 1);
    } else if (type == EV_REL && code < 2) {
        int *rest = code ? &s->rest_y : &s->rest_x, *at = code ? &s->y : &s->x;
        int64_t moved = (int64_t)(int32_t)value * factor[speed <= APP_SPEEDS ? speed : 0] + *rest;
        *rest = (int)(moved % 4);
        *at = keep(*at + moved / 4, (code ? SCREEN_H : SCREEN_W) - 1);
    } else if (type == EV_REL && code == REL_WHEEL) {
        int64_t v = (int64_t)s->wheel + (int32_t)value;
        s->wheel = v > 20 ? 20 : v < -20 ? -20 : (int)v;
    } else if (type == EV_KEY && code >= BUTTON_LEFT && code <= BUTTON_MIDDLE) {
        unsigned bit = 1u << (code - BUTTON_LEFT);
        s->buttons = value ? s->buttons | bit : s->buttons & ~bit;
    }
}

/* ---- the device ---- */
static uint8_t config(const struct virtio_dev *d, unsigned off) { return *(volatile uint8_t *)(uintptr_t)(d->regs + VIRTIO_CONFIG + off); }
static uint8_t ask(const struct virtio_dev *d, uint8_t what, uint8_t which) {   /* size of the answer */
    *(volatile uint8_t *)(uintptr_t)(d->regs + VIRTIO_CONFIG) = what;
    *(volatile uint8_t *)(uintptr_t)(d->regs + VIRTIO_CONFIG + 1) = which;
    __asm__ volatile("dsb sy" ::: "memory");
    return config(d, 2);
}
static bool has_places(const struct virtio_dev *d, uint8_t type) { return ask(d, 0x11, type) >= 1 && (config(d, 8) & 3) == 3; }    /* codes 0 and 1 */
static bool give(unsigned i) {
    int id = virtq_add(&queue, &(struct virtq_seg){ &events[i], sizeof *events, true }, 1);
    if (id >= 0) buffer_of[id] = (uint8_t)i;
    return id >= 0;
}
static void give_up(const char *why) {
    virtio_reset(&device);
    app_pointer.present = false;
    kprintf("pointer: %s; it was turned off\n", why);
}
void app_pointer_init(void) {
    for (int n = 0; virtio_find(VIRTIO_ID_INPUT, n, &device); n++) {
        bool tablet = has_places(&device, EV_ABS);
        if (!tablet && !has_places(&device, EV_REL)) continue;
        state = (struct app_pointer_state){ .x = SCREEN_W / 2, .y = SCREEN_H / 2, .max = { 32767, 32767 } };
        for (uint8_t axis = 0; tablet && axis < 2; axis++) {
            if (ask(&device, 0x12, axis) < 8) continue;
            uint32_t most = 0;              /* the largest value; the smallest is taken to be 0 */
            for (unsigned i = 0; i < 4; i++) most |= (uint32_t)config(&device, 12 + i) << 8 * i;
            if (most > 0 && most <= INT32_MAX) state.max[axis] = (int32_t)most;
        }
        uint64_t got, page = pmm_alloc();
        if (!page) return;
        events = (struct event *)P2V(page);
        bool ok = virtio_start(&device, 0, &got) && virtio_queue_init(&device, 0, EVENTS, &queue);
        for (unsigned i = 0; ok && i < queue.num; i++) ok = give(i);
        if (!ok) { virtio_reset(&device); pmm_free(page); continue; }
        virtio_ready(&device);
        virtq_notify(&queue);
        app_pointer = (struct app_pointer){ true, state.x, state.y, 0 };
        kprintf("[ok] pointer: %s\n", tablet ? "tablet" : "mouse");
        return;
    }
}
void app_pointer_poll(void) {
    if (!app_pointer.present) return;
    bool any = false;
    for (unsigned n = 0; n < 4 * EVENTS; n++) {         /* bounded: a busy device must not hold us */
        uint32_t id, len;
        enum virtq_result r = virtq_poll(&queue, &id, &len);
        if (r == VIRTQ_EMPTY) break;
        if (r == VIRTQ_BROKEN || len != sizeof *events) { give_up("the device misbehaved"); return; }
        struct event e = events[buffer_of[id]];
        unsigned before = state.buttons;
        app_pointer_feed(&state, e.type, e.code, e.value, app_look.speed);
        if (!give(buffer_of[id])) { give_up("lost a buffer"); return; }
        virtq_notify(&queue);
        any = true;
        if (state.buttons != before) {      /* a press and release in one round must both be seen, where they happened */
            app_pointer = (struct app_pointer){ true, state.x, state.y, state.buttons };
            app_pointer_event(state.x, state.y, state.buttons, 0);
        }
    }
    if (!any) return;
    app_pointer = (struct app_pointer){ true, state.x, state.y, state.buttons };
    app_pointer_event(state.x, state.y, state.buttons, state.wheel);
    state.wheel = 0;
}
