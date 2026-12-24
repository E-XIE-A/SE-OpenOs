/* Ethernet and ARP. An ARP answer counts only if we asked for it, so a stranger cannot fill or
 * change the table unasked. (Anyone on the same network can still win a race: ARP has no security.) */
#include "net.h"

enum { ARP_ENTRIES = 16, ARP_KEEP = 60000, ARP_REFRESH = 45000, ARP_AGAIN = 1000, ARP_TRIES = 3 };
enum arp_state { ARP_FREE, ARP_ASKING, ARP_KNOWN };
struct arp_entry {
    enum arp_state state;
    bool asked;                             /* an answer is expected */
    uint32_t addr;
    uint8_t mac[6];
    int tries;
    uint64_t next, expires;
    size_t held;                            /* one packet waits here for the answer */
    uint8_t frame[NET_FRAME_MAX];
};
static struct arp_entry arp[ARP_ENTRIES];
struct net_if net_if;
struct net_counters net_count;
uint8_t net_frame[NET_FRAME_MAX];
static const uint8_t everyone[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

static bool mac_equal(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < 6; i++) if (a[i] != b[i]) return false;
    return true;
}
static bool usable_mac(const uint8_t *m) { return !(m[0] & 1) && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]); }

static void arp_send(uint16_t kind, const uint8_t *to_mac, uint32_t to_addr) {
    uint8_t f[60];                          /* not net_frame: that may hold the packet that made us ask */
    memset(f, 0, sizeof f);
    memcpy(f, kind == 1 ? everyone : to_mac, 6);
    memcpy(f + 6, net_if.mac, 6);
    put16(f + 12, 0x0806);
    put16(f + 14, 1);
    put16(f + 16, 0x0800);
    f[18] = 6;
    f[19] = 4;
    put16(f + 20, kind);
    memcpy(f + 22, net_if.mac, 6);
    put32(f + 28, net_if.addr);
    if (kind != 1) memcpy(f + 32, to_mac, 6);
    put32(f + 38, to_addr);
    net_dev_send(f, sizeof f);
}
static struct arp_entry *arp_find(uint32_t addr) {
    for (int i = 0; i < ARP_ENTRIES; i++) if (arp[i].state != ARP_FREE && arp[i].addr == addr) return &arp[i];
    return NULL;
}
static struct arp_entry *arp_new(uint32_t addr) {
    struct arp_entry *e = NULL;             /* a free one, else the one that ends first; never the gateway */
    for (int i = 0; i < ARP_ENTRIES; i++) {
        struct arp_entry *a = &arp[i];
        if (a->state != ARP_FREE && a->addr == net_if.gateway) continue;
        if (!e || (e->state != ARP_FREE && (a->state == ARP_FREE || a->expires < e->expires))) e = a;
    }
    if (e->held) net_count.dropped++;
    e->state = ARP_ASKING;
    e->asked = true;
    e->addr = addr;
    e->tries = 1;
    e->held = 0;
    e->next = net_now() + ARP_AGAIN;
    e->expires = net_now() + ARP_AGAIN * ARP_TRIES;
    return e;
}
static bool send_to(uint8_t *frame, const uint8_t *mac, size_t n) {
    memcpy(frame, mac, 6);
    memcpy(frame + 6, net_if.mac, 6);
    put16(frame + 12, 0x0800);
    return net_dev_send(frame, n);
}
bool net_eth_send(uint32_t hop, size_t length) {
    size_t n = ETH_HEAD + length;
    if (!net_if.device) return false;
    if (hop == 0xffffffff || (net_if.mask && hop == (net_if.addr | ~net_if.mask))) return send_to(net_frame, everyone, n);
    struct arp_entry *e = arp_find(hop);
    uint64_t now = net_now();
    if (e && e->state == ARP_KNOWN && now < e->expires) {
        if (now >= e->next) { e->asked = true; e->next = now + ARP_AGAIN; arp_send(1, everyone, hop); }    /* ask early, keep using it */
        return send_to(net_frame, e->mac, n);
    }
    if (e && e->state == ARP_KNOWN) e->state = ARP_FREE;
    if (!e || e->state == ARP_FREE) {
        e = arp_new(hop);
        arp_send(1, everyone, hop);
        net_kick();                         /* there is a new timer */
    }
    if (e->held) net_count.dropped++;
    memcpy(e->frame, net_frame, n);
    e->held = n;
    return true;
}
static void arp_input(const uint8_t *p, size_t n) {
    if (n < 28 || get16(p) != 1 || get16(p + 2) != 0x0800 || p[4] != 6 || p[5] != 4) { net_count.bad++; return; }
    uint16_t kind = get16(p + 6);
    const uint8_t *mac = p + 8;
    uint32_t from = get32(p + 14), to = get32(p + 24);
    if (!usable_mac(mac) || !net_if.addr || from == net_if.addr) { net_count.bad++; return; }
    if (kind == 1) {
        if (to == net_if.addr && net_reply_allowed()) arp_send(2, mac, from);
        return;
    }
    struct arp_entry *e = arp_find(from);
    if (kind != 2 || to != net_if.addr || !e || !e->asked) return;
    memcpy(e->mac, mac, 6);
    e->state = ARP_KNOWN;
    e->asked = false;
    e->next = net_now() + ARP_REFRESH;
    e->expires = net_now() + ARP_KEEP;
    if (e->held) send_to(e->frame, e->mac, e->held);
    e->held = 0;
}
void net_arp_flush(void) { for (int i = 0; i < ARP_ENTRIES; i++) arp[i].state = ARP_FREE, arp[i].held = 0; }
uint64_t net_arp_timers(uint64_t now) {
    uint64_t next = NET_NEVER;
    for (int i = 0; i < ARP_ENTRIES; i++) {
        struct arp_entry *e = &arp[i];
        if (e->state == ARP_ASKING && now >= e->next) {
            if (e->tries++ >= ARP_TRIES) {  /* nobody has this address */
                if (e->held) net_count.dropped++;
                e->state = ARP_FREE;
                e->held = 0;
                continue;
            }
            e->next = now + ARP_AGAIN;
            e->expires = now + (uint64_t)ARP_AGAIN * ARP_TRIES;
            arp_send(1, everyone, e->addr);
        }
        if (e->state == ARP_ASKING) next = net_min(next, e->next);
    }
    return next;
}

void net_eth_input(const uint8_t *f, size_t n) {
    net_count.frames_in++;
    net_count.bytes_in += n;
    if (n < ETH_HEAD || n > NET_FRAME_MAX || !usable_mac(f + 6)) { net_count.bad++; return; }
    bool broadcast = mac_equal(f, everyone);
    if (!broadcast && !mac_equal(f, net_if.mac)) return;
    if (get16(f + 12) == 0x0806) arp_input(f + ETH_HEAD, n - ETH_HEAD);
    else if (get16(f + 12) == 0x0800) net_ip_input(f + ETH_HEAD, n - ETH_HEAD, broadcast, false);
}
