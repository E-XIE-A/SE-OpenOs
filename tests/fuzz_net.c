/* Host tests for the network protocol code (Linux), run by tests/test_net.py. The kernel's own files run
 * here with memory checks, a clock we control and a network made of function calls. By hand:
 *   gcc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Ikernel \
 *       tests/fuzz_net.c kernel/net_{eth,udp,dhcp,dns,tcp}.c -o /tmp/fuzz_net
 *   /tmp/fuzz_net rules                 exact answers to exact packets
 *   /tmp/fuzz_net link 200 1            many transfers over a link that loses, repeats, reorders and damages
 *   /tmp/fuzz_net packets 300000 1      random and damaged packets (count, seed)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/net_ip.c"               /* included, not linked: we reach into its queue of packets to ourselves */

#define DIE(...) do { printf("line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); fflush(stdout); abort(); } while (0)
#define MUST(x) do { if (!(x)) DIE("%s", #x); } while (0)
static uint64_t now = 1000;
static uint64_t rng = 88172645463325252UL;
static uint64_t dice(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng * 0x2545f4914f6cdd1dUL; }
static unsigned roll(unsigned n) { return (unsigned)(dice() >> 33) % n; }

/* ---- what the kernel normally provides ---- */
static int pages, fail_pages;
static uint64_t forced_random;
uint64_t net_now(void) { return now; }
uint64_t net_random(void) { return forced_random ? forced_random : dice(); }
void net_wake(const void *channel) { (void)channel; }
void net_kick(void) { }
uint8_t *net_page_new(void) { if (fail_pages && roll(100) < (unsigned)fail_pages) return NULL; pages++; return calloc(1, NET_BUFFER); }
void net_page_free(uint8_t *page) { MUST(page && pages > 0); pages--; free(page); }

/* ---- the cable ---- */
#define ME    0x0a000002u
#define GATE  0x0a000001u
#define PEER  0x0a000005u
static const uint8_t my_mac[6] = {2, 0, 0, 0, 0, 2}, peer_mac[6] = {2, 0, 0, 0, 0, 5};
#define SENT 4096
static struct { size_t n; uint8_t f[NET_FRAME_MAX]; } *sent;
static unsigned sent_n, sent_at;
static bool answer_arp = true, blocked;
static unsigned long total_sent;
/* Every packet we send must be right, whatever made us send it. */
static void check_sent(const uint8_t *f, size_t n) {
    MUST(n >= 60 || get16(f + 12) == 0x0800);
    MUST(n <= NET_FRAME_MAX && !memcmp(f + 6, my_mac, 6));
    if (get16(f + 12) == 0x0806) { MUST(!memcmp(f + 22, my_mac, 6)); return; }
    MUST(get16(f + 12) == 0x0800);
    const uint8_t *p = f + 14, *d = p + 20;
    size_t total = get16(p + 2), len = total - 20;
    uint32_t src = get32(p + 12), dst = get32(p + 16);
    MUST(p[0] == 0x45 && total == n - 14 && net_sum_end(net_sum(0, p, 20)) == 0 && (src == net_if.addr || (!src && dst == 0xffffffff)));
    if (p[9] == 1) MUST(net_sum_end(net_sum(0, d, len)) == 0);
    else {
        MUST(p[9] == 6 || p[9] == 17);
        MUST(net_sum_end(net_sum(net_pseudo_sum(src, dst, p[9], len), d, len)) == 0);
        if (p[9] == 17) MUST(get16(d + 4) == len);
    }
}
static void feed(const uint8_t *f, size_t n) {      /* an exact copy, so that reading past it is noticed */
    uint8_t *copy = malloc(n ? n : 1);
    memcpy(copy, f, n);
    net_eth_input(copy, n);
    free(copy);
}
static void arp_reply(uint32_t from, const uint8_t *mac) {
    uint8_t f[60] = {0};
    memcpy(f, my_mac, 6); memcpy(f + 6, mac, 6); put16(f + 12, 0x0806);
    put16(f + 14, 1); put16(f + 16, 0x0800); f[18] = 6; f[19] = 4; put16(f + 20, 2);
    memcpy(f + 22, mac, 6); put32(f + 28, from); memcpy(f + 32, my_mac, 6); put32(f + 38, net_if.addr);
    feed(f, sizeof f);
}
static uint32_t arp_wanted;
bool net_dev_room(void) { return !blocked; }
bool net_dev_send(const uint8_t *frame, size_t n) {
    check_sent(frame, n);
    total_sent++;
    if (get16(frame + 12) == 0x0806 && get16(frame + 20) == 1) arp_wanted = get32(frame + 38);
    if (sent_n - sent_at < SENT) { sent[sent_n % SENT].n = n; memcpy(sent[sent_n % SENT].f, frame, n); sent_n++; }
    return true;
}
static const uint8_t *to_mac = my_mac;
static void ip_in(uint32_t src, uint32_t dst, uint8_t protocol, const uint8_t *data, size_t n) {
    uint8_t f[4096] = {0};
    memcpy(f, to_mac, 6); memcpy(f + 6, peer_mac, 6); put16(f + 12, 0x0800);
    uint8_t *p = f + 14;
    p[0] = 0x45; put16(p + 2, (uint32_t)(20 + n)); p[8] = 9; p[9] = protocol; put32(p + 12, src); put32(p + 16, dst);
    put16(p + 10, net_sum_end(net_sum(0, p, 20)));
    memcpy(p + 20, data, n);
    feed(f, 34 + n);
}
static void udp_in(uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, const uint8_t *data, size_t n) {
    uint8_t u[2000];
    put16(u, sport); put16(u + 2, dport); put16(u + 4, (uint32_t)(n + 8)); put16(u + 6, 0);
    memcpy(u + 8, data, n);
    uint16_t sum = net_sum_end(net_sum(net_pseudo_sum(src, dst, 17, n + 8), u, n + 8));
    put16(u + 6, sum ? sum : 0xffff);
    ip_in(src, dst, 17, u, n + 8);
}

/* ---- things that must always be true ---- */
static void check_all(void) {
    int half = 0, pending = 0, live = 0, leaving = 0, buffers = 0;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (!c->used) { MUST(!c->tx && !c->rx); continue; }
        buffers += (c->tx != NULL) + (c->rx != NULL);
        half += c->listener && c->state == NET_SYN_RECEIVED;
        pending += c->listener && c->state != NET_SYN_RECEIVED;
        live += c->refs > 0;
        leaving += !c->refs && !c->listener && c->state != NET_TIME_WAIT;
        MUST(!(c->refs && c->listener));
        MUST(c->state != NET_CLOSED || c->refs);
        MUST(c->tx_len <= NET_BUFFER && c->rx_len <= NET_BUFFER && c->ranges <= NET_TCP_RANGES && c->tx_first < NET_BUFFER && c->rx_first < NET_BUFFER);
        MUST((int32_t)(c->nxt - c->una) >= 0 && (int32_t)(c->max - c->nxt) >= 0);
        if (c->state == NET_CLOSED || c->state < NET_ESTABLISHED) continue;
        if (c->tx) MUST(c->max - c->una <= c->tx_len + 1);
        for (unsigned k = 0; k < c->ranges; k++) {
            struct net_range r = c->range[k];
            MUST((int32_t)(r.start - c->rcv_nxt) > 0 && (int32_t)(r.end - r.start) > 0 && r.end - c->rcv_nxt <= NET_BUFFER - c->rx_len);
            for (unsigned j = 0; j < k; j++) MUST((int32_t)(r.start - c->range[j].end) > 0 || (int32_t)(c->range[j].start - r.end) > 0);
        }
        if (!c->fin_done) MUST(c->rcv_edge - c->rcv_nxt <= NET_BUFFER - c->rx_len);
        if ((c->tx_len || (c->closing && !c->fin_acked)) && !c->want_out && c->state != NET_TIME_WAIT) MUST(c->timer != NET_NEVER);
    }
    MUST(half <= NET_TCP_HALF_OPEN && pending <= NET_TCP_PENDING && live <= NET_TCP_LIVE && leaving <= NET_TCP_LEAVING);
    struct net_entry e;
    for (int i = 0; i < NET_UDP_SOCKETS; i++) buffers += net_udp_entry(i, &e);
    MUST(buffers == pages);
}
static void work(void) {                    /* what the network thread does */
    net_tcp_output();
    net_arp_timers(now); net_dhcp_timers(now); net_dns_timers(now); net_tcp_timers(now);
    while (answer_arp && arp_wanted) { uint32_t a = arp_wanted; arp_wanted = 0; arp_reply(a, peer_mac); }
    check_all();
}
static void reset_all(void) {
    for (int i = 0; i < NET_TCP_TABLE; i++) if (net_conns[i].used) { if (net_conns[i].tx) net_page_free(net_conns[i].tx); if (net_conns[i].rx) net_page_free(net_conns[i].rx); }
    memset(net_conns, 0, sizeof net_conns);
    memset(net_listeners, 0, sizeof net_listeners);
    net_if = (struct net_if){ .device = false };
    net_dhcp_start();                       /* off */
    net_if = (struct net_if){ true, {2, 0, 0, 0, 0, 2}, ME, 0xffffff00, GATE, GATE };
    net_arp_flush();
    loop_count = 0;
    now += 200000;
    sent_at = sent_n;
    arp_wanted = 0;
    forced_random = 0;
    answer_arp = true;
}

/* ---- a TCP partner ---- */
enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };
struct seg { uint32_t seq, ack; uint16_t sport, dport, wnd, mss; uint8_t flags; size_t n; uint8_t data[1600]; };
static void seg_in(uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, int flags, uint32_t wnd, const void *data, size_t n, uint16_t mss) {
    uint8_t t[2000] = {0};
    size_t head = mss ? 24 : 20;
    put16(t, sport); put16(t + 2, dport); put32(t + 4, seq); put32(t + 8, ack); t[12] = (uint8_t)(head << 2); t[13] = (uint8_t)flags; put16(t + 14, wnd);
    if (mss) { t[20] = 2; t[21] = 4; put16(t + 22, mss); }
    if (n) memcpy(t + head, data, n);
    put16(t + 16, net_sum_end(net_sum(net_pseudo_sum(PEER, ME, 6, head + n), t, head + n)));
    ip_in(PEER, ME, 6, t, head + n);
}
static bool seg_out(struct seg *s) {        /* the next TCP segment on the cable */
    while (sent_at != sent_n) {
        const uint8_t *f = sent[sent_at++ % SENT].f, *t = f + 34;
        if (get16(f + 12) != 0x0800 || f[23] != 6) continue;
        size_t head = (size_t)(t[12] >> 4) * 4;
        memset(s, 0, sizeof *s);
        s->sport = get16(t); s->dport = get16(t + 2); s->seq = get32(t + 4); s->ack = get32(t + 8); s->flags = t[13]; s->wnd = get16(t + 14);
        s->n = get16(f + 16) - 20u - head;
        if (head == 24) s->mss = get16(t + 22);
        memcpy(s->data, t + head, s->n);
        return true;
    }
    return false;
}
static struct seg o;
#define OUT(want) do { work(); MUST(seg_out(&o)); if (!(want)) DIE("%s; got flags %d seq %u ack %u n %zu wnd %u", #want, o.flags, o.seq, o.ack, o.n, o.wnd); } while (0)
#define SILENT() do { work(); if (seg_out(&o)) DIE("should be silent; got flags %d seq %u ack %u n %zu", o.flags, o.seq, o.ack, o.n); } while (0)
static uint32_t peer_seq, my_seq;           /* what the partner sends next, and expects next */
static uint16_t peer_port, my_port;
#define IN(flags, data, n) seg_in(peer_port, my_port, peer_seq, my_seq, flags, 60000, data, n, 0)

static struct net_tcp *call_out(uint16_t mss) {     /* we connect, the partner accepts */
    struct net_tcp *c;
    MUST(!net_tcp_connect(1, PEER, 80, &c));
    OUT(o.flags == SYN && o.mss == 1460 && o.dport == 80 && o.wnd == NET_BUFFER);
    peer_port = 80; my_port = o.sport; my_seq = o.seq + 1; peer_seq = 5000;
    MUST(net_tcp_connected(c) == NET_WAIT);
    seg_in(80, my_port, peer_seq++, my_seq, SYN | ACK, 60000, NULL, 0, mss);
    MUST(net_tcp_connected(c) == 0);
    OUT(o.flags == ACK && o.seq == my_seq && o.ack == peer_seq && !o.n);
    return c;
}
static struct net_listener *listener;
static struct net_tcp *call_in(uint16_t mss) {      /* the partner connects */
    struct net_tcp *c;
    if (!listener || !listener->refs) MUST(!net_tcp_listen(1, 8080, &listener));
    peer_port++; my_port = 8080; peer_seq = 0xfffffff0u;    /* the numbers wrap during every test */
    seg_in(peer_port, my_port, peer_seq++, 0, SYN, 60000, NULL, 0, mss);
    OUT(o.flags == (SYN | ACK) && o.ack == peer_seq && o.mss == 1460);
    my_seq = o.seq + 1;
    MUST(net_tcp_accept(1, listener, &c) == NET_WAIT);
    IN(ACK, NULL, 0);
    MUST(!net_tcp_accept(1, listener, &c) && c->state == NET_ESTABLISHED);
    SILENT();
    return c;
}
static char bytes[70000];
static bool reads(struct net_tcp *c, const char *want, size_t n) {
    char *buf = malloc(n + 1);
    size_t have = 0;
    int64_t got;
    while (have <= n && (got = net_tcp_receive(c, buf + have, n + 1 - have)) > 0) have += (size_t)got;
    bool ok = have == n && !memcmp(buf, want, n);
    free(buf);
    return ok;
}

static void rules_open(void) {
    struct net_tcp *c;
    reset_all(); listener = NULL;
    c = call_in(1460); net_tcp_release(c);
    /* Our answer is repeated after 1, 2, 4, 8 seconds, then we forget the caller. */
    reset_all(); listener = NULL;
    MUST(!net_tcp_listen(1, 8080, &listener));
    seg_in(7, 8080, 100, 0, SYN, 1000, NULL, 0, 0);
    OUT(o.flags == (SYN | ACK) && o.ack == 101);
    uint32_t iss = o.seq;
    MUST(pages == 0);                       /* no memory for somebody who only knocked */
    for (int wait = 1000, i = 0; i < 4; i++, wait *= 2) {
        now += (uint64_t)wait - 10; SILENT();
        now += 10; OUT(o.flags == (SYN | ACK) && o.seq == iss);
    }
    now += 15990; SILENT(); MUST(net_conns[0].used); now += 10; SILENT(); MUST(!net_conns[0].used);
    /* A repeated call gets the same answer; a wrong confirmation a reset, and the right one still works. */
    seg_in(7, 8080, 100, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == (SYN | ACK)); iss = o.seq;
    seg_in(7, 8080, 100, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == (SYN | ACK) && o.seq == iss);
    seg_in(7, 8080, 101, iss + 5, ACK, 1000, NULL, 0, 0); OUT(o.flags == RST && o.seq == iss + 5);
    seg_in(7, 8080, 101, iss + 1, ACK, 1000, "hi", 2, 0); OUT(o.flags == ACK && o.ack == 103);
    MUST(!net_tcp_accept(1, listener, &c) && reads(c, "hi", 2)); net_tcp_release(c); OUT(o.flags & FIN);
    /* A reset ends a half-open call silently. */
    seg_in(8, 8080, 100, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == (SYN | ACK));
    seg_in(8, 8080, 101, 0, RST, 0, NULL, 0, 0); SILENT();
    /* A closed port. */
    seg_in(9, 99, 100, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == (RST | ACK) && o.ack == 101 && o.seq == 0);
    seg_in(9, 99, 100, 777, ACK, 1000, "abc", 3, 0); OUT(o.flags == RST && o.seq == 777);
    seg_in(9, 99, 100, 777, RST, 1000, NULL, 0, 0); SILENT();
    /* Calling: refused, wrong confirmation, both at once, no answer. */
    reset_all(); listener = NULL;
    MUST(!net_tcp_connect(1, PEER, 81, &c)); OUT(o.flags == SYN);
    seg_in(81, o.sport, 0, o.seq + 2, RST | ACK, 0, NULL, 0, 0); MUST(net_tcp_connected(c) == NET_WAIT);
    seg_in(81, o.sport, 0, 0, RST, 0, NULL, 0, 0); MUST(net_tcp_connected(c) == NET_WAIT);
    seg_in(81, o.sport, 9, o.seq + 2, SYN | ACK, 0, NULL, 0, 0); { uint32_t a = o.seq; OUT(o.flags == RST && o.seq == a + 2); o.seq = a; }
    seg_in(81, c->lport, 9, c->iss + 1, ACK, 1000, NULL, 0, 0); seg_in(81, c->lport, 9, 0, 0, 1000, "x", 1, 0); SILENT();     /* neither yes nor no */
    MUST(net_tcp_connected(c) == NET_WAIT && c->state == NET_SYN_SENT);
    seg_in(81, c->lport, 0, c->iss + 1, RST | ACK, 0, NULL, 0, 0); MUST(net_tcp_connected(c) == E_REFUSED && !pages); net_tcp_release(c);
    MUST(!net_tcp_connect(1, PEER, 82, &c)); OUT(o.flags == SYN);
    my_seq = o.seq + 1;
    seg_in(82, c->lport, 300, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == (SYN | ACK) && o.seq == my_seq - 1 && o.ack == 301);
    seg_in(82, c->lport, 300, my_seq, SYN | ACK, 1000, NULL, 0, 0); MUST(net_tcp_connected(c) == 0 && c->rcv_nxt == 301 && c->wnd == 1000); net_tcp_release(c);
    reset_all();
    MUST(!net_tcp_connect(1, PEER, 83, &c)); OUT(o.flags == SYN);
    for (int wait = 1000, i = 0; i < 4; i++, wait *= 2) { now += (uint64_t)wait; OUT(o.flags == SYN && o.seq == c->iss); }
    now += 16000; SILENT(); MUST(net_tcp_connected(c) == E_TIMEDOUT); net_tcp_release(c);
    MUST(!pages);
}
static void rules_mss(void) {
    static const struct { uint16_t theirs, used; } cases[] = {{0, 536}, {1, 536}, {600, 600}, {1460, 1460}, {9000, 1460}};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        reset_all(); listener = NULL;
        struct net_tcp *c = i & 1 ? call_in(cases[i].theirs) : call_out(cases[i].theirs);
        MUST(net_tcp_send(c, bytes, 4000) == 4000);
        OUT(o.n == cases[i].used && o.seq == my_seq);
        net_tcp_release(c);
    }
}
static void rules_send(void) {
    reset_all(); listener = NULL;
    struct net_tcp *c = call_in(1000);
    MUST(net_tcp_send(c, bytes, 60000) == NET_BUFFER && net_tcp_send(c, bytes, 1) == NET_WAIT);
    for (uint32_t i = 0; i < 4; i++) OUT(o.n == 1000 && o.seq == my_seq + i * 1000 && !memcmp(o.data, bytes + i * 1000, 1000) && (o.flags & ACK));
    SILENT();                               /* a new connection starts with four segments */
    my_seq += 2000; IN(ACK, NULL, 0);
    int n = 0;
    for (work(); seg_out(&o); n++) MUST(o.n == 1000);
    MUST(n >= 3 && n <= 4);                 /* two left the link, a little more may enter */
    /* Three repeated answers: the missing piece goes again at once, and only that one. */
    for (int i = 0; i < 2; i++) IN(ACK, NULL, 0);
    SILENT();
    IN(ACK, NULL, 0);
    OUT(o.seq == my_seq && o.n == 1000 && !memcmp(o.data, bytes + 2000, 1000));
    SILENT();
    /* An answer up to the next hole: that one goes at once too. */
    my_seq += 1000; IN(ACK, NULL, 0); OUT(o.seq == my_seq && o.n == 1000);
    my_seq = c->max; work(); while (seg_out(&o)) { }
    my_seq = c->max; IN(ACK, NULL, 0); work(); while (seg_out(&o)) { }
    /* No answer at all: again after a while, twice as long each time, one segment only; then it is over. */
    uint32_t first = c->una;
    MUST(c->tx_len > 0);
    uint64_t last = now, gap = 0;
    int tries = 0;
    while (!c->error) {
        now += 10; work();
        while (seg_out(&o)) {
            if (o.flags & RST) continue;
            MUST(o.seq == first);
            if (tries) MUST(now - last >= gap * 3 / 2 || now - last == 30000);
            gap = now - last; last = now; tries++;
        }
    }
    MUST(tries == 9 && c->error == E_TIMEDOUT && net_tcp_send(c, "x", 1) == E_TIMEDOUT && !pages);
    net_tcp_release(c);
    MUST(!c->used);
    /* Small writes wait for the answer to the first one and then travel together. */
    c = call_in(1000);
    for (int i = 0; i < 50; i++) { MUST(net_tcp_send(c, bytes + i, 1) == 1); work(); }
    MUST(seg_out(&o) && o.n == 1); SILENT();
    my_seq++; IN(ACK, NULL, 0); OUT(o.n == 49 && !memcmp(o.data, bytes + 1, 49)); my_seq += 49; IN(ACK, NULL, 0);
    /* An answer to something we never sent, and a very old one. */
    seg_in(peer_port, my_port, peer_seq, my_seq + 1, ACK, 1000, "x", 1, 0); OUT(o.flags == ACK && o.ack == peer_seq);
    seg_in(peer_port, my_port, peer_seq, my_seq - 70000, ACK, 1000, "x", 1, 0); OUT(o.flags == ACK && o.ack == peer_seq);
    MUST(!c->rx_len);
    net_tcp_release(c);
}
static void rules_window(void) {
    reset_all(); listener = NULL;
    struct net_tcp *c = call_in(1000);
    seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 0, NULL, 0, 0);
    MUST(net_tcp_send(c, bytes, 3000) == 3000); SILENT();
    /* A closed window: one byte asks from time to time, for as long as the partner answers. */
    int asked = 0;
    for (int i = 0; i < 100000 && asked < 30; i++) {
        now += 10; work();
        while (seg_out(&o)) { MUST(o.n == 1 && o.seq == my_seq && (o.flags & ACK)); asked++; seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 0, NULL, 0, 0); }
    }
    MUST(asked == 30 && !c->error);
    seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 1500, NULL, 0, 0);    /* open for one and a half segments */
    OUT(o.seq == my_seq && o.n == 1000);
    my_seq += 1000; seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 60000, NULL, 0, 0);
    OUT(o.seq == my_seq && o.n == 1000); OUT(o.seq == my_seq + 1000 && o.n == 1000); SILENT();
    my_seq += 2000; IN(ACK, NULL, 0);
    /* Our own window: closes as data piles up, opens again after reading, and not in tiny steps. */
    for (uint32_t i = 0; i < 16; i++) { IN(ACK, bytes + i * 1000, 1000); peer_seq += 1000; OUT(o.ack == peer_seq && o.wnd == NET_BUFFER - (i + 1) * 1000); }
    IN(ACK, bytes + 16000, 1000); peer_seq += 384; OUT(o.ack == peer_seq && o.wnd == 0);
    IN(ACK, bytes + 16384, 100); OUT(o.ack == peer_seq && o.wnd == 0);
    MUST(net_tcp_send(c, "still talking", 13) == 13); OUT(o.n == 13); my_seq += 13; IN(ACK, NULL, 0); MUST(c->una == my_seq);
    char buf[5000];
    MUST(net_tcp_receive(c, buf, 100) == 100); SILENT();
    IN(ACK, bytes + 16384, 1); peer_seq++; OUT(o.ack == peer_seq && o.wnd == 0);    /* a question that fits into room we have not announced */
    MUST(net_tcp_receive(c, buf, 5000) == 5000); OUT(o.flags == ACK && o.wnd == 5099);
    MUST(reads(c, bytes + 5100, NET_BUFFER - 5099)); OUT(o.wnd == NET_BUFFER);
    MUST(net_tcp_receive(c, buf, 1) == NET_WAIT);
    net_tcp_release(c);
    /* The room that comes with a newer confirmation counts, also if its segment was overtaken by a later one
     * (found by the virtual laboratory). Before, we went on with the old room and sent more than was allowed. */
    reset_all(); listener = NULL;
    c = call_in(1000);
    seg_in(peer_port, my_port, peer_seq + 500, my_seq, ACK, 2000, bytes + 500, 10, 0); OUT(o.ack == peer_seq);
    MUST(net_tcp_send(c, bytes, 5000) == 5000);
    OUT(o.seq == my_seq && o.n == 1000); OUT(o.seq == my_seq + 1000 && o.n == 1000); SILENT();
    my_seq += 2000; seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 0, NULL, 0, 0); SILENT();
    seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 1000, NULL, 0, 0); OUT(o.seq == my_seq && o.n == 1000); SILENT();
    net_tcp_release(c);
}
static void rules_order(void) {
    reset_all(); listener = NULL;
    struct net_tcp *c = call_in(1460);
    uint32_t base = peer_seq;
#define PIECE(from, to) do { peer_seq = base + (from); IN(ACK, bytes + (from), (to) - (from)); } while (0)
    PIECE(100, 200); OUT(o.ack == base); PIECE(300, 400); OUT(o.ack == base); PIECE(150, 350); OUT(o.ack == base && c->ranges == 1);
    PIECE(0, 100); OUT(o.ack == base + 400 && !c->ranges);
    PIECE(50, 450); OUT(o.ack == base + 450); PIECE(0, 450); OUT(o.ack == base + 450);
    /* Nine holes are one too many. The ninth piece is sent again later; nothing is lost. */
    for (int i = 0; i < 9; i++) { PIECE(500 + i * 100, 550 + i * 100); OUT(o.ack == base + 450); }
    MUST(c->ranges == 8);
    PIECE(450, 1400); OUT(o.ack == base + 1400 && !c->ranges);
    /* Data outside the window is not taken, however it is cut. */
    PIECE(17000, 18000); OUT(o.ack == base + 1400); MUST(!c->ranges);
    PIECE(16000, 17000); OUT(o.ack == base + 1400); MUST(c->ranges == 1 && c->range[0].end == base + NET_BUFFER);
    for (int at = 1400; at < 16000; at += 1000) PIECE(at, at + 1000 > 16000 ? 16000 : at + 1000);
    work(); while (seg_out(&o)) { }
    MUST(o.ack == base + NET_BUFFER && o.wnd == 0 && reads(c, bytes, NET_BUFFER));
    work(); while (seg_out(&o)) { }
    /* The end arrives before the last data. */
    base += NET_BUFFER;
    peer_seq = base + 10; IN(ACK | FIN, bytes + 10, 5); OUT(o.ack == base);
    peer_seq = base; IN(ACK, bytes, 10); OUT(o.ack == base + 16); MUST(c->state == NET_CLOSE_WAIT && reads(c, bytes, 15));
    char b;
    MUST(net_tcp_receive(c, &b, 1) == 0);
    /* Nothing comes after the end. */
    peer_seq = base + 16; IN(ACK, "zzz", 3); OUT(o.ack == base + 16); MUST(net_tcp_receive(c, &b, 1) == 0);
    MUST(net_tcp_send(c, "bye", 3) == 3); OUT(o.n == 3);
    net_tcp_release(c); OUT(o.flags & FIN); my_seq = o.seq + 1; MUST(c->state == NET_LAST_ACK);
    IN(ACK, NULL, 0); MUST(!c->used && !pages); SILENT();
    /* The same while the end is known but data before it is still missing. */
    c = call_in(1460); base = peer_seq;
    peer_seq = base + 10; IN(ACK | FIN, bytes + 10, 5); OUT(o.ack == base);
    peer_seq = base + 15; IN(ACK, "zzzz", 4); OUT(o.ack == base); peer_seq = base + 16; IN(ACK, "zzzz", 4); OUT(o.ack == base);
    peer_seq = base; IN(ACK, bytes, 10); OUT(o.ack == base + 16); MUST(c->state == NET_CLOSE_WAIT && reads(c, bytes, 15) && net_tcp_receive(c, &b, 1) == 0);
    net_tcp_release(c); OUT(o.flags & FIN); my_seq = o.seq + 1; peer_seq = base + 16; IN(ACK, NULL, 0); MUST(!c->used && !pages); SILENT();
}
static void rules_close(void) {
    struct net_tcp *c;
    char b;
    /* We close first. */
    reset_all(); listener = NULL; c = call_in(1460);
    MUST(net_tcp_send(c, "end", 3) == 3); net_tcp_release(c);
    OUT(o.n == 3 && (o.flags & FIN) && c->state == NET_FIN_WAIT_1);
    my_seq += 3; IN(ACK, NULL, 0); MUST(c->state == NET_FIN_WAIT_1); SILENT();
    now += 1000; OUT((o.flags & FIN) && o.seq == my_seq && !o.n); my_seq++;
    IN(ACK, NULL, 0); MUST(c->state == NET_FIN_WAIT_2);
    IN(ACK | FIN, NULL, 0); peer_seq++; OUT(o.flags == ACK && o.ack == peer_seq); MUST(c->state == NET_TIME_WAIT && !pages);
    now += 20000; work(); peer_seq--; IN(ACK | FIN, NULL, 0); peer_seq++; OUT(o.flags == ACK && o.ack == peer_seq);    /* our last answer was lost */
    IN(RST, NULL, 0); MUST(c->used);
    now += 29990; SILENT(); MUST(c->used); now += 10; SILENT(); MUST(!c->used);
    /* A new call with a later number may use the same ports at once; an older one may not. */
    c = call_in(1460); net_tcp_release(c); OUT(o.flags & FIN); my_seq++; IN(ACK | FIN, NULL, 0); peer_seq++; OUT(o.flags == ACK); MUST(c->state == NET_TIME_WAIT);
    seg_in(peer_port, 8080, peer_seq - 5000, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == ACK && o.ack == peer_seq);
    seg_in(peer_port, 8080, peer_seq + 5000, 0, SYN, 1000, NULL, 0, 0); OUT(o.flags == (SYN | ACK) && o.ack == peer_seq + 5001);
    /* Both close at once. */
    reset_all(); listener = NULL; c = call_in(1460);
    net_tcp_release(c); OUT(o.flags & FIN);
    IN(ACK | FIN, NULL, 0); peer_seq++; OUT(o.flags == ACK && o.ack == peer_seq); MUST(c->state == NET_CLOSING);
    my_seq++; IN(ACK, NULL, 0); MUST(c->state == NET_TIME_WAIT); SILENT();
    /* We finish sending, but still read. */
    reset_all(); listener = NULL; c = call_out(1460);
    net_tcp_finish(c); MUST(net_tcp_send(c, "x", 1) == E_PIPE); OUT(o.flags & FIN); my_seq++;
    IN(ACK, "more", 4); peer_seq += 4; OUT(o.ack == peer_seq); MUST(c->state == NET_FIN_WAIT_2 && reads(c, "more", 4) && net_tcp_receive(c, &b, 1) == NET_WAIT);
    IN(ACK | FIN, "last", 4); peer_seq += 5; OUT(o.ack == peer_seq); MUST(c->state == NET_TIME_WAIT);
    now += 60000; SILENT(); MUST(c->state == NET_CLOSED && reads(c, "last", 4) && net_tcp_receive(c, &b, 1) == 0); net_tcp_release(c); MUST(!c->used && !pages);
    /* Closing with unread data, and data for a program that has left, are answered with a reset. */
    c = call_in(1460); IN(ACK, "unread", 6); peer_seq += 6; OUT(o.ack == peer_seq); net_tcp_release(c); OUT((o.flags & RST) && o.seq == my_seq); MUST(!c->used && !pages);
    c = call_in(1460); net_tcp_release(c); OUT(o.flags & FIN); my_seq++; IN(ACK, "late", 4); OUT((o.flags & RST) && o.seq == my_seq); MUST(!c->used && !pages);
    /* A partner that never finishes cannot keep the memory. */
    c = call_in(1460); net_tcp_release(c); OUT(o.flags & FIN); my_seq++; IN(ACK, NULL, 0); MUST(c->state == NET_FIN_WAIT_2 && pages == 2);
    now += 60000; OUT(o.flags & RST); MUST(!c->used && !pages);
    c = call_in(1460); MUST(net_tcp_send(c, bytes, 100) == 100); net_tcp_release(c); work();
    for (int i = 0; i < 6100 && c->used; i++) { now += 10; work(); while (seg_out(&o)) if (!(o.flags & RST)) seg_in(peer_port, my_port, peer_seq, my_seq, ACK, 0, NULL, 0, 0); }
    MUST(!c->used && !pages);
}
static void rules_reset(void) {
    reset_all(); listener = NULL;
    struct net_tcp *c = call_in(1460);
    char b;
    MUST(net_tcp_send(c, "data", 4) == 4); OUT(o.n == 4); my_seq += 4;
    uint32_t right = peer_seq;
    peer_seq = right + 1; IN(RST, NULL, 0); OUT(o.flags == ACK && o.ack == right && !c->error);
    peer_seq = right + 16000; IN(RST | ACK, NULL, 0); OUT(o.flags == ACK && !c->error);
    peer_seq = right + 17000; IN(RST, NULL, 0); SILENT(); peer_seq = right - 1; IN(RST, NULL, 0); SILENT(); MUST(!c->error);
    peer_seq = right; IN(SYN, NULL, 0); OUT(o.flags == ACK && !c->error); peer_seq = right + 9; IN(SYN | ACK, NULL, 0); OUT(o.flags == ACK && !c->error);
    peer_seq = right; seg_in(peer_port, my_port, right, 0, 0, 1000, "x", 1, 0); SILENT(); MUST(!c->rx_len);    /* no confirmation in it: ignored */
    IN(RST, NULL, 0); SILENT();
    MUST(c->error == E_RESET && net_tcp_receive(c, &b, 1) == E_RESET && net_tcp_send(c, "x", 1) == E_RESET && !pages);
    net_tcp_release(c); MUST(!c->used);
    /* Odd answers are limited: a stranger cannot use us as an amplifier. */
    c = call_in(1460); peer_seq += 5; now += 1000 - now % 1000;
    int n = 0;
    for (int i = 0; i < 1000; i++) IN(RST, NULL, 0);
    for (work(); seg_out(&o);) n++;
    MUST(n == 200);
    net_tcp_release(c);
}
static void rules_flood(void) {
    struct net_tcp *c;
    reset_all(); listener = NULL;
    MUST(!net_tcp_listen(1, 8080, &listener));
    for (uint32_t i = 0; i < 5000; i++) { seg_in((uint16_t)(1000 + i), 8080, i, 0, SYN, 1000, NULL, 0, 1460); check_all(); sent_at = sent_n; }
    MUST(!pages);
    /* The table is full of false callers. A real one still gets in, without having been stored. */
    static const uint16_t sizes[][2] = {{0, 536}, {1300, 1200}, {1460, 1460}, {1410, 1400}};
    for (int i = 0; i < 4; i++) {
        uint16_t port = (uint16_t)(20000 + i);
        seg_in(port, 8080, 77, 0, SYN, 1000, NULL, 0, sizes[i][0]); OUT(o.flags == (SYN | ACK) && o.ack == 78 && o.mss == 1460);
        uint32_t theirs = o.seq + 1;
        seg_in(port, 8080, 78, theirs + 8, ACK, 1000, NULL, 0, 0); OUT(o.flags == RST);
        seg_in(port, 8080, 79, theirs, ACK, 1000, NULL, 0, 0); OUT(o.flags == RST);
        seg_in((uint16_t)(port + 10), 8080, 78, theirs, ACK, 1000, NULL, 0, 0); OUT(o.flags == RST);
        MUST(net_tcp_accept(1, listener, &c) == NET_WAIT);
        if (i == 3) { now += 130000; seg_in(port, 8080, 78, theirs, ACK, 1000, NULL, 0, 0); while (seg_out(&o)) { } MUST(net_tcp_accept(1, listener, &c) == NET_WAIT); break; }
        if (i == 1) now += 60000;
        seg_in(port, 8080, 78, theirs, ACK, 1000, "cookie", 6, 0);
        MUST(!net_tcp_accept(1, listener, &c) && c->mss == sizes[i][1] && reads(c, "cookie", 6));
        net_tcp_release(c);
        if (i == 1) for (uint32_t k = 0; k < 40; k++) seg_in((uint16_t)(3000 + k), 8080, k, 0, SYN, 1000, NULL, 0, 0);
        work(); while (seg_out(&o)) { }
    }
    /* Complete calls that nobody accepts are limited too. */
    reset_all(); listener = NULL;
    MUST(!net_tcp_listen(1, 8080, &listener));
    for (uint16_t i = 0; i < 60; i++) {
        seg_in((uint16_t)(500 + i), 8080, 1, 0, SYN, 1000, NULL, 0, 0); work();
        if (seg_out(&o)) { MUST(o.flags == (SYN | ACK)); seg_in((uint16_t)(500 + i), 8080, 2, o.seq + 1, ACK, 1000, NULL, 0, 0); }
        check_all();
    }
    MUST(pages == 2 * NET_TCP_BACKLOG);
    net_listener_release(listener); MUST(!pages); int n = 0; while (seg_out(&o)) n += !!(o.flags & RST); MUST(n == NET_TCP_BACKLOG);
    /* Programs that leave many slow connections behind: the oldest are cut off. */
    reset_all(); listener = NULL;
    for (int i = 0; i < 60; i++) { c = call_in(1460); net_tcp_release(c); check_all(); work(); while (seg_out(&o)) { } }
    MUST(pages == 2 * NET_TCP_LEAVING);
}

static void rules_arp(void) {
    reset_all();
    static const uint8_t evil[6] = {2, 6, 6, 6, 6, 6};
    answer_arp = false;
    arp_reply(PEER, evil);                  /* not asked for */
    struct net_udp *u;
    MUST(!net_udp_open(1, 4000, 0, 0, &u) && net_udp_send(u, PEER, 9, "one", 3) == 3 && net_udp_send(u, PEER, 9, "two", 3) == 3);
    MUST(arp_wanted == PEER && sent_n - sent_at == 1);
    arp_reply(GATE, evil); MUST(sent_n - sent_at == 1);
    arp_reply(PEER, peer_mac); MUST(sent_n - sent_at == 2 && !memcmp(sent[(sent_n - 1) % SENT].f, peer_mac, 6) && !memcmp(sent[(sent_n - 1) % SENT].f + 42, "two", 3));
    arp_reply(PEER, evil);                  /* the question has been answered already */
    MUST(net_udp_send(u, PEER, 9, "x", 1) == 1 && !memcmp(sent[(sent_n - 1) % SENT].f, peer_mac, 6));
    sent_at = sent_n; arp_wanted = 0;
    now += 46000; net_udp_send(u, PEER, 9, "x", 1); MUST(arp_wanted == PEER && sent_n - sent_at == 2);  /* asks again early, still knows it */
    now += 15000; sent_at = sent_n; net_udp_send(u, PEER, 9, "x", 1); MUST(sent_n - sent_at == 1 && get16(sent[sent_at % SENT].f + 12) == 0x0806);   /* forgotten */
    for (int i = 0; i < 10; i++) { now += 1000; net_arp_timers(now); }
    MUST(sent_n - sent_at == 3);            /* three questions, then silence */
    sent_at = sent_n; net_udp_send(u, 0x08080808, 9, "x", 1); MUST(arp_wanted == GATE);      /* far away: through the gateway */
    arp_reply(GATE, peer_mac); sent_at = sent_n;
    for (uint32_t i = 10; i < 200; i++) net_udp_send(u, 0x0a000000 | i, 9, "x", 1);         /* many others must not push it out */
    sent_at = sent_n; net_udp_send(u, 0x08080808, 9, "x", 1); MUST(sent_n - sent_at == 1 && get16(sent[sent_at % SENT].f + 12) == 0x0800);
    now += 30000;                           /* other known neighbours either, although their entries end later */
    for (uint32_t i = 10; i < 60; i++) { net_udp_send(u, 0x0a000000 | i, 9, "x", 1); arp_reply(0x0a000000 | i, peer_mac); }
    sent_at = sent_n; net_udp_send(u, 0x08080808, 9, "x", 1); MUST(sent_n - sent_at == 1 && get16(sent[sent_at % SENT].f + 12) == 0x0800);
    MUST(net_udp_send(u, 0xffffffff, 9, "x", 1) == E_INVAL);
    net_udp_release(u); MUST(!pages);
}

static uint8_t dhcp_sent[400];
static bool dhcp_out(int kind) {
    bool found = false;
    for (; sent_at != sent_n; sent_at++) {
        const uint8_t *f = sent[sent_at % SENT].f;
        if (get16(f + 12) != 0x0800 || f[23] != 17 || get16(f + 36) != 67) continue;
        memcpy(dhcp_sent, f + 42, 300);
        found = dhcp_sent[242] == kind;
    }
    return found;
}
static uint32_t dhcp_mask = 0xffffff00;
static void dhcp_in(int kind, uint32_t addr, uint32_t server, uint32_t lease) {
    uint8_t m[300] = {2, 1, 6};
    memcpy(m + 4, dhcp_sent + 4, 4); put32(m + 16, addr); memcpy(m + 28, my_mac, 6); put32(m + 236, 0x63825363);
    uint8_t o_[] = {53, 1, (uint8_t)kind, 54, 4, 0, 0, 0, 0, 1, 4, 255, 255, 255, 0, 3, 4, 10, 0, 0, 1, 6, 4, 10, 0, 0, 3, 51, 4, 0, 0, 0, 0, 255};
    put32(o_ + 5, server); put32(o_ + 11, dhcp_mask); put32(o_ + 29, lease);
    memcpy(m + 240, o_, sizeof o_);
    udp_in(server, 67, 0xffffffff, 68, m, 280);
}
static void rules_dhcp(void) {
    reset_all();
    net_if.addr = net_if.mask = net_if.gateway = net_if.dns = 0;
    net_dhcp_start(); MUST(dhcp_out(1));
    now += 990; work(); MUST(!dhcp_out(1)); now += 10; work(); MUST(dhcp_out(1));
    dhcp_in(5, ME, GATE, 3600); MUST(!net_if.addr);         /* an answer to a question not asked yet */
    dhcp_sent[4] ^= 1; dhcp_in(2, ME, GATE, 3600); dhcp_sent[4] ^= 1; MUST(!dhcp_out(3));       /* an answer for somebody else */
    static const uint32_t odd[] = {0xff00ff00, 0xffffff01, 0x7fffff00, 0};      /* ones, then zeros; nothing else is a mask */
    for (int i = 0; i < 4; i++) { uint64_t bad = net_count.bad; dhcp_mask = odd[i]; dhcp_in(2, ME, GATE, 3600); MUST(!dhcp_out(3) && net_count.bad == bad + 1); }
    dhcp_mask = 0xffffff00;
    uint8_t m[256] = {2, 1, 6};             /* an offer whose last option is too short, and one that a program of our own made up */
    memcpy(m + 4, dhcp_sent + 4, 4); put32(m + 16, ME); memcpy(m + 28, my_mac, 6); put32(m + 236, 0x63825363);
    memcpy(m + 240, "\x35\1\2\x36\4\n\0\0\1\1\0", 11); udp_in(GATE, 67, 0xffffffff, 68, m, 251); MUST(!dhcp_out(3));
    memcpy(m + 249, "\1\4\xff\0\0\0\xff", 7);
    struct net_udp *u;
    MUST(!net_udp_open(1, 67, 0, 0, &u) && net_udp_send(u, NET_LOCALHOST, 68, m, 256) == 256); while (net_loop_step()) { } MUST(!dhcp_out(3)); net_udp_release(u);
    udp_in(GATE, 67, 0xffffffff, 68, m, 256); MUST(dhcp_out(3)); net_dhcp_start(); MUST(dhcp_out(1));     /* it was a good one */
    dhcp_in(2, ME, GATE, 3600); MUST(dhcp_out(3) && dhcp_sent[243] == 50 && get32(dhcp_sent + 245) == ME && !net_if.addr);
    dhcp_in(5, ME + 1, GATE, 3600); MUST(!net_if.addr); dhcp_in(5, ME, GATE + 7, 3600); MUST(!net_if.addr);
    dhcp_in(5, ME, GATE, 3600); MUST(net_if.addr == ME && net_if.mask == 0xffffff00 && net_if.gateway == GATE && net_if.dns == GATE + 2 && net_lease_left() == 3600);
    dhcp_in(5, ME + 1, GATE, 3600); MUST(net_if.addr == ME);
    /* Renewed at half time; the address stays usable meanwhile and is given up at the end. */
    struct net_tcp *c = call_out(1460);
    now += 1799000; work(); MUST(!dhcp_out(3)); now += 2000; work(); MUST(dhcp_out(3) && get32(dhcp_sent + 12) == ME && dhcp_sent[243] == 55);
    dhcp_in(5, ME, GATE, 3600); MUST(net_lease_left() == 3600 && !c->error);
    now += 1801000; work(); MUST(dhcp_out(3)); now += 1700000; work(); MUST(net_if.addr == ME && !c->error);
    now += 100000; work(); MUST(!net_if.addr && c->error == E_NONET && dhcp_out(1)); net_tcp_release(c);
    /* A refusal starts again; a different address ends connections. */
    dhcp_in(2, ME, GATE, 0xffffffff); MUST(dhcp_out(3)); dhcp_in(6, 0, GATE, 0); MUST(dhcp_out(1) && !net_if.addr);
    dhcp_in(2, ME, GATE, 0xffffffff); MUST(dhcp_out(3)); dhcp_in(5, ME, GATE, 0xffffffff); MUST(net_if.addr == ME && net_lease_left() == NET_NEVER);
    now += 1UL << 40; work(); MUST(net_if.addr == ME && !dhcp_out(3));
}

static uint8_t dns_sent[600];
static size_t dns_length;
static uint16_t dns_port;
static bool dns_out(void) {
    bool found = false;
    for (; sent_at != sent_n; sent_at++) {
        const uint8_t *f = sent[sent_at % SENT].f;
        if (get16(f + 12) != 0x0800 || f[23] != 17 || get16(f + 36) != 53) continue;
        dns_length = get16(f + 38) - 8u; dns_port = get16(f + 34);
        memcpy(dns_sent, f + 42, dns_length); found = true;
    }
    return found;
}
static void rules_dns(void) {
    uint32_t a;
    static const char *const bad[] = {"", "1", "1.2.3", "1.2.3.4.5", "1.2.3.256", "01.2.3.4", "1..2.3", "1.2.3.4 ", "0x1.2.3.4", "1.2.3.1000", "a.b.c.d", ".1.2.3"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) MUST(!net_parse_addr(bad[i], &a));
    MUST(net_parse_addr("10.0.2.255", &a) && a == 0x0a0002ff && net_parse_addr("0.0.0.0", &a) && !a);
    reset_all(); work();
    struct net_query *q, *more[8];
    char name[300];
    memset(name, 'a', 299); name[299] = 0; MUST(net_dns_start(name, &q) == E_INVAL);
    name[63] = '.'; name[127] = '.'; name[191] = '.'; name[253] = 0; MUST(!net_dns_start(name, &q)); q->used = false;   /* the longest possible */
    name[253] = 'a'; name[254] = 0; MUST(net_dns_start(name, &q) == E_INVAL);
    MUST(!net_dns_start("Www.Example.org.", &q)); work(); MUST(dns_out() && dns_length == 33 && !memcmp(dns_sent + 12, "\3www\7example\3org", 17));
    /* Asked again after 1, 2 and 4 seconds, then given up. */
    int n = 0;
    for (int i = 0; i < 2000 && !q->done; i++) { now += 10; work(); n += dns_out(); }
    MUST(n == 3 && q->error == E_TIMEDOUT); q->used = false;
    for (int i = 0; i < 8; i++) MUST(!net_dns_start("x.y", &more[i]));
    MUST(net_dns_start("x.y", &q) == E_LIMIT);
    for (int i = 0; i < 8; i++) { for (int k = 0; k < i; k++) MUST(more[i]->port != more[k]->port); more[i]->used = false; }
    /* Every way to cut a good answer short is refused without reading past its end. */
    MUST(!net_dns_start("a.b", &q)); work(); MUST(dns_out());
    uint8_t m[100] = {0};
    memcpy(m, dns_sent, dns_length); m[2] = 0x81; m[3] = 0x80; m[7] = 2;
    static const uint8_t tail[] = {0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 9, 0, 4, 1, 'c', 0xc0, 14, 1, 'c', 1, 'b', 0, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 9, 8, 7, 6};
    memcpy(m + dns_length, tail, sizeof tail);
    size_t whole = dns_length + sizeof tail;
    for (size_t cut = 0; cut < whole; cut++) { uint8_t *exact = malloc(cut ? cut : 1); memcpy(exact, m, cut); MUST(net_dns_input(GATE, 53, dns_port, exact, cut)); free(exact); MUST(!q->done); }
    udp_in(GATE, 53, ME, dns_port, m, whole); MUST(q->done && !q->error && q->addr == 0x09080706); q->used = false;
    MUST(!net_dns_input(GATE, 53, dns_port, m, whole));
}
static bool echoed(const uint8_t *mac, uint32_t dst, uint8_t code) {    /* is this ping answered? */
    uint8_t m[8] = {8, code};
    put16(m + 2, net_sum_end(net_sum(0, m, 8)));
    sent_at = sent_n; to_mac = mac; ip_in(PEER, dst, 1, m, 8); to_mac = my_mac;
    bool found = false;
    for (; sent_at != sent_n; sent_at++) found |= get16(sent[sent_at % SENT].f + 12) == 0x0800 && sent[sent_at % SENT].f[23] == 1;
    return found;
}
static int icmp_out(int kind, uint8_t *copy) {          /* how many ICMP messages of this kind left, and the last one (64 bytes) */
    int n = 0;
    for (work(); sent_at != sent_n; sent_at++) {
        const uint8_t *f = sent[sent_at % SENT].f;
        if (get16(f + 12) != 0x0800 || f[23] != ICMP || f[34] != kind) continue;
        n++;
        if (copy) memcpy(copy, f + 34, 64);
    }
    return n;
}
static void icmp_in(uint32_t src, uint8_t *m) { put16(m + 2, 0); put16(m + 2, net_sum_end(net_sum(0, m, 64))); ip_in(src, ME, ICMP, m, 64); }
static void ip_raw(const uint8_t *p, size_t n) {        /* with whatever header the caller made */
    uint8_t f[200] = {0};
    memcpy(f, my_mac, 6); memcpy(f + 6, peer_mac, 6); put16(f + 12, 0x0800); memcpy(f + 14, p, n);
    feed(f, 14 + n);
}
static void rules_ping(void) {
    reset_all();
    uint8_t m[64], p[84] = {0x45, 0, 0, 84, 0, 0, 0, 0, 9, ICMP};
    /* We ask. Only the answer to this very question counts: same partner, same two numbers. */
    struct net_ping *q = net_ping_start(PEER);
    MUST(icmp_out(8, m) == 1); m[0] = 0;
    icmp_in(PEER + 1, m); MUST(!q->answered);
    m[5] ^= 1; icmp_in(PEER, m); m[5] ^= 1; MUST(!q->answered);
    m[7] ^= 1; icmp_in(PEER, m); m[7] ^= 1; MUST(!q->answered);
    icmp_in(PEER, m); MUST(q->answered); q->used = false;
    /* We are asked. No answer if the header has a wrong checksum or the packet is longer than its frame. */
    put32(p + 12, PEER); put32(p + 16, ME); put16(p + 10, net_sum_end(net_sum(0, p, 20))); p[20] = 8; put16(p + 22, net_sum_end(net_sum(0, p + 20, 64)));
    ip_raw(p, 84); MUST(icmp_out(0, m) == 1);
    uint64_t was = net_count.bad;
    p[10] ^= 1; ip_raw(p, 84); p[10] ^= 1; MUST(!icmp_out(0, m) && net_count.bad == was + 1);
    ip_raw(p, 83); MUST(!icmp_out(0, m) && net_count.bad == was + 2);
    /* Packets to ourselves wait in a queue. A full queue takes no more, and those that wait stay as they were. */
    was = net_count.dropped;
    for (int i = 0; i < LOOP_SLOTS; i++) { memset(NET_IP_DATA, i, 4); MUST(net_ip_send(ME, ME, 99, 4)); }
    memset(NET_IP_DATA, 77, 4); MUST(!net_ip_send(ME, ME, 99, 4) && net_count.dropped == was + 1);
    for (unsigned i = 0; i < LOOP_SLOTS; i++) MUST(loop[(loop_first + i) % LOOP_SLOTS].data[IP_HEAD] == i);
    int n = 0;
    while (net_loop_step()) n++;
    MUST(n == LOOP_SLOTS && !pages);
}
static void rules_ip(void) {
    reset_all();
    struct net_udp *u, *v;
    uint8_t buf[2000];
    uint32_t from;
    uint16_t port;
    MUST(!net_udp_open(1, 500, 0, 0, &u) && !net_udp_open(1, 501, PEER, 9, &v));
    udp_in(PEER, 9, ME, 500, (uint8_t *)bytes, NET_UDP_MAX); MUST(net_udp_receive(u, buf, sizeof buf, &from, &port) == NET_UDP_MAX && from == PEER && port == 9);
    udp_in(PEER, 8, ME, 501, (uint8_t *)"no", 2); udp_in(PEER + 1, 9, ME, 501, (uint8_t *)"no", 2); MUST(net_udp_receive(v, buf, 9, &from, &port) == NET_WAIT);
    udp_in(PEER, 9, ME, 501, (uint8_t *)"yes", 3); MUST(net_udp_receive(v, buf, 2, &from, &port) == 2 && net_udp_receive(v, buf, 9, &from, &port) == NET_WAIT);
    for (int i = 0; i < 50; i++) udp_in(PEER, 9, ME, 500, (uint8_t *)&i, 4);
    MUST(u->count == NET_UDP_QUEUE);
    while (u->count) net_udp_receive(u, buf, 9, &from, &port);
    /* A datagram with a wrong checksum is dropped; one without a checksum is allowed. */
    uint8_t d[12] = {0, 9, 500 >> 8, 500 & 255, 0, 12, 0, 0, 'd', 'a', 't', 'a'};
    uint16_t sum = net_sum_end(net_sum(net_pseudo_sum(PEER, ME, 17, 12), d, 12));
    uint64_t bad = net_count.bad;
    put16(d + 6, sum ^ 1u); ip_in(PEER, ME, 17, d, 12); MUST(!u->count && net_count.bad == bad + 1);
    put16(d + 6, sum); ip_in(PEER, ME, 17, d, 12); put16(d + 6, 0); ip_in(PEER, ME, 17, d, 12); MUST(u->count == 2);
    net_udp_release(u); net_udp_release(v); MUST(!pages);
    /* Frames for another machine are not ours, and nobody can make us shout: no answer to a ping for everybody. */
    static const uint8_t other_mac[6] = {2, 0, 0, 0, 0, 9}, all_mac[6] = {255, 255, 255, 255, 255, 255};
    echoed(my_mac, ME, 0); work();          /* the first one only asks who the visitor is */
    MUST(echoed(my_mac, ME, 0) && !echoed(my_mac, ME, 1) && !echoed(other_mac, ME, 0) && !echoed(my_mac, ME | 255, 0));
    MUST(!echoed(all_mac, ME, 0) && !echoed(all_mac, ME | 255, 0) && !echoed(all_mac, 0xffffffff, 0) && echoed(my_mac, ME, 0));
    /* A packet to ourselves never touches the cable, and one from the cable may not claim to come from us. */
    sent_at = sent_n; struct net_ping *p = net_ping_start(ME); while (net_loop_step()) { } MUST(p->answered && sent_at == sent_n); p->used = false;
    uint64_t was = net_count.bad;
    udp_in(ME, 1, ME, 500, buf, 1); udp_in(NET_LOCALHOST, 1, ME, 500, buf, 1); udp_in(PEER, 1, NET_LOCALHOST, 500, buf, 1); udp_in(0xffffffff, 1, ME, 500, buf, 1); udp_in(0, 1, ME, 500, buf, 1); udp_in(0x0a0000ff, 1, ME, 500, buf, 1);
    MUST(net_count.bad == was + 6);
    static const uint8_t zero[16] = {0};
    uint64_t key[2] = {0x0706050403020100UL, 0x0f0e0d0c0b0a0908UL}, text[1] = {0x0706050403020100UL};
    MUST(net_hash(key, text, 1) == 0x93f5f5799a932462UL && net_hash(key, text, 0) == 0x726fdb47dd0e0e31UL);     /* published test values */
    MUST(net_sum_end(net_sum(0, zero, 16)) == 0xffff);
}

/* ---- transfers between two ends of our own code over a bad link ---- */
struct end { struct net_tcp *c; uint64_t written, read, amount; uint32_t wseed, rseed; bool finished, ended; };
static uint8_t stream(uint32_t *seed) { *seed = *seed * 1103515245u + 12345u; return (uint8_t)(*seed >> 16); }
static bool pump(struct end *e) {           /* a program with irregular habits; true while it is not done */
    uint8_t buf[3000];
    if (roll(3) && e->written < e->amount) {
        size_t n = net_min(1 + roll(roll(4) ? 3000 : 5), e->amount - e->written);
        uint32_t s = e->wseed;
        for (size_t i = 0; i < n; i++) buf[i] = stream(&s);
        int64_t rc = net_tcp_send(e->c, buf, n);
        if (rc == NET_WAIT) rc = 0;
        if (rc < 0) DIE("send failed: %ld", (long)rc);
        for (int64_t i = 0; i < rc; i++) stream(&e->wseed);
        e->written += (uint64_t)rc;
    }
    if (e->written == e->amount && !e->finished) { net_tcp_finish(e->c); e->finished = true; }
    if (roll(3)) {
        int64_t rc = net_tcp_receive(e->c, buf, 1 + roll(3000));
        if (rc == 0) e->ended = true;
        else if (rc != NET_WAIT) {
            if (rc < 0) DIE("receive failed: %ld", (long)rc);
            for (int64_t i = 0; i < rc; i++) if (buf[i] != stream(&e->rseed)) DIE("wrong byte at %lu", (unsigned long)(e->read + (uint64_t)i));
            e->read += (uint64_t)rc;
        }
    }
    return !e->finished || !e->ended;
}
/* One wrong bit is always found by the checksum. Two can cancel out (that is a real limit of TCP), so
 * a packet is damaged only once. */
static bool intact(unsigned at) {
    const uint8_t *p = loop[at].data;
    size_t n = loop[at].length;
    return n >= 40 && get16(p + 2) == n && !net_sum_end(net_sum(0, p, 20)) && !net_sum_end(net_sum(net_pseudo_sum(get32(p + 12), get32(p + 16), p[9], n - 20), p + 20, n - 20));
}
static void bad_link(unsigned loss, unsigned repeat, unsigned shuffle, unsigned damage) {
    for (unsigned i = 0; i < loop_count; i++) {
        unsigned at = (loop_first + i) % LOOP_SLOTS, other = (loop_first + roll(loop_count)) % LOOP_SLOTS;
        if (roll(1000) < shuffle) { static uint8_t t[sizeof loop[0]]; memcpy(t, &loop[at], sizeof t); memcpy(&loop[at], &loop[other], sizeof t); memcpy(&loop[other], t, sizeof t); }
        if (roll(1000) < damage && intact(at)) loop[at].data[roll((unsigned)loop[at].length)] ^= (uint8_t)(1u << roll(8));
        if (roll(1000) < repeat && loop_count < LOOP_SLOTS) loop[(loop_first + loop_count++) % LOOP_SLOTS] = loop[at];
        if (roll(1000) < loss) loop[at].length = 0;
    }
}
static void links(int rounds) {
    uint64_t resent = 0;
    for (int round = 0; round < rounds; round++) {
        reset_all();
        struct end e[6];
        struct net_listener *l;
        unsigned loss = roll(4) ? roll(150) : 0, repeat = roll(100), shuffle = roll(300), damage = roll(2) ? roll(40) : 0;
        int pairs = 1 + (int)roll(3);
        uint64_t before = net_count.resent;
        MUST(!net_tcp_listen(1, 80, &l));
        if (roll(2)) forced_random = 0xffffffffffffff00UL - roll(20000);     /* sequence numbers that wrap */
        for (int i = 0; i < pairs; i++) {
            int rc = 0;
            do {                            /* a very bad link may even stop the opening */
                forced_random = forced_random ? forced_random - 77 : 0;
                MUST(!(rc = net_tcp_connect(1, NET_LOCALHOST, 80, &e[2 * i].c)));
                forced_random = 0;
                while ((rc = net_tcp_connected(e[2 * i].c)) == NET_WAIT) { net_loop_step(); now += 10; work(); if (roll(100) < 5) bad_link(loss, 0, 0, 0); }
                if (rc) net_tcp_release(e[2 * i].c);
            } while (rc);
            for (int k = 0; net_tcp_accept(1, l, &e[2 * i + 1].c) == NET_WAIT; k++) { MUST(k < 10000); net_loop_step(); now += 10; work(); }
            e[2 * i].amount = roll(5) ? roll(60000) : 0; e[2 * i + 1].amount = roll(5) ? roll(60000) : 0;
            for (int k = 0; k < 2; k++) { struct end *x = &e[2 * i + k]; x->written = x->read = 0; x->finished = x->ended = false; }
            e[2 * i].wseed = e[2 * i + 1].rseed = (uint32_t)dice(); e[2 * i].rseed = e[2 * i + 1].wseed = (uint32_t)dice();
        }
        uint64_t start = now;
        for (bool busy = true; busy;) {
            busy = false;
            for (int i = 0; i < 2 * pairs; i++) busy |= pump(&e[i]);
            bad_link(loss, repeat, shuffle, damage);
            for (unsigned k = 1 + roll(12); k && net_loop_step(); k--) check_all();
            if (!roll(3)) now += 10;
            blocked = !roll(20);
            work();
            if (now - start > 40000000) DIE("round %d: no progress, loss %u", round, loss);
        }
        blocked = false;
        for (int i = 0; i < 2 * pairs; i++) { MUST(e[i].read == e[i ^ 1].amount); net_tcp_release(e[i].c); }
        net_listener_release(l);
        for (int i = 0; i < 100000 && pages; i++) { while (net_loop_step()) { } now += 10; work(); }
        MUST(!pages);
        resent += net_count.resent - before;
    }
    printf("%d rounds, %lu segments sent again, no memory errors\n", rounds, (unsigned long)resent);
}

/* ---- hostile packets ---- */
static void repair(uint8_t *f, size_t n, bool l4) {     /* right checksums, so that the packet gets deeper */
    if (n < 34) return;
    uint8_t *p = f + 14;
    size_t head = (size_t)(p[0] & 15) * 4, total = get16(p + 2);
    if (head < 20 || head > n - 14) return;
    if (l4 && total > head && total <= n - 14) {
        uint8_t *d = p + head;
        size_t len = total - head, at = p[9] == 6 ? 16 : p[9] == 17 ? 6 : 2;
        if (len >= at + 2) {
            put16(d + at, 0);
            uint16_t sum = net_sum_end(net_sum(p[9] == 1 ? 0 : net_pseudo_sum(get32(p + 12), get32(p + 16), p[9], len), d, len));
            put16(d + at, sum);
        }
    }
    put16(p + 10, 0);
    put16(p + 10, net_sum_end(net_sum(0, p, head)));
}
static void packets(long count) {
    static uint8_t f[4096];
    struct net_tcp *held[24] = {0};
    struct net_udp *u[2];
    struct net_listener *l = NULL;
    struct net_query *q = NULL;
    struct net_ping *ping = NULL;
    long deep = 0;
    reset_all();
    net_if.addr = 0;
    net_dhcp_start();
    fail_pages = 0;
    MUST(!net_udp_open(5, 700, 0, 0, &u[0]) && !net_udp_open(5, 701, PEER, 9, &u[1]) && !net_tcp_listen(5, 8080, &l));
    for (long i = 0; i < count; i++) {
        if (!net_if.addr && roll(3)) { dhcp_out(0); dhcp_in(2, ME, GATE, 3600); dhcp_out(0); dhcp_in(5, ME, GATE, 3600); }
        size_t n;
        uint32_t a;
        unsigned kind = roll(10);
        memset(f, 0, sizeof f);
        memcpy(f, my_mac, 6); memcpy(f + 6, peer_mac, 6); put16(f + 12, 0x0800);
        uint8_t *p = f + 14, *d = p + 20;
        p[0] = 0x45; p[8] = 64; put32(p + 12, PEER); put32(p + 16, ME);
        if (kind < 6) {                     /* TCP, mostly close to what a connection expects */
            struct net_tcp *c = &net_conns[roll(roll(2) ? 12 : NET_TCP_TABLE)];
            size_t len = roll(3) ? 0 : roll(1461);
            static const uint8_t flags[] = {ACK, ACK, ACK, ACK | PSH, ACK | FIN, SYN, SYN | ACK, RST, RST | ACK, 0, 255};
            p[9] = 6;
            put16(d, c->used ? c->rport : roll(65536)); put16(d + 2, c->used ? c->lport : 8080);
            put32(d + 4, c->rcv_nxt + (roll(2) ? 0 : roll(3) ? roll(20000) - 2000 : (uint32_t)dice()));
            put32(d + 8, (roll(2) ? c->max : c->una) + (roll(4) ? 0 : roll(3000) - 1500));
            if (c->state == NET_SYN_SENT || c->state == NET_SYN_RECEIVED) put32(d + 8, c->iss + 1);
            if (c->used) put32(p + 12, c->raddr);
            d[12] = 0x50; d[13] = c->state == NET_SYN_SENT && roll(2) ? SYN | ACK : flags[roll(sizeof flags)]; put16(d + 14, roll(3) ? roll(65536) : 0);
            if (!roll(4)) { d[12] = (uint8_t)(roll(16) << 4); for (int k = 20; k < 60; k++) d[k] = (uint8_t)roll(roll(2) ? 5 : 256); }
            for (size_t k = 0; k < len; k++) d[60 + k] = (uint8_t)dice();
            n = 54 + (d[12] == 0x50 ? 0 : roll(41)) + len;
        } else if (kind < 9) {              /* UDP: answers for DHCP and DNS, or anything */
            size_t len = roll(600);
            uint8_t *m = d + 8;
            p[9] = 17;
            put16(d, roll(4) ? (kind == 7 ? 67 : 53) : roll(65536)); put16(d + 2, kind == 7 ? 68 : kind == 8 && q ? q->port : 700 + roll(2));
            for (size_t k = 0; k < len; k++) m[k] = (uint8_t)(roll(3) ? roll(4) : dice());
            if (kind == 7) {
                len = 240 + roll(60);
                m[0] = 2; m[1] = 1; m[2] = 6; memcpy(m + 4, dhcp_sent + 4, 4); put32(m + 16, ME); memcpy(m + 28, my_mac, 6); put32(m + 236, 0x63825363);
                m[240] = 53; m[241] = 1; m[242] = (uint8_t)(roll(3) ? 2 + 3 * roll(2) : 6); m[243] = 54; m[244] = 4; put32(m + 245, GATE); m[249] = 1; m[250] = 4; put32(m + 251, 0xffffff00); m[255] = (uint8_t)(roll(2) ? 255 : roll(60)); m[299] = 255;
            } else if (kind == 8 && q) {
                put32(p + 12, q->server); put16(m, q->id); m[2] = 0x81; m[3] = (uint8_t)(roll(6) ? 0x80 : roll(256)); put16(m + 4, 1); put16(m + 6, roll(5)); put32(m + 8, 0);
                memcpy(m + 12, q->name, q->length); size_t at = 12u + q->length; put32(m + at, 0x00010001);
                for (at += 4; at < 400 && roll(8);) {
                    if (roll(4)) put16(m + at, 0xc000 | roll(roll(3) ? 40 : 600)), at += 2; else { m[at++] = 1; m[at++] = 'x'; m[at++] = 0; }
                    put16(m + at, roll(2) ? 5 : 1); put16(m + at + 2, 1); put16(m + at + 8, 4); if (roll(2)) put16(m + at + 10, 0xc000 | roll(200)); at += 14;
                }
                len = at;
            }
            put16(d + 4, (uint32_t)(len + 8));
            n = 42 + len;
        } else if (roll(2)) { p[9] = 1; d[0] = roll(2) ? 8 : 0; if (ping) { put16(d + 4, ping->id); put16(d + 6, ping->seq); } n = 42 + roll(1400); }
        else { put16(f + 12, 0x0806); put16(p, 1); put16(p + 2, 0x0800); p[4] = 6; p[5] = 4; put16(p + 6, 1 + roll(2)); memcpy(p + 8, peer_mac, 6); put32(p + 14, 0x0a000000 | roll(30)); put32(p + 24, ME); n = 60; }
        if (n > 1514) n = 1514;
        put16(p + 2, get16(f + 12) == 0x0800 ? (uint32_t)(n - 14) : get16(p + 2));
        for (unsigned k = roll(2) ? 0 : roll(4); k; k--) f[roll((unsigned)n)] = (uint8_t)dice();
        if (get16(f + 12) == 0x0800 && roll(20)) repair(f, n, roll(20));
        if (!roll(30)) n = roll((unsigned)n + 1);
        if (!roll(50)) n += roll(600);
        if (kind < 6) deep++;
        for (unsigned k = roll(20) ? 1 : 4; k; k--) feed(f, n);
        check_all();
        if (!roll(300)) {                   /* a crowd of callers; then the last one completes its call */
            for (uint32_t k = 0; k < 45; k++) { sent_at = sent_n; seg_in((uint16_t)(3000 + k + roll(3000)), 8080, 77, 0, SYN, 1000, NULL, 0, 1460); }
            net_arp_timers(now); if (arp_wanted) { a = arp_wanted; arp_wanted = 0; arp_reply(a, peer_mac); }
            for (int k = 0; k < 30 && !seg_out(&o); k++) seg_in((uint16_t)(7000 + k), 8080, 77, 0, SYN, 1000, NULL, 0, 1460);
            if (o.flags == (SYN | ACK)) seg_in(o.dport, 8080, 78, o.seq + 1, ACK, 1000, "x", 1, 0);
            check_all();
        }

        /* Meanwhile programs do what programs do. */
        unsigned slot = roll(24);
        uint8_t buf[2000];
        uint16_t port;
        switch (roll(12)) {
        case 0: if (!held[slot] && net_tcp_connect(5 + slot % 3, PEER, (uint16_t)(1 + roll(3)), &held[slot])) held[slot] = NULL; break;
        case 1: if (!held[slot] && net_tcp_accept(5 + slot % 3, l, &held[slot])) held[slot] = NULL; break;
        case 2: case 3: if (held[slot]) net_tcp_send(held[slot], buf, roll(sizeof buf)); break;
        case 4: case 5: if (held[slot]) net_tcp_receive(held[slot], buf, roll(sizeof buf)); break;
        case 6: if (held[slot] && !roll(4)) { net_tcp_release(held[slot]); held[slot] = NULL; } break;
        case 7: if (held[slot] && !roll(4)) net_tcp_finish(held[slot]); break;
        case 8: net_udp_receive(u[roll(2)], buf, roll(sizeof buf), &a, &port); break;
        case 9: if (q) { if (q->done || !roll(10)) { q->used = false; q = NULL; } } else if (net_dns_start("www.example.test", &q)) q = NULL; break;
        case 10: if (ping) { if (ping->answered || !roll(10)) { ping->used = false; ping = NULL; } } else ping = net_ping_start(PEER); break;
        case 11: fail_pages = roll(4) ? 0 : 30; if (!roll(300)) { net_listener_release(l); MUST(!net_tcp_listen(5, 8080, &l)); } break;
        }
        now += roll(3) ? 0 : roll(50) ? 10 * roll(20) : 10 * roll(4000);
        answer_arp = roll(4);
        work();
        dhcp_out(0);                        /* remembers the number of the last DHCP question */
    }
    for (int i = 0; i < 24; i++) if (held[i]) net_tcp_release(held[i]);
    net_listener_release(l);
    net_udp_release(u[0]); net_udp_release(u[1]);
    for (int i = 0; i < 20000 && pages; i++) { now += 10; work(); }
    if (pages) DIE("%d pages never came back", pages);
    printf("%ld packets, %lu sent, %lu refused, %ld for connections, no memory errors\n", count, total_sent, (unsigned long)net_count.bad, deep);
}

int main(int argc, char **argv) {
    sent = calloc(SENT, sizeof *sent);
    for (size_t i = 0; i < sizeof bytes; i++) bytes[i] = (char)dice();
    long n = argc > 2 ? atol(argv[2]) : 1;
    if (argc > 3) for (long i = atol(argv[3]); i >= 0; i--) rng += (uint64_t)i * 0x9e3779b97f4a7c15UL, dice();
    if (argc > 1 && !strcmp(argv[1], "rules")) {
        rules_ping(); rules_ip(); rules_arp(); rules_dhcp(); rules_dns(); rules_open(); rules_mss(); rules_send(); rules_window(); rules_order(); rules_close(); rules_reset(); rules_flood();
        reset_all();
        puts("all rules hold, no memory errors");
    } else if (argc > 1 && !strcmp(argv[1], "link")) links((int)n);
    else if (argc > 1 && !strcmp(argv[1], "packets")) packets(n);
    else return 2;
    free(sent);
    return 0;
}
