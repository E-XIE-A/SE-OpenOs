/* TCP. One timer per connection serves for sending again and for asking about a closed window.
 * A connection owns two pages at most: tx (sent but not confirmed, and not sent yet) and rx. */
#include "net.h"

enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };
enum { RTO_FIRST = 1000, RTO_MIN = 200, RTO_MAX = 30000, TRIES_OPEN = 4, TRIES = 9,
       TIME_WAIT_MS = 30000, LEAVING_MS = 60000, MSS_DEFAULT = 536, MSS_MAX = NET_MTU - IP_HEAD - TCP_HEAD };
struct net_tcp net_conns[NET_TCP_TABLE];
struct net_listener net_listeners[NET_LISTENERS];
static uint64_t births;

struct segment { uint32_t seq, ack, wnd, len; uint16_t sport, dport, mss; uint8_t flags; const uint8_t *data; };

static bool before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }      /* sequence numbers wrap */
static uint32_t less(uint32_t a, uint32_t b) { return a < b ? a : b; }

/* ---- building segments ---- */
static bool emit(uint32_t src, uint32_t dst, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, uint8_t flags, uint32_t wnd, size_t options, size_t n) {
    uint8_t *t = NET_IP_DATA;               /* options and data are already in place */
    size_t head = TCP_HEAD + options;
    put16(t, sport);
    put16(t + 2, dport);
    put32(t + 4, seq);
    put32(t + 8, flags & ACK ? ack : 0);
    t[12] = (uint8_t)(head / 4 << 4);
    t[13] = flags;
    put16(t + 14, wnd);
    put32(t + 16, 0);
    put16(t + 16, net_sum_end(net_sum(net_pseudo_sum(src, dst, 6, head + n), t, head + n)));
    if (flags & RST) net_count.resets++;
    return net_ip_send(src, dst, 6, head + n);
}
static uint32_t window(struct net_tcp *c) {     /* never takes back what was promised, never grows in tiny steps */
    uint32_t room = NET_BUFFER - c->rx_len, known = c->rcv_edge - c->rcv_nxt;
    if (c->fin_done) return room;
    if (room - known >= less(c->mss, NET_BUFFER / 2)) { c->rcv_edge = c->rcv_nxt + room; return room; }
    return known;
}
/* A position the other side accepts: after all we sent, but never past its window. */
static uint32_t position(const struct net_tcp *c) {
    if (c->state == NET_SYN_RECEIVED) return c->iss + 1;
    return c->una + less(c->max - c->una, c->fin_acked ? 0 : c->wnd);
}
static void send_ack(struct net_tcp *c) {
    c->want_ack = false;
    emit(c->laddr, c->raddr, c->lport, c->rport, position(c), c->rcv_nxt, ACK, window(c), 0, 0);
}
static void answer_oddity(struct net_tcp *c) { if (net_reply_allowed()) send_ack(c); }
static void send_reset(struct net_tcp *c) { emit(c->laddr, c->raddr, c->lport, c->rport, position(c), c->rcv_nxt, RST | ACK, 0, 0, 0); }
/* While too many callers wait, the answer to a call is worked out from the call itself and nothing
 * is stored (a SYN cookie). Only someone who received our answer can send back the right number. */
enum { COOKIE_MS = 64000 };
static const uint16_t cookie_mss[] = {MSS_DEFAULT, 1200, 1400, MSS_MAX};
static uint64_t cookies_until;
static uint32_t cookie(uint32_t src, uint32_t dst, const struct segment *s, uint32_t their_seq, uint64_t period, unsigned mss) {
    static uint64_t key[2];
    if (!key[0]) { key[0] = net_random() | 1; key[1] = net_random(); }
    uint64_t words[4] = { (uint64_t)src << 32 | dst, (uint64_t)s->sport << 16 | s->dport, their_seq, period << 2 | mss };
    return ((uint32_t)net_hash(key, words, 4) & ~7u) | (uint32_t)(period & 1) << 2 | mss;
}
static void send_cookie(uint32_t src, uint32_t dst, const struct segment *s) {
    unsigned mss = 3;
    while (mss && cookie_mss[mss] > s->mss) mss--;
    uint64_t now = net_now();
    cookies_until = now + 2 * COOKIE_MS;
    uint8_t *o = NET_IP_DATA + TCP_HEAD;
    o[0] = 2; o[1] = 4; put16(o + 2, MSS_MAX);
    emit(dst, src, s->dport, s->sport, cookie(src, dst, s, s->seq, now / COOKIE_MS, mss), s->seq + 1, SYN | ACK, NET_BUFFER, 4, 0);
}
static uint16_t check_cookie(uint32_t src, uint32_t dst, const struct segment *s) {     /* their MSS, or 0 */
    uint64_t now = net_now(), period = now / COOKIE_MS;
    uint32_t value = s->ack - 1;
    if (now >= cookies_until || (s->flags & (SYN | ACK | RST)) != ACK) return 0;
    if ((period & 1) != (value >> 2 & 1)) period--;
    return value == cookie(src, dst, s, s->seq - 1, period, value & 3) ? cookie_mss[value & 3] : 0;
}
static void send_syn(struct net_tcp *c) {
    uint8_t *o = NET_IP_DATA + TCP_HEAD;
    o[0] = 2; o[1] = 4; put16(o + 2, MSS_MAX);
    c->rcv_edge = c->rcv_nxt + NET_BUFFER;
    emit(c->laddr, c->raddr, c->lport, c->rport, c->iss, c->rcv_nxt, c->state == NET_SYN_SENT ? SYN : SYN | ACK, NET_BUFFER, 4, 0);
}

/* ---- the table ---- */
enum kind { FREE, HALF_OPEN, PENDING, LIVE, LEAVING, WAITING };
static enum kind kind_of(const struct net_tcp *c) {
    if (!c->used) return FREE;
    if (c->listener) return c->state == NET_SYN_RECEIVED ? HALF_OPEN : PENDING;
    return c->refs ? LIVE : c->state == NET_TIME_WAIT ? WAITING : LEAVING;
}
static int count(enum kind k, uint64_t owner, bool any, struct net_tcp **oldest) {
    int n = 0;
    if (oldest) *oldest = NULL;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (kind_of(c) != k || (!any && c->owner != owner)) continue;
        n++;
        if (oldest && (!*oldest || c->born < (*oldest)->born)) *oldest = c;
    }
    return n;
}
static void free_buffers(struct net_tcp *c) {
    if (c->tx) net_page_free(c->tx);
    if (c->rx) net_page_free(c->rx);
    c->tx = c->rx = NULL;
    c->tx_len = c->rx_len = 0;
}
/* After every change of state: give back what is no longer needed. */
static void settle(struct net_tcp *c) {
    if (c->refs || c->listener) return;
    if (c->state == NET_CLOSED) { free_buffers(c); c->used = false; }
    else if (c->state == NET_TIME_WAIT) free_buffers(c);
}
static void end_now(struct net_tcp *c, int error) {
    c->state = NET_CLOSED;
    c->error = error;
    c->timer = c->end = NET_NEVER;
    c->want_out = c->want_ack = false;
    if (c->listener) { net_wake(c->listener); c->listener = NULL; }
    if (error) free_buffers(c);             /* what was received is not worth trusting any more */
    net_wake(c);
    settle(c);
}
static void abort_now(struct net_tcp *c, int error) { send_reset(c); end_now(c, error); }

static struct net_tcp *new_conn(void) {
    struct net_tcp *c = NULL, *old;
    for (int i = 0; i < NET_TCP_TABLE && !c; i++) if (!net_conns[i].used) c = &net_conns[i];
    if (!c && count(WAITING, 0, true, &old)) { end_now(old, 0); c = old; }
    if (!c) return NULL;
    memset(c, 0, sizeof *c);
    c->used = true;
    c->born = ++births;
    c->iss = c->una = c->nxt = c->max = (uint32_t)net_random();     /* nobody can guess it, so nobody can join in blindly */
    c->mss = MSS_DEFAULT;
    c->rto = RTO_FIRST;
    c->timer = c->end = NET_NEVER;
    c->ssthresh = NET_BUFFER * 4;
    return c;
}
static bool get_buffers(struct net_tcp *c) {
    c->tx = net_page_new();
    c->rx = net_page_new();
    if (c->tx && c->rx) return true;
    free_buffers(c);
    return false;
}
static struct net_tcp *find(uint32_t laddr, uint16_t lport, uint32_t raddr, uint16_t rport) {
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (c->used && c->state != NET_CLOSED && c->lport == lport && c->rport == rport && c->laddr == laddr && c->raddr == raddr) return c;
    }
    return NULL;
}
static struct net_listener *find_listener(uint16_t port) {
    for (int i = 0; i < NET_LISTENERS; i++) if (net_listeners[i].refs && net_listeners[i].port == port) return &net_listeners[i];
    return NULL;
}

/* ---- sending ---- */
static void arm(struct net_tcp *c) {
    uint64_t wait = (uint64_t)c->rto << c->shift;
    c->timer = net_now() + net_min(wait, RTO_MAX);
}
/* One segment with up to n bytes from position seq. */
static bool send_data(struct net_tcp *c, uint32_t seq, uint32_t n, bool fin) {
    uint8_t *to = NET_IP_DATA + TCP_HEAD;
    uint32_t at = (c->tx_first + (seq - c->una)) % NET_BUFFER, part = less(n, NET_BUFFER - at);
    memcpy(to, c->tx + at, part);
    memcpy(to + part, c->tx, n - part);
    uint8_t flags = (uint8_t)(ACK | (n ? PSH : 0) | (fin ? FIN : 0));
    if (before(seq, c->max)) { net_count.resent++; c->timing = false; }     /* an answer could belong to either copy */
    else if (!c->timing) { c->timing = true; c->timed_seq = seq + n; c->timed_at = net_now(); }
    c->want_ack = false;
    return emit(c->laddr, c->raddr, c->lport, c->rport, seq, c->rcv_nxt, flags, window(c), 0, n);
}
/* Sends what both windows allow. force: at least one byte or the FIN, to ask about a closed window. */
static bool output(struct net_tcp *c, bool force) {
    c->want_out = false;
    if (!c->tx || c->state == NET_CLOSED || c->state < NET_ESTABLISHED || c->state == NET_TIME_WAIT) return true;
    for (;;) {
        uint32_t sent = c->nxt - c->una;
        if (sent > c->tx_len || c->fin_acked) break;    /* the FIN is on its way, or has arrived */
        uint32_t left = c->tx_len - sent, allowed = less(c->wnd, c->cwnd);
        uint32_t can = allowed > sent ? allowed - sent : 0;
        if (force && !can) can = 1;
        uint32_t n = less(less(left, can), c->mss);
        bool fin = c->closing && n == left && (can > n || !sent);
        if (!n && !fin) break;
        if (n < c->mss && !fin && sent && !force) break;    /* small pieces wait for the answer to the last one */
        if (!net_room(c->raddr)) { c->want_out = true; return false; }
        send_data(c, c->nxt, n, fin);
        c->nxt += n + fin;
        if (before(c->max, c->nxt)) c->max = c->nxt;
        if (c->timer == NET_NEVER) arm(c);
        if (force) break;
    }
    /* Unsent data and nothing on its way: the window is closed, so ask again later. */
    if (c->timer == NET_NEVER && (c->tx_len || (c->closing && !c->fin_acked))) arm(c);
    return true;
}
bool net_tcp_output(void) {
    bool all = true;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (!c->used) continue;
        if (c->want_out && !output(c, false)) all = false;
        if (c->want_ack) send_ack(c);
    }
    return all;
}

/* ---- receiving ---- */
static void add_range(struct net_tcp *c, uint32_t start, uint32_t end) {
    unsigned kept = 0;                      /* swallow every range that touches the new one */
    for (unsigned i = 0; i < c->ranges; i++) {
        struct net_range r = c->range[i];
        if (before(end, r.start) || before(r.end, start)) { c->range[kept++] = r; continue; }
        if (before(r.start, start)) start = r.start;
        if (before(end, r.end)) end = r.end;
    }
    c->ranges = kept;
    if (start == c->rcv_nxt) {
        c->rx_len += end - start;
        c->rcv_nxt = end;
        if (before(c->rcv_edge, end)) c->rcv_edge = end;    /* it may use room that we have not announced yet */
    } else c->range[c->ranges++] = (struct net_range){ start, end };
}
/* The segment is known to overlap the window. */
static void take_data(struct net_tcp *c, const struct segment *s) {
    uint32_t seq = s->seq, n = s->len, limit = c->rcv_nxt + (NET_BUFFER - c->rx_len);
    const uint8_t *data = s->data;
    if (before(seq, c->rcv_nxt)) {
        uint32_t old = c->rcv_nxt - seq;
        if (old >= n) return;
        data += old; seq += old; n -= old;
    }
    if (c->fin_seen && before(c->fin_seq, limit)) limit = c->fin_seq;       /* nothing comes after the end */
    if (!before(seq, limit)) return;
    n = less(n, limit - seq);
    if (seq != c->rcv_nxt && c->ranges == NET_TCP_RANGES) { net_count.dropped++; return; }   /* too many holes: it will come again */
    uint32_t at = (c->rx_first + c->rx_len + (seq - c->rcv_nxt)) % NET_BUFFER, part = less(n, NET_BUFFER - at);
    memcpy(c->rx + at, data, part);
    memcpy(c->rx, data + part, n - part);
    add_range(c, seq, seq + n);
}
static void enter_time_wait(struct net_tcp *c) {
    c->state = NET_TIME_WAIT;
    c->timer = NET_NEVER;
    c->end = net_now() + TIME_WAIT_MS;
    settle(c);
}
static void take_fin(struct net_tcp *c) {
    c->fin_done = true;
    c->ranges = 0;
    c->rcv_nxt++;
    c->want_ack = true;
    if (c->state == NET_ESTABLISHED) c->state = NET_CLOSE_WAIT;
    else if (c->state == NET_FIN_WAIT_1) c->state = NET_CLOSING;
    else if (c->state == NET_FIN_WAIT_2) { send_ack(c); enter_time_wait(c); }
}
static void measure(struct net_tcp *c) {
    uint32_t took = (uint32_t)net_min(net_now() - c->timed_at, RTO_MAX);
    c->timing = false;
    if (!c->srtt) { c->srtt = took + 1; c->rttvar = took / 2; }
    else {
        uint32_t off = took > c->srtt ? took - c->srtt : c->srtt - took;
        c->rttvar = (3 * c->rttvar + off) / 4;
        c->srtt = (7 * c->srtt + took + 7) / 8;
    }
    uint32_t rto = c->srtt + (4 * c->rttvar > 10 ? 4 * c->rttvar : 10);
    c->rto = rto < RTO_MIN ? RTO_MIN : less(rto, RTO_MAX);
}
static void loss(struct net_tcp *c) {
    uint32_t flight = less(c->max - c->una, c->cwnd);
    c->ssthresh = flight / 2 > 2u * c->mss ? flight / 2 : 2u * c->mss;
}
/* The other side confirmed something new. */
static void advance(struct net_tcp *c, uint32_t ack) {
    uint32_t n = ack - c->una, data = less(n, c->tx_len);
    c->tx_first = (c->tx_first + data) % NET_BUFFER;
    c->tx_len -= data;
    if (n > data) c->fin_acked = true;
    c->una = ack;
    if (before(c->nxt, ack)) c->nxt = ack;
    if (c->timing && !before(ack, c->timed_seq)) measure(c);
    c->retries = c->shift = c->dupacks = 0;
    if (c->recovering && before(ack, c->recover)) {     /* the next hole: fill it at once */
        n = less(less(c->tx_len, c->mss), c->max - c->una);
        if (n) send_data(c, c->una, n, c->closing && n == c->tx_len && c->max - c->una > n);
    } else {
        c->recovering = false;
        if (c->cwnd < c->ssthresh) c->cwnd += c->mss;
        else c->cwnd += (uint32_t)c->mss * c->mss / c->cwnd + 1;
        c->cwnd = less(c->cwnd, NET_BUFFER * 4);
    }
    c->timer = NET_NEVER;
    if (c->max != c->una) arm(c);
    c->want_out = true;
    net_wake(c);
}
static void take_ack(struct net_tcp *c, const struct segment *s) {
    bool same_window = s->wnd == c->wnd, news = before(c->una, s->ack);
    if (news) advance(c, s->ack);
    else if (s->ack == c->una && !s->len && !(s->flags & FIN) && c->max != c->una) {
        if (!s->wnd) c->retries = 0;        /* alive, but its buffer is full */
        else if (same_window && ++c->dupacks == 3 && !c->recovering) {
            loss(c);                        /* three times the same answer: something after it got lost */
            c->recovering = true;
            c->recover = c->max;
            c->cwnd = c->ssthresh;
            uint32_t n = less(less(c->tx_len, c->mss), c->max - c->una);
            send_data(c, c->una, n, c->closing && n == c->tx_len && c->max - c->una > n);
            arm(c);
        }
    }
    /* An old segment must not bring back an old window. But the window counts from what is confirmed, so the one
     * that comes with news is always right, also if a later segment has overtaken it. */
    if (!before(s->ack, c->una) && (news || before(c->wl1, s->seq) || (c->wl1 == s->seq && !before(s->ack, c->wl2)))) {
        bool opened = s->wnd > c->wnd;
        if (!c->wnd && opened) { c->shift = 0; c->timer = NET_NEVER; c->nxt = c->una; }    /* the question may have been thrown away */
        c->wnd = s->wnd;
        c->wl1 = s->seq;
        c->wl2 = s->ack;
        if (opened) c->want_out = true;
    }
}
static bool establish(struct net_tcp *c, const struct segment *s) {
    if (!c->tx && !get_buffers(c)) return false;
    c->state = NET_ESTABLISHED;
    c->una = c->nxt = c->max = c->iss + 1;
    c->wnd = s->wnd;
    c->wl1 = s->seq;
    c->wl2 = s->ack;
    c->cwnd = 4u * c->mss;
    c->retries = c->shift = 0;
    c->rto = RTO_FIRST;
    c->timer = c->end = NET_NEVER;
    c->want_out = true;
    if (c->listener) net_wake(c->listener);
    net_wake(c);
    return true;
}
static void reply_reset(uint32_t src, uint32_t dst, const struct segment *s) {      /* nothing here belongs to that segment */
    if ((s->flags & RST) || !net_reply_allowed()) return;
    if (s->flags & ACK) emit(dst, src, s->dport, s->sport, s->ack, 0, RST, 0, 0, 0);
    else emit(dst, src, s->dport, s->sport, 0, s->seq + s->len + !!(s->flags & SYN) + !!(s->flags & FIN), RST | ACK, 0, 0, 0);
}
static bool backlog_full(const struct net_listener *l) {     /* the program is behind; they will try again */
    int here = 0, all = 0;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        if (kind_of(&net_conns[i]) != PENDING) continue;
        all++;
        here += net_conns[i].listener == l;
    }
    if (here < NET_TCP_BACKLOG && all < NET_TCP_PENDING) return false;
    net_count.dropped++;
    return true;
}
/* A segment for a listener. Returns a connection if it completes a call answered with a cookie. */
static struct net_tcp *knock(uint32_t src, uint32_t dst, const struct segment *s, struct net_listener *l) {
    struct net_tcp *c;
    uint16_t mss = check_cookie(src, dst, s);
    if (!mss && (s->flags & (SYN | ACK | RST | FIN)) != SYN) { reply_reset(src, dst, s); return NULL; }
    if (backlog_full(l)) return NULL;
    if (!mss && count(HALF_OPEN, 0, true, NULL) >= NET_TCP_HALF_OPEN) { send_cookie(src, dst, s); return NULL; }
    if (!(c = new_conn())) { net_count.dropped++; return NULL; }
    c->owner = l->owner;
    c->listener = l;
    c->laddr = dst; c->lport = s->dport;
    c->raddr = src; c->rport = s->sport;
    c->state = NET_SYN_RECEIVED;
    if (mss) {
        c->iss = c->una = c->nxt = c->max = s->ack - 1;
        c->irs = s->seq - 1;
        c->rcv_nxt = s->seq;
        c->rcv_edge = c->rcv_nxt + NET_BUFFER;
        c->mss = mss;
        if (get_buffers(c)) return c;
        net_count.dropped++;
        end_now(c, 0);
        return NULL;
    }
    c->irs = s->seq;
    c->rcv_nxt = s->seq + 1;
    c->mss = s->mss;
    send_syn(c);
    arm(c);
    return NULL;
}
static bool read_segment(const uint8_t *p, size_t n, struct segment *s) {
    size_t head = n >= TCP_HEAD ? (size_t)(p[12] >> 4) * 4 : 0;
    if (head < TCP_HEAD || head > n) return false;
    *s = (struct segment){ .sport = get16(p), .dport = get16(p + 2), .seq = get32(p + 4), .ack = get32(p + 8), .wnd = get16(p + 14),
                           .flags = p[13], .mss = MSS_DEFAULT, .data = p + head, .len = (uint32_t)(n - head) };
    if (!s->sport || !s->dport) return false;
    for (size_t i = TCP_HEAD; i < head && p[i];) {      /* options: 0 ends them, 1 is padding */
        if (p[i] == 1) { i++; continue; }
        if (i + 1 >= head || p[i + 1] < 2 || p[i + 1] > head - i) return false;
        if (p[i] == 2 && p[i + 1] == 4 && (s->flags & SYN)) {
            uint16_t mss = get16(p + i + 2);    /* a tiny value would make us send countless tiny packets */
            s->mss = mss < MSS_DEFAULT ? MSS_DEFAULT : mss > MSS_MAX ? MSS_MAX : mss;
        }
        i += p[i + 1];
    }
    return true;
}
static void syn_sent(struct net_tcp *c, const struct segment *s, uint32_t src, uint32_t dst) {
    bool acked = (s->flags & ACK) && s->ack == c->iss + 1;
    if ((s->flags & ACK) && !acked) { reply_reset(src, dst, s); return; }
    if (s->flags & RST) { if (acked) end_now(c, E_REFUSED); return; }
    if (!(s->flags & SYN)) return;
    c->irs = s->seq;
    c->rcv_nxt = s->seq + 1;
    c->rcv_edge = c->rcv_nxt + NET_BUFFER;
    c->mss = s->mss;
    if (acked) { establish(c, s); c->want_ack = true; return; }
    c->state = NET_SYN_RECEIVED;            /* both sides called each other at the same moment */
    c->shift = 0;
    send_syn(c);
    arm(c);
}
void net_tcp_input(uint32_t src, uint32_t dst, const uint8_t *p, size_t n) {
    struct segment s;
    if (net_sum_end(net_sum(net_pseudo_sum(src, dst, 6, n), p, n)) || !read_segment(p, n, &s)) { net_count.bad++; return; }
    struct net_tcp *c = find(dst, s.dport, src, s.sport);
    struct net_listener *l = find_listener(s.dport);
    if (c && l && c->state == NET_TIME_WAIT && !c->refs && (s.flags & (SYN | ACK | RST | FIN)) == SYN && before(c->rcv_nxt, s.seq)) {
        end_now(c, 0);                      /* the old connection is over; this is a new one */
        c = NULL;
    }
    if (!c && !l) { reply_reset(src, dst, &s); return; }
    if (!c && !(c = knock(src, dst, &s, l))) return;
    if (c->state == NET_SYN_SENT) { syn_sent(c, &s, src, dst); return; }

    /* Does it touch the window? */
    uint32_t wnd = c->fin_done ? 0 : NET_BUFFER - c->rx_len, length = s.len + !!(s.flags & SYN) + !!(s.flags & FIN);
    bool starts_inside = s.seq == c->rcv_nxt || (!before(s.seq, c->rcv_nxt) && before(s.seq, c->rcv_nxt + wnd));
    bool fits = length ? wnd && before(s.seq, c->rcv_nxt + wnd) && before(c->rcv_nxt, s.seq + length) : starts_inside;
    if (s.flags & RST) {                    /* only the exact position counts, or a stranger could guess it */
        if (c->state == NET_TIME_WAIT || !starts_inside) return;
        if (s.seq != c->rcv_nxt) { answer_oddity(c); return; }
        end_now(c, c->state == NET_SYN_RECEIVED ? E_REFUSED : c->fin_done && c->fin_acked ? 0 : E_RESET);
        return;
    }
    if (c->state == NET_SYN_RECEIVED && (s.flags & SYN) && s.seq == c->irs) {
        if (!(s.flags & ACK)) { if (net_reply_allowed()) send_syn(c); return; }     /* our answer was lost */
        s.seq++;                            /* the second half of a simultaneous start */
        s.flags &= (uint8_t)~SYN;
        fits = true;
    }
    if (!fits) {
        if (c->state == NET_TIME_WAIT && (s.flags & FIN)) c->end = net_now() + TIME_WAIT_MS;
        if (length || !starts_inside) answer_oddity(c);
        if (s.seq != c->rcv_nxt || wnd || (s.flags & SYN)) return;      /* a full buffer still lets an answer through */
        s.len = 0;
        s.flags &= (uint8_t)~FIN;
    }
    if (s.flags & SYN) { answer_oddity(c); return; }
    if (!(s.flags & ACK)) return;
    if (c->state == NET_SYN_RECEIVED) {
        if (s.ack != c->iss + 1) { reply_reset(src, dst, &s); return; }
        if (c->listener && backlog_full(c->listener)) return;
        if (!establish(c, &s)) { net_count.dropped++; return; }     /* no memory now; our timer asks again */
    }
    if (before(c->max, s.ack) || before(s.ack, c->una - 65535)) { answer_oddity(c); return; }
    take_ack(c, &s);
    if (c->fin_acked) {
        if (c->state == NET_FIN_WAIT_1) c->state = NET_FIN_WAIT_2;
        else if (c->state == NET_CLOSING) { enter_time_wait(c); return; }
        else if (c->state == NET_LAST_ACK) { end_now(c, 0); return; }
    }
    if (c->state != NET_ESTABLISHED && c->state != NET_FIN_WAIT_1 && c->state != NET_FIN_WAIT_2) return;
    uint32_t edge = c->rcv_nxt + wnd;
    if (s.len) {
        if (!c->refs && !c->listener && before(c->rcv_nxt, s.seq + s.len)) { abort_now(c, E_RESET); return; }    /* nobody will ever read this */
        uint32_t was = c->rcv_nxt;
        take_data(c, &s);
        c->want_ack = true;
        if (c->rcv_nxt != was) net_wake(c);
        else send_ack(c);                   /* a gap or a repeat: say at once what we are missing */
    }
    if ((s.flags & FIN) && !c->fin_seen && !before(s.seq + s.len, c->rcv_nxt) && !before(edge, s.seq + s.len)) { c->fin_seen = true; c->fin_seq = s.seq + s.len; }
    if (c->fin_seen && c->rcv_nxt == c->fin_seq) { net_wake(c); take_fin(c); }
    else if ((s.flags & FIN) && !s.len) send_ack(c);
}

/* ---- time ---- */
static void timed_out(struct net_tcp *c) {
    c->timer = NET_NEVER;
    c->retries++;
    if (c->state == NET_SYN_SENT || c->state == NET_SYN_RECEIVED) {
        if (c->retries > TRIES_OPEN) { end_now(c, E_TIMEDOUT); return; }
        c->shift++;
        net_count.resent++;
        send_syn(c);
        arm(c);
        return;
    }
    if (c->retries > TRIES) { abort_now(c, E_TIMEDOUT); return; }
    if (c->wnd && c->max != c->una) { loss(c); c->cwnd = c->mss; }
    if (c->shift < 10) c->shift++;
    c->recovering = false;
    c->dupacks = 0;
    c->nxt = c->una;                        /* everything not confirmed goes again, slowly at first */
    if (!output(c, true)) arm(c);
}
uint64_t net_tcp_timers(uint64_t now) {
    uint64_t next = NET_NEVER;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (c->used && now >= c->end) {
            if (c->state == NET_TIME_WAIT) end_now(c, 0); else abort_now(c, E_TIMEDOUT);
        }
        if (c->used && now >= c->timer) timed_out(c);
        if (c->used) next = net_min(next, net_min(c->timer, c->end));
    }
    return next;
}
void net_tcp_address_lost(void) {
    for (int i = 0; i < NET_TCP_TABLE; i++) if (net_conns[i].used && net_conns[i].state != NET_CLOSED && net_conns[i].laddr >> 24 != 127) end_now(&net_conns[i], E_NONET);
}

/* ---- for programs ---- */
int net_tcp_connect(uint64_t owner, uint32_t addr, uint16_t port, struct net_tcp **out) {
    if (!net_unicast(addr) || !port) return E_INVAL;
    if (!net_can_reach(addr)) return E_NONET;
    if (count(LIVE, owner, false, NULL) >= NET_TCP_PER_PROCESS || count(LIVE, 0, true, NULL) >= NET_TCP_LIVE) return E_LIMIT;
    struct net_tcp *c = new_conn();
    if (!c) return E_LIMIT;
    if (!get_buffers(c)) { c->used = false; return E_NOMEM; }
    c->owner = owner;
    c->refs = 1;
    c->laddr = net_source_for(addr);
    c->raddr = addr;
    c->rport = port;
    uint16_t own;
    do own = (uint16_t)(49152 + net_random() % 16384);
    while (own == port || find_listener(own) || find(c->laddr, own, addr, port));
    c->lport = own;
    c->state = NET_SYN_SENT;
    send_syn(c);
    arm(c);
    net_kick();
    *out = c;
    return 0;
}
int net_tcp_connected(const struct net_tcp *c) {
    if (c->state == NET_SYN_SENT || c->state == NET_SYN_RECEIVED) return NET_WAIT;
    return c->state == NET_CLOSED ? c->error ? c->error : E_RESET : 0;
}
int net_tcp_listen(uint64_t owner, uint16_t port, struct net_listener **out) {
    struct net_listener *l = NULL;
    int mine = 0;
    if (!port) return E_INVAL;
    if (find_listener(port)) return E_EXIST;
    for (int i = 0; i < NET_LISTENERS; i++) {
        if (!net_listeners[i].refs) l = l ? l : &net_listeners[i];
        else mine += net_listeners[i].owner == owner;
    }
    if (!l || mine >= NET_LISTENERS_PER_PROCESS) return E_LIMIT;
    *l = (struct net_listener){ .refs = 1, .owner = owner, .port = port };
    *out = l;
    return 0;
}
int net_tcp_accept(uint64_t owner, struct net_listener *l, struct net_tcp **out) {
    struct net_tcp *first = NULL;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (kind_of(c) == PENDING && c->listener == l && (!first || c->born < first->born)) first = c;
    }
    if (!first) return NET_WAIT;
    if (count(LIVE, owner, false, NULL) >= NET_TCP_PER_PROCESS || count(LIVE, 0, true, NULL) >= NET_TCP_LIVE) return E_LIMIT;
    first->listener = NULL;
    first->owner = owner;
    first->refs = 1;
    *out = first;
    return 0;
}
int64_t net_tcp_receive(struct net_tcp *c, void *buf, size_t n) {
    if (!c->rx_len) return c->error ? c->error : c->fin_done || c->state == NET_CLOSED ? 0 : NET_WAIT;
    n = net_min(n, c->rx_len);
    size_t part = net_min(n, NET_BUFFER - c->rx_first);
    memcpy(buf, c->rx + c->rx_first, part);
    memcpy((uint8_t *)buf + part, c->rx, n - part);
    c->rx_first = (uint32_t)(c->rx_first + n) % NET_BUFFER;
    c->rx_len -= (uint32_t)n;
    uint32_t room = NET_BUFFER - c->rx_len;
    if (!c->fin_done && room - (c->rcv_edge - c->rcv_nxt) >= NET_BUFFER / 4) { c->want_ack = true; net_kick(); }
    return (int64_t)n;
}
int64_t net_tcp_send(struct net_tcp *c, const void *buf, size_t n) {
    if (c->error) return c->error;
    if (c->closing || (c->state != NET_ESTABLISHED && c->state != NET_CLOSE_WAIT)) return E_PIPE;
    n = net_min(n, NET_BUFFER - c->tx_len);
    if (!n) return NET_WAIT;
    uint32_t at = (c->tx_first + c->tx_len) % NET_BUFFER;
    size_t part = net_min(n, NET_BUFFER - at);
    memcpy(c->tx + at, buf, part);
    memcpy(c->tx, (const uint8_t *)buf + part, n - part);
    c->tx_len += (uint32_t)n;
    c->want_out = true;
    net_kick();
    return (int64_t)n;
}
void net_tcp_finish(struct net_tcp *c) {
    if (c->closing || (c->state != NET_ESTABLISHED && c->state != NET_CLOSE_WAIT)) return;
    c->state = c->state == NET_ESTABLISHED ? NET_FIN_WAIT_1 : NET_LAST_ACK;
    c->closing = c->want_out = true;
    net_kick();
}
/* The last handle has gone. Data that was written still gets a minute to arrive. */
static void leave(struct net_tcp *c) {
    struct net_tcp *old;
    if (c->state == NET_CLOSED || c->state == NET_TIME_WAIT) { settle(c); return; }
    if (c->state == NET_SYN_SENT) { end_now(c, 0); return; }
    if (c->state == NET_SYN_RECEIVED || c->rx_len) { abort_now(c, E_RESET); return; }    /* unread data: do not pretend it arrived */
    net_tcp_finish(c);
    c->end = net_now() + LEAVING_MS;
    if (count(LEAVING, 0, true, &old) > NET_TCP_LEAVING) abort_now(old, E_RESET);
    net_kick();
}
void net_tcp_release(struct net_tcp *c) { if (!--c->refs) leave(c); }
void net_listener_release(struct net_listener *l) {
    if (--l->refs) return;
    for (int i = 0; i < NET_TCP_TABLE; i++) {
        struct net_tcp *c = &net_conns[i];
        if (!c->used || c->listener != l) continue;
        c->listener = NULL;
        abort_now(c, E_RESET);
    }
}
