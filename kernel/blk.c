/* Virtio block driver. Polls for completion, so it needs a running timer and thread context. */
#include "blk.h"
#include "virtio.h"

#define F_READ_ONLY (1UL << 5)
#define F_FLUSH     (1UL << 9)
#define TIMEOUT     (10 * TICK_HZ)
enum { T_READ = 0, T_WRITE = 1, T_FLUSH = 4 };

static struct virtio_dev dev;
static struct virtq queue;
static bool working, read_only, can_flush;
static uint64_t sectors;
/* The device only ever sees these buffers, never a caller's memory. */
static struct { uint32_t type, reserved; uint64_t sector; } header __attribute__((aligned(16)));
static uint8_t data[SECTOR * BLK_MAX_SECTORS] __attribute__((aligned(16)));
static volatile uint8_t status;
int64_t blk_stop_after = -1;
uint64_t blk_written;

bool blk_init(void) {
    uint64_t features;
    working = false;
    if (!virtio_find(VIRTIO_ID_BLOCK, 0, &dev)) return false;
    if (!virtio_start(&dev, F_READ_ONLY | F_FLUSH, &features) || !virtio_queue_init(&dev, 0, 8, &queue)) {
        virtio_reset(&dev);
        kprintf("disk: the device could not be started\n");
        return false;
    }
    virtio_ready(&dev);
    read_only = features & F_READ_ONLY;
    can_flush = features & F_FLUSH;
    sectors = mmio32(dev.regs + VIRTIO_CONFIG) | (uint64_t)mmio32(dev.regs + VIRTIO_CONFIG + 4) << 32;
    working = sectors != 0;
    return working;
}
uint64_t blk_sectors(void) { return working ? sectors : 0; }
bool blk_read_only(void) { return read_only; }

static int fail(const char *why) {
    working = false;
    virtio_reset(&dev);                     /* it must not write to our buffers later */
    kprintf("disk: %s, disk turned off\n", why);
    return E_IO;
}
static int request(uint32_t type, uint64_t sector, uint32_t bytes) {
    header.type = type;
    header.reserved = 0;
    header.sector = sector;
    status = 0xff;
    struct virtq_seg seg[3];
    int n = 0;
    seg[n++] = (struct virtq_seg){ &header, sizeof header, false };
    if (bytes) seg[n++] = (struct virtq_seg){ data, bytes, type == T_READ };
    seg[n++] = (struct virtq_seg){ (const void *)(uintptr_t)&status, 1, true };
    int id = virtq_add(&queue, seg, n);
    if (id < 0) return fail("queue is full");
    virtq_notify(&queue);

    uint64_t start = ticks();
    uint32_t done, len;
    enum virtq_result r;
    while ((r = virtq_poll(&queue, &done, &len)) == VIRTQ_EMPTY) {
        uint64_t waited = ticks() - start;
        if (waited > TIMEOUT) return fail("no answer");
        if (waited < 2) thread_yield(); else thread_sleep(1);
    }
    if (r == VIRTQ_BROKEN || done != (uint32_t)id) return fail("the device broke the protocol");
    if (type == T_READ && status == 0 && len != bytes + 1) return fail("short read");
    return status == 0 ? 0 : E_IO;
}
static bool in_range(uint64_t sector, uint32_t count) {
    return working && count && count <= BLK_MAX_SECTORS && count <= sectors && sector <= sectors - count;
}
int blk_read(uint64_t sector, void *buf, uint32_t count) {
    if (!in_range(sector, count)) return E_IO;
    int rc = request(T_READ, sector, count * SECTOR);
    if (!rc) memcpy(buf, data, count * SECTOR);
    return rc;
}
int blk_write(uint64_t sector, const void *buf, uint32_t count) {
    if (!in_range(sector, count) || read_only) return E_IO;
    bool cut = blk_stop_after >= 0 && blk_stop_after < count;
    if (cut) count = (uint32_t)blk_stop_after;
    int rc = 0;
    if (count) {
        memcpy(data, buf, count * SECTOR);
        rc = request(T_WRITE, sector, count * SECTOR);
        blk_written += count;
    }
    if (cut) { kprintf("POWER CUT after %lu sectors\n", blk_written); power_off(); }
    if (blk_stop_after > 0) blk_stop_after -= count;
    return rc;
}
int blk_flush(void) {
    if (!working) return E_IO;
    return can_flush ? request(T_FLUSH, 0, 0) : 0;
}
