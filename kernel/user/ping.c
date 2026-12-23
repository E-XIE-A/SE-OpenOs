/* ping HOST [COUNT]: is it there, and how long does an answer take? */
#include "netlib.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    char host[ARG_MAX], count[ARG_MAX];
    bool ok = true;
    uint64_t times = 4, answers = 0;
    arg = net_word(net_word(arg, host, sizeof host, &ok), count, sizeof count, &ok);
    if (!host[0] || (count[0] && (!parse_number(count, &times) || !times))) { print("usage: ping HOST [COUNT]\n"); return 2; }
    int64_t addr = sys_net_resolve(host, 0);
    if (addr < 0) { print("ping: "); print(host); print(": "); print(net_reason(addr)); print("\n"); return 1; }
    for (uint64_t i = 0; i < times; i++) {
        if (i) sys_sleep(50);
        int64_t us = sys_net_ping((uint32_t)addr, 0);
        net_print_addr((uint32_t)addr);
        if (us < 0) { print(": "); print(net_reason(us)); print("\n"); if (us != E_TIMEDOUT) return 1; continue; }
        answers++;
        print(": answer after "); print_number((uint64_t)us / 1000); print("."); print_number((uint64_t)us / 100 % 10); print(" ms\n");
    }
    print_number(answers); print(" of "); print_number(times); print(" answered\n");
    return answers ? 0 : 1;
}
