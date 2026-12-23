/* Console command "net": the address, counters and open connections. */
#include "net.h"
#include "kernel.h"

static void address(uint32_t a) { kprintf("%u.%u.%u.%u", a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255); }
static void row(const char *name, uint32_t a) { kprintf("%s", name); if (a) address(a); else kprintf("none"); kprintf("\n"); }
static void end_point(struct net_addr a) {
    char port[8];
    int n = 0;
    if (a.addr) address(a.addr); else kprintf("*");
    for (unsigned v = a.port; v; v /= 10) port[n++] = (char)('0' + v % 10);
    kprintf(":");
    while (n) kprintf("%c", port[--n]);
    kprintf("  ");
}
bool net_command(char *line) {
    static const char *const states[] = {"closed", "calling", "answering", "open", "finishing", "finished", "other side finished", "closing", "last answer", "waiting", "listening", "udp"};
    if (!line) { kprintf("net       network address and connections\n"); return true; }
    if (!streq(line, "net")) return false;
    struct net_status s;
    net_status_get(&s);
    if (!s.device) kprintf("No network device. Only connections inside this machine (127.0.0.1) work.\n");
    else {
        row("address  ", s.addr);
        row("mask     ", s.mask);
        row("gateway  ", s.gateway);
        row("names    ", s.dns);
        if (s.addr && s.lease_seconds == NET_NEVER) kprintf("lease    without end\n");
        else if (s.addr) kprintf("lease    %lu seconds left\n", s.lease_seconds);
        else kprintf("Still asking for an address.\n");
    }
    kprintf("received %lu packets, %lu bytes; sent %lu packets, %lu bytes\n", s.count.frames_in, s.count.bytes_in, s.count.frames_out, s.count.bytes_out);
    kprintf("refused as bad %lu, dropped %lu, sent again %lu, resets sent %lu\n", s.count.bad, s.count.dropped, s.count.resent, s.count.resets);
    struct net_entry e;
    for (uint64_t i = 0; i < NET_LISTENERS + NET_TCP_TABLE + NET_UDP_SOCKETS; i++) {
        if (!net_entry_at(i, &e)) continue;
        kprintf("pid %lu  ", e.owner);
        end_point(e.local);
        if (e.state != NET_LISTENING) end_point(e.remote);
        kprintf("%s\n", states[e.state]);
    }
    return true;
}
