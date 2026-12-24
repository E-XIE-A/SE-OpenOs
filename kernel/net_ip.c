/* IPv4 without fragments, ICMP echo, and packets we send to ourselves. */
#include "net.h"

enum { ICMP = 1, TCP = 6, UDP = 17, PINGS = 8, LOOP_SLOTS = 32 };
static struct net_ping pings[PINGS];
static struct { size_t length; uint8_t data[NET_MTU]; } loop[LOOP_SLOTS];
static unsigned loop_first, loop_count;
unsigned net_test_loss;

/* SipHash-2-4: without the key, outputs tell nothing about other outputs. */
uint64_t net_hash(const uint64_t key[2], const uint64_t *words, int count) {
    uint64_t v0 = key[0] ^ 0x736f6d6570736575UL, v1 = key[1] ^ 0x646f72616e646f6dUL, v2 = key[0] ^ 0x6c7967656e657261UL, v3 = key[1] ^ 0x7465646279746573UL;
#define ROTATE(x, b) ((x) << (b) | (x) >> (64 - (b)))
#define ROUND() do { v0 += v1; v1 = ROTATE(v1, 13); v1 ^= v0; v0 = ROTATE(v0, 32); v2 += v3; v3 = ROTATE(v3, 16); v3 ^= v2; \
                     v0 += v3; v3 = ROTATE(v3, 21); v3 ^= v0; v2 += v1; v1 = ROTATE(v1, 17); v1 ^= v2; v2 = ROTATE(v2, 32); } while (0)
    for (int i = 0; i <= count; i++) {
        uint64_t word = i < count ? words[i] : (uint64_t)count * 8 << 56;
        v3 ^= word;
        ROUND(); ROUND();
        v0 ^= word;
    }
    v2 ^= 0xff;
    ROUND(); ROUND(); ROUND(); ROUND();
    return v0 ^ v1 ^ v2 ^ v3;
}
uint32_t net_sum(uint32_t sum, const uint8_t *p, size_t n) {    /* n below 64 KiB, so 32 bits never overflow */
    for (; n > 1; n -= 2, p += 2) sum += get16(p);
    return n ? sum + (uint32_t)(p[0] << 8) : sum;
}
uint16_t net_sum_end(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}
uint32_t net_pseudo_sum(uint32_t src, uint32_t dst, uint8_t protocol, size_t n) {
    return (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + protocol + (uint32_t)n;
}
static bool loopback(uint32_t a) { return a >> 24 == 127; }
/* One particular host: not "this network", multicast or reserved. */
bool net_unicast(uint32_t a) { return a >> 24 != 0 && a >> 28 < 14; }
bool net_is_ours(uint32_t a) { return loopback(a) || (net_if.addr && a == net_if.addr); }
static bool own_broadcast(uint32_t a) { return a == 0xffffffff || (net_if.addr && net_if.mask != 0xffffffff && a == (net_if.addr | ~net_if.mask)); }
static bool on_link(uint32_t a) { return net_if.addr && !((a ^ net_if.addr) & net_if.mask); }
bool net_can_reach(uint32_t a) { return net_is_ours(a) || (net_if.device && net_if.addr && (on_link(a) || net_if.gateway)); }
uint32_t net_source_for(uint32_t dst) { return loopback(dst) ? NET_LOCALHOST : net_if.addr; }

bool net_reply_allowed(void) {
    static uint64_t second;
    static unsigned used;
    uint64_t now = net_now() / 1000;
    if (now != second) { second = now; used = 0; }
    return used++ < 200;
}
bool net_room(uint32_t dst) { return net_is_ours(dst) ? loop_count < LOOP_SLOTS - 8 : net_dev_room(); }

bool net_ip_send(uint32_t src, uint32_t dst, uint8_t protocol, size_t n) {
    uint8_t *h = net_frame + ETH_HEAD;
    size_t total = IP_HEAD + n;
    if (total > NET_MTU) return false;
    memset(h, 0, IP_HEAD);
    h[0] = 0x45;
    put16(h + 2, (uint32_t)total);
    put16(h + 4, (uint32_t)net_random());
    h[8] = 64;
    h[9] = protocol;
    put32(h + 12, src);
    put32(h + 16, dst);
    put16(h + 10, net_sum_end(net_sum(0, h, IP_HEAD)));
    if (net_is_ours(dst)) {
        if (loop_count == LOOP_SLOTS || (net_test_loss && net_random() % 100 < net_test_loss)) { net_count.dropped++; return false; }
        unsigned at = (loop_first + loop_count++) % LOOP_SLOTS;
        loop[at].length = total;
        memcpy(loop[at].data, h, total);
        net_kick();
        return true;
    }
    if (dst != 0xffffffff && !net_can_reach(dst)) return false;
    return net_eth_send(dst == 0xffffffff || on_link(dst) ? dst : net_if.gateway, total);
}
bool net_loop_step(void) {
    static uint8_t packet[NET_MTU];         /* the slot may be used again while this one is handled */
    if (!loop_count) return false;
    size_t n = loop[loop_first].length;
    memcpy(packet, loop[loop_first].data, n);
    loop_first = (loop_first + 1) % LOOP_SLOTS;
    loop_count--;
    net_ip_input(packet, n, false, true);
    return true;
}

struct net_ping *net_ping_start(uint32_t addr) {
    for (int i = 0; i < PINGS; i++) {
        struct net_ping *p = &pings[i];
        if (p->used) continue;
        uint64_t r = net_random();
        *p = (struct net_ping){ .used = true, .id = (uint16_t)r, .seq = (uint16_t)(r >> 16), .addr = addr };
        uint8_t *m = NET_IP_DATA;
        memset(m, 0, 8);
        m[0] = 8;
        put16(m + 4, p->id);
        put16(m + 6, p->seq);
        for (int k = 8; k < 64; k++) m[k] = (uint8_t)k;
        put16(m + 2, net_sum_end(net_sum(0, m, 64)));
        net_ip_send(net_source_for(addr), addr, ICMP, 64);
        return p;
    }
    return NULL;
}
static void icmp_input(uint32_t src, uint32_t dst, const uint8_t *p, size_t n, bool broadcast) {
    if (n < 8 || net_sum_end(net_sum(0, p, n))) { net_count.bad++; return; }
    if (broadcast || p[1]) return;
    if (p[0] == 8 && net_reply_allowed()) {
        uint8_t *m = NET_IP_DATA;
        memcpy(m, p, n);
        m[0] = 0;
        put16(m + 2, 0);
        put16(m + 2, net_sum_end(net_sum(0, m, n)));
        net_ip_send(dst, src, ICMP, n);
    } else if (p[0] == 0) {
        for (int i = 0; i < PINGS; i++) {
            struct net_ping *w = &pings[i];
            if (!w->used || w->answered || w->addr != src || w->id != get16(p + 4) || w->seq != get16(p + 6)) continue;
            w->answered = true;
            net_wake(w);
        }
    }                                       /* other kinds are ignored: they are easy to fake */
}

void net_ip_input(const uint8_t *p, size_t n, bool broadcast, bool loop_packet) {
    if (n < IP_HEAD || p[0] >> 4 != 4) { net_count.bad++; return; }
    size_t head = (size_t)(p[0] & 15) * 4, total = get16(p + 2);
    if (head < IP_HEAD || head > total || total > n || net_sum_end(net_sum(0, p, head))) { net_count.bad++; return; }
    if (get16(p + 6) & 0x3fff) { net_count.dropped++; return; }     /* a fragment */
    uint32_t src = get32(p + 12), dst = get32(p + 16);
    const uint8_t *data = p + head;
    n = total - head;                       /* Ethernet padding ends here */
    if (!loop_packet) {
        if (loopback(src) || loopback(dst) || (net_if.addr && src == net_if.addr)) { net_count.bad++; return; }
        /* Before we have an address, only DHCP answers are wanted; that code checks them. */
        bool dhcp = p[9] == UDP && n >= UDP_HEAD && get16(data + 2) == 68;
        if (!dhcp && (!net_unicast(src) || own_broadcast(src))) { net_count.bad++; return; }
        if (own_broadcast(dst)) broadcast = true;
        else if (!net_is_ours(dst) && !(dhcp && !net_if.addr)) return;
        else if (broadcast && !dhcp) return;        /* one address, but sent to everybody */
    }
    if (p[9] == ICMP) icmp_input(src, dst, data, n, broadcast);
    else if (p[9] == UDP) net_udp_input(src, dst, data, n, broadcast);
    else if (p[9] == TCP && !broadcast) net_tcp_input(src, dst, data, n);
}
