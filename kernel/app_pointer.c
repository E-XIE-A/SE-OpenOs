/* The pointer: virtio tablets (absolute places) and mice (relative steps), polled from the screen
 * thread. All of them move the same pointer. An app such as UTM uses a tablet or a mouse, depending on
 * its settings, so both must work at the same time. The devices are not trusted. virtio.c checks their
 * buffers; here every event is a type, a code and a value that may be anything, and the result is
 * always a place on the screen. */
#include "app_pointer.h"

enum { EV_KEY = 1, EV_REL = 2, EV_ABS = 3, REL_WHEEL = 8, BUTTON_LEFT = 0x110, BUTTON_MIDDLE = 0x112 };
struct app_pointer app_pointer;
static struct app_pointer_device devices[APP_POINTERS];
static struct app_pointer_state state;

/* ---- what the events mean ---- */
static int keep(int64_t v, int most) { return v < 0 ? 0 : v > most ? most : (int)v; }
void app_pointer_feed(struct app_pointer_state *s, unsigned type, unsigned code, uint32_t value, unsigned speed) {
    static const uint8_t factor[APP_SPEEDS + 1] = { 4, 2, 3, 4, 6, 9 };         /* quarters */
    if (type == EV_ABS && code < 2) {
        int size = code ? SCREEN_H : SCREEN_W;
        int64_t v = keep((int32_t)value, s->max[code]);
        *(code ? &s->y : &s->x) = keep(v * size / ((int64_t)s->max[code] + 1), size - 1);
        s->steps = false;
    } else if (type == EV_REL && code < 2) {
        int *rest = code ? &s->rest_y : &s->rest_x, *at = code ? &s->y : &s->x;
        int64_t moved = (int64_t)(int32_t)value * factor[speed <= APP_SPEEDS ? speed : 0] + *rest;
        *rest = (int)(moved % 4);
        *at = keep(*at + moved / 4, (code ? SCREEN_H : SCREEN_W) - 1);
        s->steps = true;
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
static bool give(struct app_pointer_device *d, unsigned i) {
    int id = virtq_add(&d->queue, &(struct virtq_seg){ &d->events[i], sizeof *d->events, true }, 1);
    if (id >= 0) d->buffer_of[id] = (uint8_t)i;
    return id >= 0;
}
static bool start(struct app_pointer_device *d) {
    uint64_t got, page = pmm_alloc();
    if (!page) return false;
    d->events = (struct app_pointer_input *)P2V(page);
    bool ok = virtio_start(&d->device, 0, &got) && virtio_queue_init(&d->device, 0, APP_POINTER_EVENTS, &d->queue);
    for (unsigned i = 0; ok && i < d->queue.num; i++) ok = give(d, i);
    if (!ok) { virtio_reset(&d->device); pmm_free(page); return false; }
    virtio_ready(&d->device);
    virtq_notify(&d->queue);
    return d->on = true;
}
/* First the mice and then the tablets, for two reasons. QEMU gives clicks to the device that was started last,
 * and with a tablet a place and its click must come in one queue, in the right order. And steps of a
 * mouse are followed by a click from the tablet, so the mouse is also asked first. */
void app_pointer_init(void) {
    int count = 0;
    state = (struct app_pointer_state){ .x = SCREEN_W / 2, .y = SCREEN_H / 2, .max = { 32767, 32767 } };
    for (int tablets = 0; tablets < 2; tablets++) for (int n = 0; count < APP_POINTERS; n++) {
        struct app_pointer_device *d = &devices[count];
        *d = (struct app_pointer_device){ .max = { 32767, 32767 } };
        if (!virtio_find(VIRTIO_ID_INPUT, n, &d->device)) break;
        bool tablet = has_places(&d->device, EV_ABS);
        if (tablet != tablets || (!tablet && !has_places(&d->device, EV_REL))) continue;
        for (uint8_t axis = 0; tablet && axis < 2; axis++) {
            if (ask(&d->device, 0x12, axis) < 8) continue;
            uint32_t most = 0;              /* the largest value; the smallest is taken to be 0 */
            for (unsigned i = 0; i < 4; i++) most |= (uint32_t)config(&d->device, 12 + i) << 8 * i;
            if (most > 0 && most <= INT32_MAX) d->max[axis] = (int32_t)most;
        }
        if (!start(d)) continue;
        count++;
        kprintf("[ok] pointer: %s\n", tablet ? "tablet" : "mouse");
    }
    app_pointer = (struct app_pointer){ count, state.x, state.y, 0, SCREEN_UPRIGHT };
}
/* Everything one device has to say. False: it broke the rules, or lost a buffer. */
bool app_pointer_drain(struct app_pointer_device *d, struct app_pointer_state *s, bool *any) {
    for (unsigned n = 0; n < 4 * APP_POINTER_EVENTS; n++) {     /* bounded: a busy device must not hold us */
        uint32_t id, len;
        enum virtq_result r = virtq_poll(&d->queue, &id, &len);
        if (r == VIRTQ_EMPTY) break;
        if (r == VIRTQ_BROKEN || len != sizeof *d->events) return false;
        struct app_pointer_input e = d->events[d->buffer_of[id]];
        unsigned before = s->buttons;
        for (int i = 0; i < 2; i++) s->max[i] = d->max[i];
        app_pointer_feed(s, e.type, e.code, e.value, app_look.speed);
        if (!give(d, d->buffer_of[id])) return false;
        *any = true;
        if (s->buttons != before) {         /* a press and release in one round must both be seen, where they happened */
            app_pointer = (struct app_pointer){ true, s->x, s->y, s->buttons, SCREEN_UPRIGHT && !s->steps };
            app_pointer_event(s->x, s->y, s->buttons, 0);
        }
    }
    return true;
}
bool app_pointer_pressed(void) {
    bool pressed = false;
    for (int i = 0; i < APP_POINTERS; i++) {
        struct app_pointer_device *d = &devices[i];
        uint32_t id, len;
        for (unsigned n = 0; d->on && n < 4 * APP_POINTER_EVENTS && virtq_poll(&d->queue, &id, &len) == VIRTQ_DONE; n++) {
            struct app_pointer_input e = d->events[d->buffer_of[id]];
            pressed = pressed || (e.type == EV_KEY && e.code == BUTTON_LEFT && e.value == 1);
            if (!give(d, d->buffer_of[id])) d->on = false;
        }
    }
    return pressed;
}
void app_pointer_poll(void) {
    bool any = false, left = false;
    for (int i = 0; i < APP_POINTERS; i++) {
        struct app_pointer_device *d = &devices[i];
        if (!d->on) continue;
        uint16_t seen = d->queue.seen;
        if (!app_pointer_drain(d, &state, &any)) {      /* the others go on */
            virtio_reset(&d->device);
            d->on = false;
            kprintf("pointer: the device misbehaved; it was turned off\n");
        } else if (d->queue.seen != seen) virtq_notify(&d->queue);
        left = left || d->on;
    }
    if (!any && left) return;
    if (!left && !app_pointer.present) return;
    if (!left) state.buttons = 0;           /* nobody is there to let them go */
    app_pointer = (struct app_pointer){ left, state.x, state.y, state.buttons, SCREEN_UPRIGHT && !state.steps };
    app_pointer_event(state.x, state.y, state.buttons, state.wheel);
    state.wheel = 0;
}
