/* Random numbers: ChaCha20 (RFC 8439) with a new key after every request, so numbers that were
 * already handed out cannot be worked out again from a later state.
 *
 * The seed is strong only if a virtio entropy device answered. Without one it is made from the
 * device tree (where QEMU puts a random seed of its own, which we use but cannot check) and from
 * the clock. That is marked WEAK everywhere: do not make keys with it. */
#include "perm.h"
#include "perm_crypto.h"
#include "virtio.h"

#define VIRTIO_ID_RANDOM 4u
#define SEED 64u
uint64_t __stack_chk_guard = 0x5e0be25ec0de0000UL;     /* replaced as soon as there are random numbers */
static uint8_t key[32];
static uint64_t requests;
static bool strong;

void perm_random_mix(const void *data, size_t n) {      /* can only add uncertainty, never remove it */
    struct perm_sha256 c;
    uint64_t flags = irq_save();
    perm_sha256_init(&c);
    perm_sha256_add(&c, "mix", 3);
    perm_sha256_add(&c, key, sizeof key);
    perm_sha256_add(&c, data, n);
    perm_sha256_end(&c, key);
    memset(&c, 0, sizeof c);
    irq_restore(flags);
}
void perm_random(void *out, size_t n) {
    uint8_t block[64], old[32], nonce[12] = { 0 }, *to = out;
    uint64_t flags = irq_save(), now = read_sysreg(cntvct_el0);
    requests++;
    memcpy(nonce, &now, 8);
    memcpy(nonce + 8, &requests, 4);
    memcpy(old, key, sizeof old);
    perm_chacha20_block(old, 0, nonce, block);
    memcpy(key, block, sizeof key);                     /* the first half is only ever the next key */
    irq_restore(flags);
    for (uint32_t counter = 1, at = 32; n; n--) {
        if (at == sizeof block) { perm_chacha20_block(old, counter++, nonce, block); at = 0; }
        *to++ = block[at++];
    }
    memset(old, 0, sizeof old);
    memset(block, 0, sizeof block);
    __asm__ volatile("" :: "r"(old), "r"(block) : "memory");    /* keep the two memsets */
}
uint64_t perm_random64(void) {
    uint64_t v;
    perm_random(&v, sizeof v);
    return v;
}
bool perm_random_strong(void) { return strong; }
bool perm_random_key_changes(void) {     /* tests only */
    uint8_t before[32];
    int equal = 0;
    memcpy(before, key, sizeof before);
    perm_random64();
    for (int i = 0; i < 32; i++) equal += before[i] == key[i];
    return equal < 8;
}

/* Before the timer runs, so the waiting is limited by the counter. */
static bool read_device(uint8_t seed[SEED]) {
    static uint8_t bytes[SEED] __attribute__((aligned(16)));
    struct virtio_dev dev;
    struct virtq queue;
    uint64_t features;
    uint32_t have = 0, id, len;
    if (!virtio_find(VIRTIO_ID_RANDOM, 0, &dev)) return false;
    if (!virtio_start(&dev, 0, &features) || !virtio_queue_init(&dev, 0, 2, &queue)) { virtio_reset(&dev); return false; }
    virtio_ready(&dev);
    uint64_t start = read_sysreg(cntvct_el0), limit = 2 * read_sysreg(cntfrq_el0);
    while (have < SEED) {
        struct virtq_seg seg = { bytes, SEED - have, true };
        enum virtq_result r = VIRTQ_BROKEN;
        if (virtq_add(&queue, &seg, 1) >= 0) {
            virtq_notify(&queue);
            while ((r = virtq_poll(&queue, &id, &len)) == VIRTQ_EMPTY && read_sysreg(cntvct_el0) - start < limit) { }
        }
        if (r != VIRTQ_DONE || !len) break;             /* broken, too slow, or nothing to give */
        memcpy(seed + have, bytes, len);
        have += len;
    }
    virtio_reset(&dev);                                 /* it stops using the queue and the buffer */
    pmm_free(V2P(queue.page));
    memset(bytes, 0, sizeof bytes);
    bool plausible = false;                             /* a device that always answers the same byte is broken */
    for (uint32_t i = 1; i < SEED; i++) plausible = plausible || seed[i] != seed[0];
    return have == SEED && plausible;
}
/* QEMU's device tree is some KiB of text in an area of 1 MiB. The rest is empty and would only take time. */
static size_t text_of(const uint32_t *tree, size_t size) {
    size_t nodes = (size_t)__builtin_bswap32(tree[2]) + __builtin_bswap32(tree[9]), names = (size_t)__builtin_bswap32(tree[3]) + __builtin_bswap32(tree[8]);
    size_t end = nodes > names ? nodes : names;
    return end < 40 || end > size ? size : end;
}
void perm_random_init(const void *device_tree, size_t size) {
    uint64_t sample[33];
    uint8_t seed[SEED];
    perm_random_mix(device_tree, text_of(device_tree, size));
    for (int i = 0; i < 32; i++) {
        for (uint64_t n = read_sysreg(cntvct_el0) & 63; n; n--) __asm__ volatile("");
        sample[i] = read_sysreg(cntvct_el0);
    }
    sample[32] = read_sysreg(cntpct_el0);
    perm_random_mix(sample, sizeof sample);
    strong = read_device(seed);
    if (strong) perm_random_mix(seed, sizeof seed);
    memset(seed, 0, sizeof seed);
    if (strong) kprintf("[ok] random numbers: seeded by the entropy device\n");
    else kprintf("[!!] random numbers: WEAK seed (no entropy device); do not use them for keys\n");
}
