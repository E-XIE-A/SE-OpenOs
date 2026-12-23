/* Virtio-mmio transport: finding devices, feature negotiation and split queues. */
#include "virtio.h"

#define VIRTIO_PA    0x0a000000UL           /* 32 slots of 0x200 bytes: exactly one 16 KiB page */
#define VIRTIO_SLOTS 32
#define REG(d, off)  mmio32((d)->regs + (off))
enum { MAGIC = 0x00, VERSION = 0x04, DEVICE_ID = 0x08, DEV_FEATURES = 0x10, DEV_FEATURES_SEL = 0x14,
       DRV_FEATURES = 0x20, DRV_FEATURES_SEL = 0x24, QUEUE_SEL = 0x30, QUEUE_NUM_MAX = 0x34, QUEUE_NUM = 0x38,
       QUEUE_READY = 0x44, QUEUE_NOTIFY = 0x50, INTERRUPT_STATUS = 0x60, INTERRUPT_ACK = 0x64, STATUS = 0x70, QUEUE_DESC = 0x80, QUEUE_AVAIL = 0x90, QUEUE_USED = 0xa0 };
enum { ACKNOWLEDGE = 1, DRIVER = 2, DRIVER_OK = 4, FEATURES_OK = 8 };
#define F_VERSION_1 (1UL << 32)

struct desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
struct avail { uint16_t flags, idx, ring[VIRTQ_MAX]; };
struct used { uint16_t flags, idx; struct { uint32_t id, len; } ring[VIRTQ_MAX]; };
#define DESC(q)  ((volatile struct desc *)(q)->page)
#define AVAIL(q) ((volatile struct avail *)((q)->page + 4096))
#define USED(q)  ((volatile struct used *)((q)->page + 8192))
#define barrier() __asm__ volatile("dsb sy" ::: "memory")

bool virtio_find(uint32_t device_id, int nth, struct virtio_dev *out) {
    if (!vmm_mapped(P2V(VIRTIO_PA))) vmm_map(P2V(VIRTIO_PA), VM_DEVICE);
    for (int i = 0; i < VIRTIO_SLOTS; i++) {
        struct virtio_dev d = { P2V(VIRTIO_PA) + (uint64_t)i * 0x200, i };
        if (REG(&d, MAGIC) != 0x74726976 || REG(&d, DEVICE_ID) != device_id) continue;
        if (REG(&d, VERSION) != 2) { kprintf("virtio slot %d: old interface, ignored\n", i); continue; }
        if (nth--) continue;
        *out = d;
        return true;
    }
    return false;
}
void virtio_reset(struct virtio_dev *d) {
    REG(d, STATUS) = 0;
    barrier();
    for (int i = 0; i < 1000 && REG(d, STATUS); i++) thread_yield();
}
bool virtio_start(struct virtio_dev *d, uint64_t want, uint64_t *got) {
    virtio_reset(d);
    REG(d, STATUS) = ACKNOWLEDGE;
    REG(d, STATUS) = ACKNOWLEDGE | DRIVER;
    REG(d, DEV_FEATURES_SEL) = 0;
    uint64_t offered = REG(d, DEV_FEATURES);
    REG(d, DEV_FEATURES_SEL) = 1;
    offered |= (uint64_t)REG(d, DEV_FEATURES) << 32;
    *got = offered & (want | F_VERSION_1);
    if (!(*got & F_VERSION_1)) return false;
    REG(d, DRV_FEATURES_SEL) = 0;
    REG(d, DRV_FEATURES) = (uint32_t)*got;
    REG(d, DRV_FEATURES_SEL) = 1;
    REG(d, DRV_FEATURES) = (uint32_t)(*got >> 32);
    REG(d, STATUS) = ACKNOWLEDGE | DRIVER | FEATURES_OK;
    return REG(d, STATUS) & FEATURES_OK;
}
void virtio_ready(struct virtio_dev *d) { REG(d, STATUS) = ACKNOWLEDGE | DRIVER | FEATURES_OK | DRIVER_OK; }

void virtq_setup(struct virtq *q, uint64_t page, uint16_t num) {
    memset(q, 0, sizeof *q);
    q->page = page;
    q->num = num;
    AVAIL(q)->flags = 1;                    /* no interrupts: we poll */
}
static void put64(struct virtio_dev *d, uint32_t reg, uint64_t kernel_address) {
    REG(d, reg) = (uint32_t)V2P(kernel_address);
    REG(d, reg + 4) = (uint32_t)(V2P(kernel_address) >> 32);
}
bool virtio_queue_init(struct virtio_dev *d, uint32_t index, uint16_t num, struct virtq *q) {
    REG(d, QUEUE_SEL) = index;
    uint32_t max = REG(d, QUEUE_NUM_MAX);
    if (REG(d, QUEUE_READY) || !max) return false;
    if (num > max) num = (uint16_t)max;
    if (num > VIRTQ_MAX) num = VIRTQ_MAX;
    while (num & (num - 1)) num &= (uint16_t)(num - 1);     /* round down to a power of two */
    uint64_t page = num ? pmm_alloc() : 0;
    if (!page) return false;
    virtq_setup(q, P2V(page), num);
    q->regs = d->regs;
    q->index = index;
    REG(d, QUEUE_NUM) = num;
    put64(d, QUEUE_DESC, q->page);
    put64(d, QUEUE_AVAIL, q->page + 4096);
    put64(d, QUEUE_USED, q->page + 8192);
    barrier();
    REG(d, QUEUE_READY) = 1;
    return true;
}

int virtq_add(struct virtq *q, const struct virtq_seg *seg, int count) {
    uint8_t slot[8];
    int found = 0;
    if (count < 1 || count > (int)sizeof slot) return -1;
    for (int i = 0; i < q->num && found < count; i++) if (!q->busy[i]) slot[found++] = (uint8_t)i;
    if (found < count) return -1;
    q->chain[slot[0]] = (uint8_t)count;
    q->room[slot[0]] = 0;
    for (int i = 0; i < count; i++) {
        volatile struct desc *d = &DESC(q)[slot[i]];
        q->busy[slot[i]] = true;
        q->next[slot[i]] = i + 1 < count ? slot[i + 1] : 0;
        if (seg[i].device_writes) q->room[slot[0]] += seg[i].len;
        d->addr = V2P((uintptr_t)seg[i].addr);
        d->len = seg[i].len;
        d->flags = (uint16_t)((i + 1 < count ? 1 : 0) | (seg[i].device_writes ? 2 : 0));
        d->next = q->next[slot[i]];
    }
    AVAIL(q)->ring[q->avail % q->num] = slot[0];
    barrier();
    AVAIL(q)->idx = ++q->avail;
    barrier();
    return slot[0];
}
void virtq_interrupts(struct virtq *q, bool on) { AVAIL(q)->flags = on ? 0 : 1; barrier(); }
bool virtq_waiting(struct virtq *q) { return USED(q)->idx != q->seen; }
uint32_t virtio_irq(const struct virtio_dev *d) { return 48 + (uint32_t)d->slot; }
void virtio_quiet(struct virtio_dev *d) { REG(d, INTERRUPT_ACK) = REG(d, INTERRUPT_STATUS); }
void virtq_notify(struct virtq *q) { mmio32(q->regs + QUEUE_NOTIFY) = q->index; }

enum virtq_result virtq_poll(struct virtq *q, uint32_t *id, uint32_t *len) {
    uint16_t ready = (uint16_t)(USED(q)->idx - q->seen);
    if (!ready) return VIRTQ_EMPTY;
    if (ready > q->num) return VIRTQ_BROKEN;
    barrier();
    uint32_t i = USED(q)->ring[q->seen % q->num].id, n = USED(q)->ring[q->seen % q->num].len;
    if (i >= q->num || !q->chain[i] || n > q->room[i]) return VIRTQ_BROKEN;
    /* Follow our own record of the chain, not the shared copy the device could change. */
    for (uint32_t d = i, left = q->chain[i]; left; left--, d = q->next[d]) q->busy[d] = false;
    q->chain[i] = 0;
    q->seen++;
    *id = i;
    *len = n;
    return VIRTQ_DONE;
}
