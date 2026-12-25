/* Virtio devices over MMIO (version 2): a disk, a keyboard, a tablet and a source of random numbers.
 * The rings lie in guest memory and may hold anything: every address, length and index is checked. */
#include "cpu.h"

#define SLOTS     32u
#define QUEUE_MAX 256u
#define PIECES    64u                       /* the most descriptors in one request */
#define F_VERSION_1 (1ull << 32)
enum { ID_BLOCK = 2, ID_RANDOM = 4, ID_INPUT = 18 };
enum { DRIVER_OK = 4, FEATURES_OK = 8, NEEDS_RESET = 64 };

struct queue { uint32_t num; bool ready; uint64_t desc, avail, used; uint16_t seen; };
struct event { uint16_t type, code; uint32_t value; };
#define EVENTS 256u
struct device {
    uint32_t id, status, interrupt, features_sel, driver_sel, queue_sel, queues;
    uint64_t offered, accepted;
    struct queue queue[2];
    unsigned slot;
    bool tablet;                            /* input: else a keyboard */
    uint8_t select, subsel;
    struct event event[EVENTS];             /* not yet delivered */
    uint32_t first, end;
};
static struct device devices[4];
static struct device *in_slot[SLOTS];
static struct device *disk_device, *keyboard, *tablet;

static uint8_t *disk;
static uint64_t disk_size;
static bool disk_read_only;
#define MAX_DISK (1ull << 30)
static uint8_t dirty[MAX_DISK / EMU_BLOCK / 8];
static bool flushing, flush_queued;         /* a flush waits for the host; processing waits for the flush */
static uint16_t flush_head;
static uint8_t *flush_status;

/* ---- rings ---- */
struct piece { uint8_t *at; uint64_t pa; uint32_t n; };
struct request { struct piece piece[PIECES]; unsigned in, all; uint64_t in_bytes, out_bytes; uint16_t head; };   /* in: pieces the device reads */

static void interrupt(struct device *d, uint32_t why) {
    d->interrupt |= why;
    gic_line(IRQ_VIRTIO + d->slot, d->interrupt != 0);
}
static void broken(struct device *d) {      /* the driver broke the rules: it has to start again */
    d->status |= NEEDS_RESET;
    if (d->status & DRIVER_OK) interrupt(d, 2);
}
/* The next request, or false when there is none. */
static bool take(struct device *d, struct queue *q, struct request *r) {
    if (!q->ready || !(d->status & DRIVER_OK) || (d->status & NEEDS_RESET)) return false;
    const uint8_t *avail = ram_at(q->avail, 4 + 2 * (uint64_t)q->num), *table = ram_at(q->desc, 16 * (uint64_t)q->num);
    if (!avail || !table) { broken(d); return false; }
    uint16_t waiting = (uint16_t)(*(const g16 *)(avail + 2) - q->seen);
    if (!waiting) return false;
    if (waiting > q->num) { broken(d); return false; }
    uint16_t i = *(const g16 *)(avail + 4 + 2 * (q->seen % q->num));
    r->head = i;
    r->in = r->all = 0;
    r->in_bytes = r->out_bytes = 0;
    for (;;) {
        if (i >= q->num || r->all == PIECES) { broken(d); return false; }
        const uint8_t *e = table + 16 * (size_t)i;
        uint64_t pa = *(const g64 *)e;
        uint32_t n = *(const g32 *)(e + 8);
        uint16_t flags = *(const g16 *)(e + 12);
        uint8_t *at = ram_at(pa, n);
        if (!at || (flags & 4)) { broken(d); return false; }
        if (flags & 2) r->out_bytes += n;
        else if (r->in != r->all) { broken(d); return false; }      /* what the device reads comes first */
        else { r->in++; r->in_bytes += n; }
        r->piece[r->all++] = (struct piece){ at, pa, n };
        if (!(flags & 1)) break;
        i = *(const g16 *)(e + 14);
    }
    q->seen++;
    return true;
}
static void finish(struct device *d, struct queue *q, uint16_t head, uint32_t written) {
    uint8_t *used = ram_at(q->used, 4 + 8 * (uint64_t)q->num);
    const uint8_t *avail = ram_at(q->avail, 4);
    if (!used || !avail || !q->ready) { broken(d); return; }
    ram_changed(q->used, 4 + 8 * (uint64_t)q->num);
    uint16_t idx = *(g16 *)(used + 2);
    *(g32 *)(used + 4 + 8 * (idx % q->num)) = head;
    *(g32 *)(used + 8 + 8 * (idx % q->num)) = written;
    *(g16 *)(used + 2) = (uint16_t)(idx + 1);
    if (!(*(const g16 *)avail & 1)) interrupt(d, 1);
}
/* Copy between a buffer and a part of what the device reads (out false) or writes (out true). */
static void copy(struct request *r, bool out, uint64_t skip, uint8_t *buffer, uint64_t n) {
    for (unsigned i = out ? r->in : 0; n && i < (out ? r->all : r->in); i++) {
        struct piece *p = &r->piece[i];
        if (skip >= p->n) { skip -= p->n; continue; }
        uint64_t part = p->n - skip;
        if (part > n) part = n;
        if (out) { ram_changed(p->pa + skip, part); memcpy(p->at + skip, buffer, (size_t)part); }
        else memcpy(buffer, p->at + skip, (size_t)part);
        buffer += part;
        n -= part;
        skip = 0;
    }
}

/* ---- disk ---- */
bool emu_disk_dirty(uint64_t block) { return block < MAX_DISK / EMU_BLOCK && dirty[block / 8] >> block % 8 & 1; }
void emu_disk_changed(uint64_t block) { if (block < MAX_DISK / EMU_BLOCK) dirty[block / 8] |= (uint8_t)(1u << block % 8); }
void emu_disk_clean(uint64_t block) { if (block < MAX_DISK / EMU_BLOCK) dirty[block / 8] &= (uint8_t)~(1u << block % 8); }
static void disk_queue(struct device *d) {
    static struct request r;
    while (!flushing && take(d, &d->queue[0], &r)) {
        struct { uint32_t type, reserved; uint64_t sector; } head = { 0 };
        if (r.in_bytes < 16 || r.out_bytes < 1) { broken(d); return; }
        copy(&r, false, 0, (uint8_t *)&head, 16);
        uint64_t to_disk = r.in_bytes - 16, from_disk = r.out_bytes - 1, n = head.type == 0 ? from_disk : to_disk;
        bool fits = !(n % 512) && head.sector <= disk_size / 512 && n <= disk_size - head.sector * 512;
        uint8_t status = 0;                 /* 0 done, 1 error, 2 not supported */
        uint32_t written = 1;
        switch (head.type) {
        case 0:
            if (!fits) { status = 1; break; }
            copy(&r, true, 0, disk + head.sector * 512, n);
            written += (uint32_t)n;
            break;
        case 1:
            if (!fits || disk_read_only) { status = 1; break; }
            copy(&r, false, 16, disk + head.sector * 512, n);
            for (uint64_t b = head.sector * 512 / EMU_BLOCK; n && b <= (head.sector * 512 + n - 1) / EMU_BLOCK; b++) dirty[b / 8] |= (uint8_t)(1u << b % 8);
            break;
        case 4: {                           /* the answer comes from emu_disk_flushed */
            struct piece *last = &r.piece[r.all - 1];
            while (!last->n) last--;        /* there is one, because out_bytes is not 0 */
            flush_status = last->at + last->n - 1;
            flush_head = r.head;
            flushing = flush_queued = true;
            host_disk_flush();
            continue;
        }
        case 8: {
            uint8_t name[20] = "se-openos-web";
            copy(&r, true, 0, name, from_disk < 20 ? from_disk : 20);
            written += from_disk < 20 ? (uint32_t)from_disk : 20;
            break;
        }
        default: status = 2;
        }
        copy(&r, true, r.out_bytes - 1, &status, 1);
        finish(d, &d->queue[0], r.head, status ? 1 : written);
    }
}
void emu_disk_flushed(bool ok) {
    if (!flushing) return;
    flushing = false;
    if (flush_queued) {                     /* unless the device was reset meanwhile */
        flush_queued = false;
        ram_changed((uint64_t)(flush_status - ram) + RAM_BASE, 1);
        *flush_status = !ok;
        finish(disk_device, &disk_device->queue[0], flush_head, 1);
    }
    disk_queue(disk_device);
}

/* ---- random numbers ---- */
static void random_queue(struct device *d) {
    static struct request r;
    while (take(d, &d->queue[0], &r)) {
        uint8_t buffer[256];
        uint64_t n = r.out_bytes < 65536 ? r.out_bytes : 65536;     /* fewer than asked for is allowed */
        for (uint64_t at = 0; at < n; at += sizeof buffer) {
            uint32_t part = n - at < sizeof buffer ? (uint32_t)(n - at) : (uint32_t)sizeof buffer;
            host_random(buffer, part);
            copy(&r, true, at, buffer, part);
        }
        finish(d, &d->queue[0], r.head, (uint32_t)n);
    }
}

/* ---- keyboard and tablet ---- */
enum { EV_SYN = 0, EV_KEY = 1, EV_ABS = 3, BUTTON_LEFT = 0x110 };
static void input_queue(struct device *d) {
    static struct request r;
    while (d->first != d->end) {
        if (!take(d, &d->queue[0], &r)) return;
        if (r.out_bytes < 8) { broken(d); return; }
        copy(&r, true, 0, (uint8_t *)&d->event[d->first++ % EVENTS], 8);
        finish(d, &d->queue[0], r.head, 8);
    }
}
static void status_queue(struct device *d) {        /* lights of the keyboard: there are none */
    static struct request r;
    while (take(d, &d->queue[1], &r)) finish(d, &d->queue[1], r.head, 0);
}
static bool room(const struct device *d, unsigned n) { return d && EVENTS - (d->end - d->first) >= n; }
static void push(struct device *d, uint16_t type, uint16_t code, uint32_t value) {
    d->event[d->end++ % EVENTS] = (struct event){ type, code, value };
}
void emu_key(unsigned code, bool down) {
    if (!code || code > 247 || !room(keyboard, 2)) return;
    push(keyboard, EV_KEY, (uint16_t)code, down);
    push(keyboard, EV_SYN, 0, 0);
    input_queue(keyboard);
}
void emu_pointer(unsigned x, unsigned y, bool down) {
    static bool was;
    struct device *d = tablet;
    /* When the guest is slow, only the last place of a movement matters. A press must never be lost. */
    if (d && d->end - d->first >= 3 && down == was && (d->end - d->first) % 3 == 0) {
        struct event *e = &d->event[(d->end - 3) % EVENTS], *f = &d->event[(d->end - 2) % EVENTS];
        if (e->type == EV_ABS && f->type == EV_ABS) { e->value = x & 0x7fff; f->value = y & 0x7fff; return; }
    }
    if (!room(d, down != was ? 4 : 64)) return;
    push(d, EV_ABS, 0, x & 0x7fff);
    push(d, EV_ABS, 1, y & 0x7fff);
    if (down != was) push(d, EV_KEY, BUTTON_LEFT, down);
    push(d, EV_SYN, 0, 0);
    was = down;
    input_queue(d);
}
static uint8_t input_answer(const struct device *d, uint8_t out[128]) {     /* returns its size */
    memset(out, 0, 128);
    const char *name = d->tablet ? "SE OpenOS touch" : "SE OpenOS keyboard";
    uint8_t n = 0;
    switch (d->select) {
    case 1: while (name[n]) { out[n] = (uint8_t)name[n]; n++; } return n;
    case 3: out[0] = 6; out[2] = 0x27; out[3] = 6; out[4] = d->tablet ? 3 : 1; out[6] = 1; return 8;    /* a virtual one */
    case 0x11:
        if (d->subsel == EV_KEY && !d->tablet) { for (int i = 0; i < 31; i++) out[i] = 0xff; return 31; }
        if (d->subsel == EV_KEY) { out[BUTTON_LEFT / 8] = 1 << BUTTON_LEFT % 8; return BUTTON_LEFT / 8 + 1; }
        if (d->subsel == EV_ABS && d->tablet) { out[0] = 3; return 1; }
        return 0;
    case 0x12:
        if (!d->tablet || d->subsel > 1) return 0;
        out[4] = 0xff;                      /* from 0 to 0x7fff */
        out[5] = 0x7f;
        return 20;
    }
    return 0;
}

/* ---- registers ---- */
static uint8_t config_byte(const struct device *d, uint32_t at) {
    if (d->id == ID_BLOCK) return at < 8 ? (uint8_t)(disk_size / 512 >> 8 * at) : 0;
    if (d->id != ID_INPUT) return 0;
    uint8_t out[128], n = input_answer(d, out);
    return at == 0 ? d->select : at == 1 ? d->subsel : at == 2 ? n : at >= 8 && at < 136 ? out[at - 8] : 0;
}
static void reset(struct device *d) {
    d->status = d->interrupt = d->features_sel = d->driver_sel = d->queue_sel = 0;
    d->accepted = 0;
    d->first = d->end = 0;
    memset(d->queue, 0, sizeof d->queue);
    if (d == disk_device) flush_queued = false;
    gic_line(IRQ_VIRTIO + d->slot, false);
}
uint32_t virtio_read(uint32_t offset, unsigned size) {
    struct device *d = in_slot[offset / 0x200 % SLOTS];
    offset &= 0x1ff;
    if (offset >= 0x100) {
        uint32_t v = 0;
        for (unsigned i = 0; d && i < size; i++) v |= (uint32_t)config_byte(d, offset - 0x100 + i) << 8 * i;
        return v;
    }
    if (size != 4) return 0;
    switch (offset) {
    case 0x00: return 0x74726976;
    case 0x04: return 2;
    case 0x08: return d ? d->id : 0;
    case 0x0c: return 0x4f455353;
    }
    if (!d) return 0;
    struct queue *q = d->queue_sel < d->queues ? &d->queue[d->queue_sel] : NULL;
    switch (offset) {
    case 0x10: return d->features_sel > 1 ? 0 : (uint32_t)(d->offered >> 32 * d->features_sel);
    case 0x34: return q ? QUEUE_MAX : 0;
    case 0x44: return q && q->ready;
    case 0x60: return d->interrupt;
    case 0x70: return d->status;
    case 0xb0: case 0xb4: return ~0u;       /* no shared memory */
    }
    return 0;
}
void virtio_write(uint32_t offset, unsigned size, uint32_t v) {
    struct device *d = in_slot[offset / 0x200 % SLOTS];
    offset &= 0x1ff;
    if (!d) return;
    if (offset >= 0x100) {
        for (unsigned i = 0; d->id == ID_INPUT && i < size; i++, v >>= 8) {
            if (offset - 0x100 + i == 0) d->select = (uint8_t)v;
            if (offset - 0x100 + i == 1) d->subsel = (uint8_t)v;
        }
        return;
    }
    if (size != 4) return;
    struct queue *q = d->queue_sel < d->queues ? &d->queue[d->queue_sel] : NULL;
    uint64_t *address = !q ? NULL : (offset & ~4u) == 0x80 ? &q->desc : (offset & ~4u) == 0x90 ? &q->avail : (offset & ~4u) == 0xa0 ? &q->used : NULL;
    if (address) {
        if (q->ready) return;
        *address = offset & 4 ? (*address & 0xffffffffu) | (uint64_t)v << 32 : (*address & ~0xffffffffull) | v;
        return;
    }
    switch (offset) {
    case 0x14: d->features_sel = v; break;
    case 0x20:
        if (d->status & FEATURES_OK || d->driver_sel > 1) break;
        d->accepted = d->driver_sel ? (d->accepted & 0xffffffffu) | (uint64_t)v << 32 : (d->accepted & ~0xffffffffull) | v;
        break;
    case 0x24: d->driver_sel = v; break;
    case 0x30: d->queue_sel = v; break;
    case 0x38: if (q && !q->ready && v && v <= QUEUE_MAX && !(v & (v - 1))) q->num = v; break;
    case 0x44:
        if (!q) break;
        /* The rings must be aligned and lie in memory. take() and finish() look again, because this guards nothing by itself. */
        q->ready = (v & 1) && q->num && !(q->desc & 15) && !(q->avail & 1) && !(q->used & 3) && ram_at(q->desc, 16 * (uint64_t)q->num) &&
                   ram_at(q->avail, 4 + 2 * (uint64_t)q->num) && ram_at(q->used, 4 + 8 * (uint64_t)q->num);
        q->seen = 0;
        break;
    case 0x50:
        if (v >= d->queues) break;
        if (d->id == ID_BLOCK) disk_queue(d);
        else if (d->id == ID_RANDOM) random_queue(d);
        else if (v) status_queue(d);
        else input_queue(d);
        break;
    case 0x64: d->interrupt &= ~v; gic_line(IRQ_VIRTIO + d->slot, d->interrupt != 0); break;
    case 0x70:
        if (!v) { reset(d); break; }
        if (v & FEATURES_OK && (d->accepted & ~d->offered || !(d->accepted & F_VERSION_1))) v &= ~(uint32_t)FEATURES_OK;
        d->status = (d->status & NEEDS_RESET) | (v & 0xff);
        if (d->id == ID_INPUT) input_queue(d);
        break;
    }
}
static struct device *place(unsigned n, uint32_t id, unsigned queues) {    /* the first one gets the last slot, as in QEMU */
    struct device *d = &devices[n];
    d->id = id;
    d->queues = queues;
    d->offered = F_VERSION_1;
    d->slot = SLOTS - 1 - n;
    in_slot[d->slot] = d;
    return d;
}
void virtio_reset_all(const struct emu_config *config) {
    unsigned n = 0;
    memset(devices, 0, sizeof devices);
    memset(in_slot, 0, sizeof in_slot);
    memset(dirty, 0, sizeof dirty);
    flushing = flush_queued = false;
    disk_device = keyboard = tablet = NULL;
    if (config->disk) {
        disk = config->disk;
        disk_size = config->disk_size;
        disk_read_only = config->disk_read_only;
        disk_device = place(n++, ID_BLOCK, 1);
        disk_device->offered |= 1ull << 9 | (uint64_t)disk_read_only << 5;     /* can flush */
    }
    if (config->keyboard) keyboard = place(n++, ID_INPUT, 2);
    if (config->tablet) { tablet = place(n++, ID_INPUT, 2); tablet->tablet = true; }
    if (config->random) place(n++, ID_RANDOM, 1);
}
