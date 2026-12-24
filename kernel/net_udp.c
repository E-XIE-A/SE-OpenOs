/* UDP sockets. Each has a fixed queue of datagrams; what does not fit is dropped. */
#include "net.h"

static struct net_udp sockets[NET_UDP_SOCKETS];
_Static_assert(sizeof(struct net_datagram) == 1480 && NET_UDP_QUEUE == 11, "one page holds the queue");

bool net_udp_port_free(uint16_t port) {
    for (int i = 0; i < NET_UDP_SOCKETS; i++) if (sockets[i].refs && sockets[i].port == port) return false;
    return port != 0 && port != 68;         /* 68 belongs to DHCP */
}
uint16_t net_udp_random_port(void) {
    uint16_t port;
    do port = (uint16_t)(49152 + net_random() % 16384); while (!net_udp_port_free(port));
    return port;
}
bool net_udp_send_raw(uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, size_t n) {
    uint8_t *u = NET_IP_DATA;
    n += UDP_HEAD;
    put16(u, sport);
    put16(u + 2, dport);
    put16(u + 4, (uint32_t)n);
    put16(u + 6, 0);
    uint16_t sum = net_sum_end(net_sum(net_pseudo_sum(src, dst, 17, n), u, n));
    put16(u + 6, sum ? sum : 0xffff);
    return net_ip_send(src, dst, 17, n);
}
void net_udp_input(uint32_t src, uint32_t dst, const uint8_t *p, size_t n, bool broadcast) {
    size_t length = n >= UDP_HEAD ? get16(p + 4) : 0;
    if (length < UDP_HEAD || length > n) { net_count.bad++; return; }
    if (get16(p + 6) && net_sum_end(net_sum(net_pseudo_sum(src, dst, 17, length), p, length))) { net_count.bad++; return; }
    uint16_t sport = get16(p), dport = get16(p + 2);
    p += UDP_HEAD;
    length -= UDP_HEAD;
    if (dport == 68) { if (sport == 67 && !net_is_ours(src)) net_dhcp_input(p, length); return; }   /* never from a program next door */
    if (!broadcast && net_dns_input(src, sport, dport, p, length)) return;
    for (int i = 0; i < NET_UDP_SOCKETS; i++) {
        struct net_udp *u = &sockets[i];
        if (!u->refs || u->port != dport || (u->raddr && (u->raddr != src || u->rport != sport))) continue;
        if (u->count == NET_UDP_QUEUE || length > NET_UDP_MAX) { net_count.dropped++; return; }
        struct net_datagram *d = &u->queue[(u->first + u->count++) % NET_UDP_QUEUE];
        d->addr = src;
        d->port = sport;
        d->length = (uint16_t)length;
        memcpy(d->data, p, length);
        net_wake(u);
        return;
    }
}
int net_udp_open(uint64_t owner, uint16_t port, uint32_t raddr, uint16_t rport, struct net_udp **out) {
    struct net_udp *u = NULL;
    int mine = 0;
    if (raddr && (!net_unicast(raddr) || !rport)) return E_INVAL;
    if (port && !net_udp_port_free(port)) return E_EXIST;
    for (int i = 0; i < NET_UDP_SOCKETS; i++) {
        if (!sockets[i].refs) u = u ? u : &sockets[i];
        else mine += sockets[i].owner == owner;
    }
    if (!u || mine >= NET_UDP_PER_PROCESS) return E_LIMIT;
    uint8_t *page = net_page_new();
    if (!page) return E_NOMEM;
    *u = (struct net_udp){ .refs = 1, .owner = owner, .port = port ? port : net_udp_random_port(), .raddr = raddr, .rport = rport,
                           .queue = (struct net_datagram *)(void *)page };
    *out = u;
    return 0;
}
int64_t net_udp_send(struct net_udp *u, uint32_t dst, uint16_t port, const void *data, size_t n) {
    if (u->raddr) { dst = u->raddr; port = u->rport; }
    if (!dst || !port || !net_unicast(dst) || n > NET_UDP_MAX) return E_INVAL;
    if (!net_can_reach(dst)) return E_NONET;
    memcpy(NET_IP_DATA + UDP_HEAD, data, n);
    net_udp_send_raw(net_source_for(dst), u->port, dst, port, n);   /* if it was dropped: UDP promises nothing */
    return (int64_t)n;
}
int64_t net_udp_receive(struct net_udp *u, void *data, size_t n, uint32_t *src, uint16_t *port) {
    if (!u->count) return NET_WAIT;
    struct net_datagram *d = &u->queue[u->first];
    if (n > d->length) n = d->length;       /* the rest of a longer one is lost */
    memcpy(data, d->data, n);
    *src = d->addr;
    *port = d->port;
    u->first = (u->first + 1) % NET_UDP_QUEUE;
    u->count--;
    return (int64_t)n;
}
void net_udp_release(struct net_udp *u) {
    if (--u->refs) return;
    net_page_free((uint8_t *)u->queue);
    u->queue = NULL;
}
bool net_udp_entry(int i, struct net_entry *e) {
    const struct net_udp *u = &sockets[i];
    if (!u->refs) return false;
    *e = (struct net_entry){ .owner = u->owner, .local = { 0, u->port, 0 }, .remote = { u->raddr, u->rport, 0 }, .state = NET_UDP_OPEN,
                             .handles = (uint32_t)u->refs, .receive_queue = u->count };
    return true;
}
