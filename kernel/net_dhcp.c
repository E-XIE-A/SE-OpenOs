/* DHCP client: asks the network for an address and renews it. The answer is checked, but not
 * proven: DHCP has no security, so whoever answers first decides our gateway and name server. */
#include "net.h"

enum { D_OFF, D_SELECTING, D_REQUESTING, D_BOUND, D_RENEWING };
enum { DISCOVER = 1, OFFER = 2, REQUEST = 3, ACK = 5, NAK = 6 };
#define MAGIC 0x63825363u
#define FOREVER 0xffffffffu
static int state;
static uint32_t xid, offered, server;
static uint64_t next, renew_at, lease_end, wait;
char net_dhcp_changed;

static void send(uint8_t type) {
    uint8_t *m = NET_IP_DATA + UDP_HEAD, *o = m + 240;
    bool renewing = state == D_RENEWING;
    memset(m, 0, 300);
    m[0] = 1; m[1] = 1; m[2] = 6;
    put32(m + 4, xid);
    if (renewing) put32(m + 12, net_if.addr);
    else put16(m + 10, 0x8000);             /* we cannot receive at an address we do not have yet */
    memcpy(m + 28, net_if.mac, 6);
    put32(m + 236, MAGIC);
    *o++ = 53; *o++ = 1; *o++ = type;
    if (type == REQUEST && !renewing) {
        *o++ = 50; *o++ = 4; put32(o, offered); o += 4;
        *o++ = 54; *o++ = 4; put32(o, server); o += 4;
    }
    *o++ = 55; *o++ = 5; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51; *o++ = 58;
    *o = 255;
    net_udp_send_raw(renewing ? net_if.addr : 0, 68, 0xffffffff, 67, 300);
}
static void begin(uint64_t now) {
    state = D_SELECTING;
    xid = (uint32_t)net_random();
    wait = 1000;
    next = now + wait;
    send(DISCOVER);
}
static void lose_address(void) {
    if (!net_if.addr) return;
    net_if.addr = net_if.mask = net_if.gateway = net_if.dns = 0;
    net_arp_flush();
    net_tcp_address_lost();
}
void net_dhcp_start(void) { if (net_if.device) begin(net_now()); else state = D_OFF; }

struct options { uint8_t type; uint32_t mask, gateway, dns, server, lease, renew; };
static bool read_options(const uint8_t *p, size_t n, struct options *o) {
    memset(o, 0, sizeof *o);
    for (size_t i = 0; i < n;) {
        uint8_t code = p[i++];
        if (code == 0) continue;
        if (code == 255) return o->type != 0;
        if (i >= n || p[i] > n - i - 1) return false;
        uint8_t length = p[i++];
        const uint8_t *v = p + i;
        i += length;
        if (code == 53) { if (length != 1) return false; o->type = v[0]; continue; }
        uint32_t *to = code == 1 ? &o->mask : code == 3 ? &o->gateway : code == 6 ? &o->dns : code == 54 ? &o->server :
                       code == 51 ? &o->lease : code == 58 ? &o->renew : NULL;
        if (to && length < 4) return false;
        if (to) *to = get32(v);             /* from a list, the first */
    }
    return false;                           /* no end mark: cut off */
}
/* An address we can use: one host inside a sensible network. */
static bool sensible(uint32_t addr, uint32_t mask) {
    uint32_t host = ~mask;
    if (!net_unicast(addr) || addr >> 24 == 127) return false;
    if (!mask || (host & (host + 1))) return false;     /* ones, then zeros */
    return host < 2 || ((addr & host) != 0 && (addr & host) != host);
}
void net_dhcp_input(const uint8_t *p, size_t n) {
    struct options o;
    if (state != D_SELECTING && state != D_REQUESTING && state != D_RENEWING) return;
    if (n < 241 || p[0] != 2 || p[1] != 1 || p[2] != 6 || get32(p + 4) != xid || get32(p + 236) != MAGIC) return;
    for (int i = 0; i < 6; i++) if (p[28 + i] != net_if.mac[i]) return;
    if (!read_options(p + 240, n - 240, &o)) { net_count.bad++; return; }
    uint32_t addr = get32(p + 16);
    uint64_t now = net_now();
    if (o.type == OFFER && state == D_SELECTING) {
        if (!sensible(addr, o.mask) || !o.server) { net_count.bad++; return; }
        offered = addr;
        server = o.server;
        state = D_REQUESTING;
        wait = 1000;
        next = now + wait;
        send(REQUEST);
    } else if (o.type == NAK && state != D_SELECTING && (state == D_RENEWING || o.server == server)) {
        lose_address();
        begin(now);
    } else if (o.type == ACK && state != D_SELECTING) {
        if (state == D_REQUESTING && (addr != offered || o.server != server)) return;
        if (!sensible(addr, o.mask)) { net_count.bad++; return; }
        if (addr != net_if.addr) lose_address();
        net_if.addr = addr;
        net_if.mask = o.mask;
        bool gateway_ok = o.gateway && !((o.gateway ^ addr) & o.mask) && o.gateway != addr && net_unicast(o.gateway);
        net_if.gateway = gateway_ok ? o.gateway : 0;
        net_if.dns = net_unicast(o.dns) && o.dns >> 24 != 127 && o.dns != addr ? o.dns : 0;
        uint64_t lease = o.lease < 60 ? 60 : o.lease, half = o.renew && o.renew < lease ? o.renew : lease / 2;
        if (half < 30) half = 30;
        lease_end = o.lease == FOREVER ? NET_NEVER : now + lease * 1000;
        renew_at = o.lease == FOREVER ? NET_NEVER : now + half * 1000;
        state = D_BOUND;
        next = renew_at;
        net_wake(&net_dhcp_changed);
    }
}
uint64_t net_dhcp_timers(uint64_t now) {
    if (state == D_OFF) return NET_NEVER;
    if (net_if.addr && now >= lease_end) { lose_address(); begin(now); }
    if (now < next) return net_min(next, net_if.addr ? lease_end : next);
    if (state == D_BOUND) { state = D_RENEWING; xid = (uint32_t)net_random(); wait = 5000; }
    else if (wait < 64000) wait *= 2;
    if (state == D_REQUESTING && wait > 8000) begin(now);   /* the offer has gone cold */
    else { next = now + wait; send(state == D_SELECTING ? DISCOVER : REQUEST); }
    return net_min(next, net_if.addr ? lease_end : next);
}
uint64_t net_lease_left(void) {
    if (!net_if.addr) return 0;
    return lease_end == NET_NEVER ? NET_NEVER : lease_end > net_now() ? (lease_end - net_now()) / 1000 : 0;
}
