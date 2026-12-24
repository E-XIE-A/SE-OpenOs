/* Virtio network driver and the network thread, the only place where packets are handled.
 * The thread sleeps until the device interrupts, a program has data to send, or a timer is due. */
#include "net.h"
#include "virtio.h"

#define F_MAC      (1UL << 5)
#define VNET_HEAD  12u                      /* always zero: no offload features are used */
#define BUFFER     2048u
#define PER_PAGE   (PAGE_SIZE / BUFFER)
#define RX_BUFFERS 64u
#define TX_BUFFERS 64u
#define BATCH      32                       /* packets before other threads get a turn */
_Static_assert(VNET_HEAD + NET_FRAME_MAX <= BUFFER, "a frame must fit");

static struct virtio_dev dev;
static struct virtq rx, tx;
static uint8_t *rx_buffer[RX_BUFFERS], *tx_buffer[TX_BUFFERS];
static uint8_t rx_of[VIRTQ_MAX], tx_of[VIRTQ_MAX];     /* request id -> buffer */
static bool tx_busy[TX_BUFFERS];
static unsigned tx_free;
static bool working, kicked;
static uint8_t frame[NET_FRAME_MAX];        /* our copy: the device cannot change it while we read */

uint64_t net_now(void) { return ticks() * (1000 / TICK_HZ); }
void net_wake(const void *channel) { thread_wake(channel); }
void net_kick(void) { kicked = true; thread_wake(&kicked); }

static void broken(void) {
    uint64_t flags = irq_save();
    working = net_if.device = false;
    virtio_reset(&dev);                     /* it must not write to our buffers later */
    net_if.addr = 0;
    net_dhcp_start();                       /* without a device: stops asking */
    net_tcp_address_lost();
    irq_restore(flags);
    kprintf("network: the device broke the protocol, network turned off\n");
}
static bool give(uint8_t buffer) {
    struct virtq_seg seg = { rx_buffer[buffer], BUFFER, true };
    int id = virtq_add(&rx, &seg, 1);
    if (id >= 0) rx_of[id] = buffer;
    return id >= 0;
}
static bool collect_sent(void) {            /* false: broken */
    /* Programs send from their own threads, so a switch in the middle of this would mix up the queue. */
    if (!(read_sysreg(daif) & 0x80)) panic("the send queue was used with interrupts on");
    uint32_t id, n;
    enum virtq_result r;
    while ((r = virtq_poll(&tx, &id, &n)) == VIRTQ_DONE) { tx_busy[tx_of[id]] = false; tx_free++; }
    return r == VIRTQ_EMPTY;
}
bool net_dev_room(void) {
    if (tx_free < 8) collect_sent();
    return !working || tx_free >= 8;        /* without a device nothing waits: it is dropped */
}
bool net_dev_send(const uint8_t *data, size_t n) {
    if (!working || n > NET_FRAME_MAX) return false;
    collect_sent();                         /* a broken device is noticed by the thread */
    unsigned i = 0;
    while (i < TX_BUFFERS && tx_busy[i]) i++;
    if (i == TX_BUFFERS) { net_count.dropped++; return false; }
    memset(tx_buffer[i], 0, VNET_HEAD);
    memcpy(tx_buffer[i] + VNET_HEAD, data, n);
    struct virtq_seg seg = { tx_buffer[i], VNET_HEAD + (uint32_t)n, false };
    int id = virtq_add(&tx, &seg, 1);
    if (id < 0) { net_count.dropped++; return false; }
    tx_of[id] = (uint8_t)i;
    tx_busy[i] = true;
    tx_free--;
    virtq_notify(&tx);
    net_count.frames_out++;
    net_count.bytes_out += n;
    return true;
}
static void interrupt(void) {
    virtio_quiet(&dev);
    if (working) virtq_interrupts(&rx, false);      /* none until the thread has caught up */
    net_kick();
}
/* One received frame. Interrupts are masked for this one only. */
static bool receive_one(void) {
    uint64_t flags = irq_save();
    uint32_t id, n;
    enum virtq_result r = working ? virtq_poll(&rx, &id, &n) : VIRTQ_EMPTY;
    if (r == VIRTQ_DONE) {
        uint8_t b = rx_of[id];
        size_t length = n > VNET_HEAD ? n - VNET_HEAD : 0;
        if (length > sizeof frame) length = 0;
        memcpy(frame, rx_buffer[b] + VNET_HEAD, length);
        if (give(b)) virtq_notify(&rx);
        net_eth_input(frame, length);
    }
    bool good = r != VIRTQ_BROKEN && (!working || collect_sent());
    irq_restore(flags);
    if (!good) broken();
    return good && r == VIRTQ_DONE;
}
static void net_thread(void *arg) {
    (void)arg;
    for (;;) {
        kicked = false;                     /* anything that happens from here on is noticed below */
        int done = 0;
        for (int i = 0; i < BATCH; i++) {
            bool any = receive_one();
            uint64_t flags = irq_save();
            any |= net_loop_step();
            irq_restore(flags);
            if (!any) break;
            done++;
        }
        uint64_t flags = irq_save(), now = net_now();
        bool all_sent = net_tcp_output();
        uint64_t next = net_arp_timers(now);
        next = net_min(next, net_dhcp_timers(now));
        next = net_min(next, net_dns_timers(now));
        next = net_min(next, net_tcp_timers(now));
        if (!all_sent) next = net_min(next, now + 10);
        if (!done && !kicked) {
            if (working) virtq_interrupts(&rx, true);
            if (!working || !virtq_waiting(&rx))    /* or did one arrive just before that? */
                thread_block_until(&kicked, next == NET_NEVER ? 0 : (next + 9) / (1000 / TICK_HZ));
        } else thread_yield();
        irq_restore(flags);
    }
}
static bool buffers(uint8_t **list, unsigned count) {
    for (unsigned i = 0; i < count; i++) {
        uint64_t pa = i % PER_PAGE ? 0 : pmm_alloc();
        if (!(i % PER_PAGE) && !pa) return false;
        list[i] = pa ? (uint8_t *)P2V(pa) : list[i - 1] + BUFFER;
    }
    return true;
}
static bool device_init(void) {
    uint64_t features;
    if (!virtio_find(VIRTIO_ID_NET, 0, &dev)) return false;
    if (!virtio_start(&dev, F_MAC, &features) || !virtio_queue_init(&dev, 0, RX_BUFFERS, &rx) || !virtio_queue_init(&dev, 1, TX_BUFFERS, &tx) ||
        !buffers(rx_buffer, RX_BUFFERS) || !buffers(tx_buffer, TX_BUFFERS)) {
        virtio_reset(&dev);
        kprintf("network: the device could not be started\n");
        return false;
    }
    uint64_t random = net_random();
    for (unsigned i = 0; i < 6; i++)
        net_if.mac[i] = features & F_MAC ? *(volatile uint8_t *)(uintptr_t)(dev.regs + VIRTIO_CONFIG + i) : (uint8_t)(random >> 8 * i);
    if (!(features & F_MAC) || (net_if.mac[0] & 1)) net_if.mac[0] = (uint8_t)((net_if.mac[0] & 0xfc) | 2);  /* our own invention */
    tx_free = tx.num < TX_BUFFERS ? tx.num : TX_BUFFERS;
    for (unsigned i = 0; i < rx.num && i < RX_BUFFERS; i++) give((uint8_t)i);
    irq_attach(virtio_irq(&dev), interrupt);
    virtio_ready(&dev);
    virtq_notify(&rx);
    return true;
}
void net_init(void) {
    working = net_if.device = device_init();
    if (working) {
        kprintf("[ok] network: %02x:%02x:%02x:%02x:%02x:%02x, asking for an address\n", net_if.mac[0], net_if.mac[1], net_if.mac[2], net_if.mac[3], net_if.mac[4], net_if.mac[5]);
        uint64_t flags = irq_save();
        net_dhcp_start();
        irq_restore(flags);
    } else kprintf("[--] no network device; only connections inside this machine\n");
    if (thread_create("network", net_thread, NULL) < 0) panic("cannot start the network thread");
}
