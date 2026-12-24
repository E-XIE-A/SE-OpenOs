/* QEMU fw_cfg: a small key/value store. Its only use here is to hand ramfb a framebuffer. */
#include "screen.h"

#define FWCFG         P2V(0x09020000UL)
#define DMA_ERROR     1u
#define DMA_READ      2u
#define DMA_SELECT    8u
#define DMA_WRITE     16u
#define KEY_SIGNATURE 0x00u
#define KEY_ID        0x01u
#define KEY_DIRECTORY 0x19u
#define MAX_FILES     1024u
#define be16(v)       __builtin_bswap16(v)
#define be32(v)       __builtin_bswap32(v)
#define be64(v)       __builtin_bswap64(v)

/* Everything the device reads or writes is big-endian and at a physical address. */
struct dma { uint32_t control, length; uint64_t address; };
struct file { uint32_t size; uint16_t select, reserved; char name[56]; };
struct ramfb { uint64_t address; uint32_t fourcc, flags, width, height, stride; } __attribute__((packed));
_Static_assert(sizeof(struct file) == 64 && sizeof(struct ramfb) == 28, "fixed by QEMU");

/* Select an entry (unless key is negative, which carries on in the current one) and move n bytes. */
static bool transfer(int key, void *buf, size_t n, uint32_t direction) {
    static volatile struct dma dma __attribute__((aligned(16)));
    dma.control = be32(direction | (key < 0 ? 0 : (uint32_t)key << 16 | DMA_SELECT));
    dma.length = be32((uint32_t)n);
    dma.address = be64(V2P(buf));
    __asm__ volatile("dsb sy" ::: "memory");
    uint64_t at = V2P(&dma);
    mmio32(FWCFG + 16) = be32((uint32_t)(at >> 32));
    mmio32(FWCFG + 20) = be32((uint32_t)at);                    /* starts the transfer */
    for (int i = 0; i < 1000000; i++) {
        uint32_t left = be32(dma.control);
        if (left & DMA_ERROR) return false;
        if (!left) { __asm__ volatile("dsb sy" ::: "memory"); return true; }
    }
    return false;
}

static int find_file(const char *name, size_t size) {
    static struct file entry;               /* static: the device writes to it */
    static uint32_t count;
    if (!transfer(KEY_DIRECTORY, &count, sizeof count, DMA_READ)) return -1;
    uint32_t n = be32(count);
    for (uint32_t i = 0; i < n && i < MAX_FILES; i++) {
        if (!transfer(-1, &entry, sizeof entry, DMA_READ)) return -1;
        entry.name[sizeof entry.name - 1] = '\0';
        if (streq(entry.name, name)) return be32(entry.size) == size ? be16(entry.select) : -1;
    }
    return -1;
}

bool ramfb_start(uint64_t fb_pa, unsigned w, unsigned h) {
    static char signature[4];
    static uint32_t id;
    static struct ramfb config;
    if (!vmm_mapped(FWCFG)) vmm_map(FWCFG, VM_DEVICE);
    if (!transfer(KEY_SIGNATURE, signature, 4, DMA_READ) || signature[0] != 'Q' || signature[1] != 'E' ||
        signature[2] != 'M' || signature[3] != 'U') return false;
    if (!transfer(KEY_ID, &id, 4, DMA_READ) || !(id & 2)) return false;     /* this one is little-endian */
    int key = find_file("etc/ramfb", sizeof config);
    if (key < 0) return false;
    if (!fb_pa) return true;                /* only asked whether there is a screen */
    config = (struct ramfb){ be64(fb_pa), be32(0x34325258u) /* XR24 */, 0, be32(w), be32(h), be32(w * 4) };
    return transfer(key, &config, sizeof config, DMA_WRITE);
}
