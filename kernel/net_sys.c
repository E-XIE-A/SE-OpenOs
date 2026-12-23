/* System calls for the network: checks, waiting and handles around the protocol code. */
#include "net.h"
#include "handle.h"

/* Another part of the kernel may define these two; then these versions disappear. */
__attribute__((weak)) bool net_allowed(void) { return true; }
/* A keyed hash of a counter, with a key made from the clock. Outputs do not reveal later ones, but the
 * key is only as unpredictable as the moment of the start: NOT good enough for real secrets. */
__attribute__((weak)) uint64_t net_random(void) {
    static uint64_t key[2], counter;
    uint64_t clock = read_sysreg(cntvct_el0);
    if (!counter) { key[0] = clock * 0x9e3779b97f4a7c15UL; key[1] = (clock ^ clock >> 29) * 0xbf58476d1ce4e5b9UL; }
    uint64_t words[2] = { ++counter, clock };
    return net_hash(key, words, 2);
}
uint8_t *net_page_new(void) { uint64_t pa = pmm_alloc(); return pa ? (uint8_t *)P2V(pa) : NULL; }
void net_page_free(uint8_t *page) { if (pmm_free(V2P((uintptr_t)page)) != PMM_OK) panic("network buffer freed twice"); }
bool net_ready(void) { return net_if.device && net_if.addr; }

/* ---- waiting ---- */
static uint64_t deadline(uint64_t wait) { return !wait ? 0 : wait > UINT64_MAX - ticks() ? UINT64_MAX : ticks() + wait; }
/* False: stop waiting, because the process was killed or the time is over. Interrupts are masked. */
static bool wait_for(const void *channel, uint64_t until) {
    if (process_killed() || (until && ticks() >= until)) return false;
    thread_block_until(channel, until);
    return !process_killed();
}

/* ---- handles ---- */
static int64_t tcp_read(void *obj, char *buf, size_t n) {
    struct net_tcp *c = obj;
    uint64_t flags = irq_save(), until = deadline(c->timeout);
    int64_t rc;
    while ((rc = net_tcp_receive(c, buf, n)) == NET_WAIT) if (!wait_for(c, until)) { rc = E_TIMEDOUT; break; }
    irq_restore(flags);
    return rc;
}
static int64_t tcp_write(void *obj, const char *buf, size_t n) {
    struct net_tcp *c = obj;
    uint64_t flags = irq_save(), until = deadline(c->timeout);
    int64_t rc;
    while ((rc = net_tcp_send(c, buf, n)) == NET_WAIT) if (!wait_for(c, until)) { rc = E_TIMEDOUT; break; }
    irq_restore(flags);
    return rc;
}
static void tcp_retain(void *obj) { uint64_t f = irq_save(); ((struct net_tcp *)obj)->refs++; irq_restore(f); }
static void tcp_release(void *obj) { uint64_t f = irq_save(); net_tcp_release(obj); irq_restore(f); }
static const struct handle_ops tcp_ops = { tcp_read, tcp_write, tcp_retain, tcp_release };

static void listener_retain(void *obj) { uint64_t f = irq_save(); ((struct net_listener *)obj)->refs++; irq_restore(f); }
static void listener_release(void *obj) { uint64_t f = irq_save(); net_listener_release(obj); irq_restore(f); }
static const struct handle_ops listener_ops = { .retain = listener_retain, .release = listener_release };

static int64_t udp_receive(struct net_udp *u, void *buf, size_t n, struct net_addr *from) {
    uint64_t flags = irq_save(), until = deadline(u->timeout);
    int64_t rc;
    memset(from, 0, sizeof *from);
    while ((rc = net_udp_receive(u, buf, n, &from->addr, &from->port)) == NET_WAIT) if (!wait_for(u, until)) { rc = E_TIMEDOUT; break; }
    irq_restore(flags);
    return rc;
}
static int64_t udp_read(void *obj, char *buf, size_t n) { struct net_addr from; return udp_receive(obj, buf, n, &from); }
static int64_t udp_write(void *obj, const char *buf, size_t n) {
    uint64_t flags = irq_save();
    int64_t rc = net_udp_send(obj, 0, 0, buf, n);
    irq_restore(flags);
    return rc;
}
static void udp_retain(void *obj) { uint64_t f = irq_save(); ((struct net_udp *)obj)->refs++; irq_restore(f); }
static void udp_release(void *obj) { uint64_t f = irq_save(); net_udp_release(obj); irq_restore(f); }
static const struct handle_ops udp_ops = { udp_read, udp_write, udp_retain, udp_release };

static void *object(struct process *p, uint64_t h, const struct handle_ops *kind) {
    struct handle *handle = handle_get(p, h);
    return handle && handle->ops == kind ? handle->obj : NULL;
}
static int64_t install(struct process *p, const struct handle_ops *ops, void *obj) {
    int h = handle_install(p, ops, obj);
    if (h < 0) ops->release(obj);
    return h;
}

/* ---- system calls ---- */
/* Just after the start there may be no address yet. */
static bool wait_for_address(uint32_t addr, uint64_t until) {
    uint64_t flags = irq_save();
    while (net_if.device && !net_if.addr && addr >> 24 != 127 && wait_for(&net_dhcp_changed, until)) { }
    irq_restore(flags);
    return !process_killed();
}
/* May the program write there? Asked before taking data or a connection that would then be lost. */
static bool writable(struct process *p, uint64_t at, uint64_t n) {
    uint64_t pa;
    for (uint64_t i = 0; i < n; i = (i | PAGE_MASK) + 1) if (!uvm_lookup(process_root(p), at + i, true, &pa)) return false;
    return !n || uvm_lookup(process_root(p), at + n - 1, true, &pa);
}
static int64_t sys_connect(struct process *p, uint64_t pid, uint64_t addr, uint64_t port, uint64_t wait) {
    struct net_tcp *c;
    if (addr > UINT32_MAX || !port || port > UINT16_MAX) return E_INVAL;
    uint64_t until = deadline(wait ? wait : 20 * TICK_HZ);
    if (!wait_for_address((uint32_t)addr, until)) return E_TIMEDOUT;
    uint64_t flags = irq_save();
    int rc = net_tcp_connect(pid, (uint32_t)addr, (uint16_t)port, &c);
    if (!rc) {
        while ((rc = net_tcp_connected(c)) == NET_WAIT) if (!wait_for(c, until)) { rc = E_TIMEDOUT; break; }
        if (rc) net_tcp_release(c);
    }
    irq_restore(flags);
    return rc ? rc : install(p, &tcp_ops, c);
}
static int64_t sys_listen(struct process *p, uint64_t pid, uint64_t port) {
    struct net_listener *l;
    if (port > UINT16_MAX) return E_INVAL;
    uint64_t flags = irq_save();
    int rc = net_tcp_listen(pid, (uint16_t)port, &l);
    irq_restore(flags);
    return rc ? rc : install(p, &listener_ops, l);
}
static int64_t sys_accept(struct process *p, uint64_t pid, uint64_t h, uint64_t out) {
    struct net_listener *l = object(p, h, &listener_ops);
    struct net_tcp *c;
    if (!l) return E_BADH;
    if (out && !writable(p, out, sizeof(struct net_addr))) return E_FAULT;
    int h_free = 0;
    for (uint64_t i = 0; i < MAX_HANDLES; i++) h_free += !handle_get(p, i);
    if (!h_free) return E_LIMIT;
    uint64_t flags = irq_save(), until = deadline(l->timeout);
    int rc;
    while ((rc = net_tcp_accept(pid, l, &c)) == NET_WAIT) if (!wait_for(l, until)) { rc = E_TIMEDOUT; break; }
    irq_restore(flags);
    if (rc) return rc;
    struct net_addr from = { c->raddr, c->rport, 0 };
    if (out) uvm_copy_out(process_root(p), out, &from, sizeof from);
    return install(p, &tcp_ops, c);
}
static int64_t sys_udp(struct process *p, uint64_t pid, uint64_t port, uint64_t addr, uint64_t rport) {
    struct net_udp *u;
    if (port > UINT16_MAX || addr > UINT32_MAX || rport > UINT16_MAX) return E_INVAL;
    if (!wait_for_address(addr ? (uint32_t)addr : NET_LOCALHOST, deadline(20 * TICK_HZ))) return E_TIMEDOUT;
    uint64_t flags = irq_save();
    int rc = net_udp_open(pid, (uint16_t)port, (uint32_t)addr, (uint16_t)rport, &u);
    irq_restore(flags);
    return rc ? rc : install(p, &udp_ops, u);
}
static int64_t sys_udp_send(struct process *p, uint64_t h, uint64_t buf, uint64_t n, uint64_t to) {
    struct net_udp *u = object(p, h, &udp_ops);
    struct net_addr addr = {0};
    uint8_t data[NET_UDP_MAX];
    if (!u) return E_BADH;
    if (n > sizeof data) return E_INVAL;
    if ((to && !uvm_copy_in(process_root(p), &addr, to, sizeof addr)) || !uvm_copy_in(process_root(p), data, buf, n)) return E_FAULT;
    uint64_t flags = irq_save();
    int64_t rc = net_udp_send(u, addr.addr, addr.port, data, n);
    irq_restore(flags);
    return rc;
}
static int64_t sys_udp_receive(struct process *p, uint64_t h, uint64_t buf, uint64_t n, uint64_t from) {
    struct net_udp *u = object(p, h, &udp_ops);
    struct net_addr addr;
    uint8_t data[NET_UDP_MAX];
    if (!u) return E_BADH;
    if (n > sizeof data) n = sizeof data;
    if (!writable(p, buf, n) || (from && !writable(p, from, sizeof addr))) return E_FAULT;
    int64_t rc = udp_receive(u, data, n, &addr);
    if (rc < 0) return rc;
    if (!uvm_copy_out(process_root(p), buf, data, (size_t)rc) || (from && !uvm_copy_out(process_root(p), from, &addr, sizeof addr))) return E_FAULT;
    return rc;
}
static int64_t sys_resolve(uint64_t uname, uint64_t wait) {
    char name[NET_HOST_MAX];
    struct net_query *q;
    uint32_t addr;
    int rc = copy_user_string(name, uname, sizeof name);
    if (rc) return rc;
    if (net_parse_addr(name, &addr)) return addr;
    uint64_t until = deadline(wait ? wait : 10 * TICK_HZ);
    if (!wait_for_address(0, until)) return E_TIMEDOUT;
    uint64_t flags = irq_save();
    if (!(rc = net_dns_start(name, &q))) {
        while (!q->done && wait_for(q, until)) { }
        rc = q->done ? q->error : E_TIMEDOUT;
        addr = q->addr;
        q->used = false;
    }
    irq_restore(flags);
    return rc ? rc : (int64_t)addr;
}
static int64_t sys_ping(uint64_t addr, uint64_t wait) {
    if (addr > UINT32_MAX || !net_unicast((uint32_t)addr)) return E_INVAL;
    uint64_t until = deadline(wait ? wait : 2 * TICK_HZ);
    if (!wait_for_address((uint32_t)addr, until)) return E_TIMEDOUT;
    int64_t rc = E_NONET;
    uint64_t flags = irq_save();
    if (net_can_reach((uint32_t)addr)) {
        uint64_t start = read_sysreg(cntvct_el0);
        struct net_ping *w = net_ping_start((uint32_t)addr);
        rc = w ? 0 : E_LIMIT;
        while (w && !w->answered && wait_for(w, until)) { }
        if (w) rc = w->answered ? (int64_t)((read_sysreg(cntvct_el0) - start) * 1000000 / read_sysreg(cntfrq_el0)) : E_TIMEDOUT;
        if (w) w->used = false;
    }
    irq_restore(flags);
    return rc;
}
static int64_t sys_control(struct process *p, uint64_t h, uint64_t what, uint64_t value) {
    struct net_tcp *c = object(p, h, &tcp_ops);
    struct net_udp *u = object(p, h, &udp_ops);
    struct net_listener *l = object(p, h, &listener_ops);
    if (!c && !u && !l) return E_BADH;
    if (what == NET_SET_TIMEOUT) { *(c ? &c->timeout : u ? &u->timeout : &l->timeout) = value; return 0; }
    if (what != NET_FINISH || !c) return E_INVAL;
    uint64_t flags = irq_save();
    net_tcp_finish(c);
    irq_restore(flags);
    return 0;
}

/* ---- what netstat shows ---- */
bool net_entry_at(uint64_t index, struct net_entry *e) {
    memset(e, 0, sizeof *e);
    uint64_t flags = irq_save();
    bool used = false;
    if (index < NET_LISTENERS) {
        const struct net_listener *l = &net_listeners[index];
        if ((used = l->refs)) { e->owner = l->owner; e->local.port = l->port; e->state = NET_LISTENING; e->handles = (uint32_t)l->refs; }
    } else if ((index -= NET_LISTENERS) < NET_TCP_TABLE) {
        const struct net_tcp *c = &net_conns[index];
        if ((used = c->used)) *e = (struct net_entry){ c->owner, { c->laddr, c->lport, 0 }, { c->raddr, c->rport, 0 }, c->state, (uint32_t)c->refs, c->rx_len, c->tx_len };
    } else if ((index -= NET_TCP_TABLE) < NET_UDP_SOCKETS) used = net_udp_entry((int)index, e);
    irq_restore(flags);
    return used;
}
void net_status_get(struct net_status *s) {
    memset(s, 0, sizeof *s);
    uint64_t flags = irq_save();
    s->device = net_if.device;
    s->addr = net_if.addr; s->mask = net_if.mask; s->gateway = net_if.gateway; s->dns = net_if.dns;
    s->lease_seconds = net_lease_left();
    memcpy(s->mac, net_if.mac, 6);
    s->count = net_count;
    irq_restore(flags);
}
int64_t net_syscall(struct process *p, uint64_t pid, uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    if (nr == SYS_NET_STATUS) {
        struct net_status s;
        net_status_get(&s);
        return uvm_copy_out(process_root(p), a0, &s, sizeof s) ? 0 : E_FAULT;
    }
    if (nr == SYS_NET_LIST) {
        struct net_entry e;
        if (a0 >= NET_LISTENERS + NET_TCP_TABLE + NET_UDP_SOCKETS) return E_INVAL;
        if (!net_entry_at(a0, &e)) return E_NOENT;
        return uvm_copy_out(process_root(p), a1, &e, sizeof e) ? 0 : E_FAULT;
    }
    if (!net_allowed()) return E_NETDENIED;
    switch (nr) {
    case SYS_NET_CONNECT: return sys_connect(p, pid, a0, a1, a2);
    case SYS_NET_LISTEN:  return sys_listen(p, pid, a0);
    case SYS_NET_ACCEPT:  return sys_accept(p, pid, a0, a1);
    case SYS_NET_UDP:     return sys_udp(p, pid, a0, a1, a2);
    case SYS_NET_SEND:    return sys_udp_send(p, a0, a1, a2, a3);
    case SYS_NET_RECEIVE: return sys_udp_receive(p, a0, a1, a2, a3);
    case SYS_NET_RESOLVE: return sys_resolve(a0, a1);
    case SYS_NET_PING:    return sys_ping(a0, a1);
    case SYS_NET_CONTROL: return sys_control(p, a0, a1, a2);
    default:              return E_NOSYS;
    }
}
