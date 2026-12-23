/* netstat: addresses, counters and connections of the whole system. */
#include "netlib.h"
static void end_point(struct net_addr a) {
    if (a.addr) net_print_addr(a.addr); else print("*");
    print(":"); print_number(a.port); print("  ");
}
static void row(const char *name, uint32_t a) { print(name); if (a) net_print_addr(a); else print("none"); print("\n"); }
static void count(const char *name, uint64_t n) { print(name); print_number(n); }
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    static const char *const states[] = {"closed", "syn-sent", "syn-received", "established", "fin-wait-1", "fin-wait-2", "close-wait", "closing", "last-ack", "time-wait", "listening", "udp"};
    struct net_status s;
    struct net_entry e;
    if (sys_net_status(&s)) return 1;
    if (!s.device) print("no network device\n");
    else { row("address ", s.addr); row("gateway ", s.gateway); row("names   ", s.dns); }
    count("in ", s.count.frames_in); count(" packets, out ", s.count.frames_out); count(", bad ", s.count.bad);
    count(", dropped ", s.count.dropped); count(", sent again ", s.count.resent); print("\n");
    print("PID  LOCAL  REMOTE  STATE  UNREAD  UNSENT\n");
    for (uint64_t i = 0;; i++) {
        int64_t rc = sys_net_list(i, &e);
        if (rc == E_NOENT) continue;
        if (rc) return rc == E_INVAL ? 0 : 1;
        print_number(e.owner); print("  ");
        end_point(e.local); end_point(e.remote);
        print(states[e.state < sizeof states / sizeof *states ? e.state : 0]);
        count("  ", e.receive_queue); count("  ", e.send_queue); print("\n");
    }
}
