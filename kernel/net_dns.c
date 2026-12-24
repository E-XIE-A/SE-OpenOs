/* DNS client: one name, one IPv4 address. DNS has no security: each question uses a random port
 * and number, which makes blind forgery hard, but anyone on the path can still answer falsely. */
#include "net.h"

enum { TRIES = 4, POINTERS = 16, LINKS = 8 };
static struct net_query queries[NET_DNS_QUERIES];

bool net_parse_addr(const char *s, uint32_t *addr) {
    uint32_t out = 0;
    for (int part = 0; part < 4; part++) {
        if (part && *s++ != '.') return false;
        unsigned v = 0;
        int digits = 0;
        for (; *s >= '0' && *s <= '9'; s++, digits++) {
            if (digits == 3 || (digits && !v)) return false;    /* no leading zeros: some read those as octal */
            v = v * 10 + (unsigned)(*s - '0');
        }
        if (!digits || v > 255) return false;
        out = out << 8 | v;
    }
    *addr = out;
    return !*s;
}
static uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }
static bool same_text(const char *a, const char *b) {
    while (*a && lower((uint8_t)*a) == (uint8_t)*b) a++, b++;
    return !*a && !*b;
}
/* "www.example.org" becomes length-prefixed labels. Returns the length, or 0 for a bad name. */
static size_t encode(const char *s, uint8_t *out) {
    size_t n = 0;
    while (*s) {
        size_t length = 0;
        while (s[length] && s[length] != '.') {
            uint8_t c = lower((uint8_t)s[length]);
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return 0;
            if (++length > 63) return 0;
        }
        if (!length || n + 1 + length + 1 > NET_NAME_WIRE) return 0;
        out[n++] = (uint8_t)length;
        for (size_t i = 0; i < length; i++) out[n++] = lower((uint8_t)s[i]);
        s += length;
        if (*s) s++;
    }
    if (!n) return 0;
    out[n++] = 0;
    return n;
}
static void ask(struct net_query *q) {
    uint8_t *m = NET_IP_DATA + UDP_HEAD;
    memset(m, 0, 12);
    put16(m, q->id);
    put16(m + 2, 0x0100);
    put16(m + 4, 1);
    memcpy(m + 12, q->name, q->length);
    put16(m + 12 + q->length, 1);
    put16(m + 14 + q->length, 1);
    net_udp_send_raw(net_source_for(q->server), q->port, q->server, 53, 16u + q->length);
}
static bool port_used(uint16_t port) {
    for (int i = 0; i < NET_DNS_QUERIES; i++) if (queries[i].used && queries[i].port == port) return true;
    return false;
}
int net_dns_start(const char *name, struct net_query **out) {
    uint8_t wire[NET_NAME_WIRE];
    size_t n = encode(name, wire);
    if (!n) return E_INVAL;
    bool local = same_text(name, "localhost");
    if (!local && (!net_if.addr || !net_if.dns)) return E_NONET;
    struct net_query *q = NULL;
    for (int i = 0; i < NET_DNS_QUERIES && !q; i++) if (!queries[i].used) q = &queries[i];
    if (!q) return E_LIMIT;
    memset(q, 0, sizeof *q);
    q->used = true;
    *out = q;
    if (local) { q->done = true; q->addr = NET_LOCALHOST; return 0; }
    uint16_t port;
    do port = net_udp_random_port(); while (port_used(port));
    q->port = port;
    q->id = (uint16_t)net_random();
    q->server = net_if.dns;
    q->length = (uint16_t)n;
    memcpy(q->name, wire, n);
    q->tries = 1;
    q->next = net_now() + 1000;
    ask(q);
    net_kick();
    return 0;
}
/* Unpacks a name that may use pointers. Returns the position after it, or 0. Pointers must go
 * backwards, and there is a limit on them, so a message cannot send us in circles. */
static size_t read_name(const uint8_t *p, size_t n, size_t at, uint8_t *out, size_t *length) {
    size_t after = 0, used = 0;
    int pointers = 0;
    for (;;) {
        if (at >= n) return 0;
        uint8_t c = p[at];
        if (c >> 6 == 3) {
            if (at + 1 >= n || ++pointers > POINTERS) return 0;
            size_t to = (size_t)(c & 63) << 8 | p[at + 1];
            if (!after) after = at + 2;
            if (to >= at) return 0;
            at = to;
            continue;
        }
        if (c > 63 || used + c + 1 > NET_NAME_WIRE || c >= n - at) return 0;
        out[used++] = c;
        if (!c) break;
        for (unsigned i = 1; i <= c; i++) out[used++] = lower(p[at + i]);
        at += c + 1u;
    }
    *length = used;
    return after ? after : at + 1;
}
static bool name_equal(const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
    if (an != bn) return false;
    for (size_t i = 0; i < an; i++) if (a[i] != b[i]) return false;
    return true;
}
/* 0 and *addr, E_NOENT for a clear "no such name", or NET_WAIT for an answer that is not usable. */
static int read_answer(const struct net_query *q, const uint8_t *p, size_t n, uint32_t *addr) {
    static uint8_t want[NET_NAME_WIRE], name[NET_NAME_WIRE];
    size_t want_n, name_n, at;
    if (n < 12 || get16(p) != q->id || (get16(p + 2) & 0xf800) != 0x8000 || get16(p + 4) != 1) return NET_WAIT;
    if (!(at = read_name(p, n, 12, want, &want_n)) || n - at < 4) return NET_WAIT;
    if (!name_equal(want, want_n, q->name, q->length) || get16(p + at) != 1 || get16(p + at + 2) != 1) return NET_WAIT;
    size_t first = at + 4;
    unsigned code = get16(p + 2) & 15, answers = get16(p + 6);
    if (code == 3) return E_NOENT;
    if (code) return NET_WAIT;              /* the server has a problem; we ask again */
    for (int links = 0; links < LINKS; links++) {       /* follow aliases, whatever order they are in */
        bool moved = false;
        at = first;
        for (unsigned i = 0; i < answers && !moved; i++) {
            if (!(at = read_name(p, n, at, name, &name_n)) || n - at < 10) return NET_WAIT;
            unsigned type = get16(p + at), class = get16(p + at + 2);
            size_t size = get16(p + at + 8);
            at += 10;
            if (size > n - at) return NET_WAIT;
            if (class == 1 && name_equal(name, name_n, want, want_n)) {
                if (type == 1 && size == 4) {
                    *addr = get32(p + at);
                    return net_unicast(*addr) ? 0 : E_NOENT;
                }
                if (type == 5) {
                    if (!read_name(p, n, at, want, &want_n)) return NET_WAIT;
                    moved = true;
                }
            }
            at += size;
        }
        if (!moved) return get16(p + 2) & 0x0200 ? NET_WAIT : E_NOENT;     /* cut short: unknown */
    }
    return NET_WAIT;
}
bool net_dns_input(uint32_t src, uint16_t sport, uint16_t dport, const uint8_t *p, size_t n) {
    for (int i = 0; i < NET_DNS_QUERIES; i++) {
        struct net_query *q = &queries[i];
        if (!q->used || !q->length || q->port != dport) continue;
        if (q->done || src != q->server || sport != 53) return true;
        int rc = read_answer(q, p, n, &q->addr);
        if (rc == NET_WAIT) { net_count.bad++; return true; }
        q->done = true;
        q->error = rc;
        net_wake(q);
        return true;
    }
    return false;
}
uint64_t net_dns_timers(uint64_t now) {
    uint64_t next = NET_NEVER;
    for (int i = 0; i < NET_DNS_QUERIES; i++) {
        struct net_query *q = &queries[i];
        if (!q->used || q->done) continue;
        if (now >= q->next) {
            if (q->tries >= TRIES) { q->done = true; q->error = E_TIMEDOUT; net_wake(q); continue; }
            q->next = now + (1000u << q->tries++);
            ask(q);
        }
        next = net_min(next, q->next);
    }
    return next;
}
