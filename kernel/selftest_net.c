/* Network self-tests. They use 127.0.0.1, so they run with and without a network device. */
#include "net.h"
#include "handle.h"
#include "virtio.h"

static void (*check)(bool ok, const char *name);

static int buffers_in_use(void) {
    int n = 0;
    uint64_t flags = irq_save();
    for (int i = 0; i < NET_TCP_TABLE; i++) n += net_conns[i].used && net_conns[i].tx;
    irq_restore(flags);
    return n;
}
static void settle(void) { for (int i = 0; i < 1500 && (proc_count() || buffers_in_use()); i++) thread_sleep(1); }
static int finish(int pid, uint64_t limit) {
    if (pid < 0) return pid;
    for (uint64_t i = 0; i < limit && !proc_finished((uint64_t)pid); i++) thread_sleep(1);
    bool ended = proc_finished((uint64_t)pid);
    if (!ended) proc_kill((uint64_t)pid, 0);
    int status = proc_wait((uint64_t)pid, 0);
    return ended ? status : -100;
}
static void program(const char *arg, const char *what) {
    size_t before = pmm_free_count();
    int status = finish(proc_spawn("nettest", arg, 0), 6000);
    settle();
    bool clean = pmm_free_count() == before && !proc_count() && !buffers_in_use();
    if (status || !clean) kprintf("      status %d, pages lost %ld, processes left %d, buffers %d\n", status, (long)(before - pmm_free_count()), proc_count(), buffers_in_use());
    check(!status && clean, what);
    if (!clean) for (uint64_t pid = 1; pid < 100000; pid++) proc_kill(pid, 0);
}
static bool waiting(int pid) {              /* has it come to rest in a system call? */
    struct proc_row row;
    struct thread_info t = {0};
    for (int i = 0; i < MAX_PROCS; i++) if (proc_row(i, &row) && row.pid == (uint64_t)pid) sched_info(row.tid, &t);
    return t.state && streq(t.state, "blocked");
}
static void test_kill(void) {
    static const struct { const char *arg, *what; } cases[] = {
        {"stuck a", "net: a program waiting for a visitor can be killed"}, {"stuck r", "net: a blocked reader can be killed"},
        {"stuck w", "net: a blocked writer can be killed"}, {"stuck u", "net: a program waiting for a datagram can be killed"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        size_t before = pmm_free_count();
        int pid = proc_spawn("nettest", cases[i].arg, 0);
        for (int k = 0; k < 500 && !waiting(pid); k++) thread_sleep(1);
        thread_sleep(10);
        bool ok = pid > 0 && !proc_finished((uint64_t)pid) && waiting(pid);
        proc_kill((uint64_t)pid, 0);
        for (int k = 0; k < 100 && !proc_finished((uint64_t)pid); k++) thread_sleep(1);
        ok = ok && proc_finished((uint64_t)pid);
        if (!ok) { kprintf("      it does not stop\n"); check(false, cases[i].what); return; }
        proc_wait((uint64_t)pid, 0);
        settle();
        check(pmm_free_count() == before, cases[i].what);
    }
    /* One family: together they fill the queue of connections nobody accepts, then the last one waits. */
    size_t before = pmm_free_count();
    int pid = proc_spawn("nettest", "stuck c", 0);
    struct net_entry e;
    bool calling = false;
    for (int k = 0; k < 500 && !calling; k++) {
        thread_sleep(1);
        for (uint64_t i = 0; i < NET_LISTENERS + NET_TCP_TABLE; i++) calling |= net_entry_at(i, &e) && e.state == NET_SYN_SENT;
    }
    thread_sleep(5);
    proc_foreground((uint64_t)pid);
    proc_interrupt(true);
    proc_foreground(0);
    proc_wait((uint64_t)pid, 0);
    for (int k = 0; k < 200 && proc_count(); k++) thread_sleep(1);
    bool ended = !proc_count();
    settle();
    check(calling && ended && pmm_free_count() == before, "net: a program waiting for an answer to its call can be killed");
}
static void test_limits(void) {
    size_t before = pmm_free_count();
    uint64_t flags = irq_save();            /* the thread cannot run: every call stays unanswered */
    struct net_tcp *c[NET_TCP_LIVE + 1];
    struct net_listener *l;
    int n = 0, rc = 0, one = 0;
    bool ok = net_tcp_listen(900, 7700, &l) == 0;
    while (one <= NET_TCP_PER_PROCESS && !(rc = net_tcp_connect(900, NET_LOCALHOST, 7700, &c[n]))) n++, one++;
    ok = ok && one == NET_TCP_PER_PROCESS && rc == E_LIMIT;
    for (uint64_t owner = 901; n <= NET_TCP_LIVE; owner++) {
        int got = 0;
        while (n <= NET_TCP_LIVE && !(rc = net_tcp_connect(owner, NET_LOCALHOST, 7700, &c[n]))) n++, got++;
        if (!got) break;
    }
    ok = ok && n == NET_TCP_LIVE && before - pmm_free_count() == 2u * NET_TCP_LIVE;
    for (int i = 0; i < n; i++) net_tcp_release(c[i]);
    net_listener_release(l);
    irq_restore(flags);
    settle();
    check(ok && pmm_free_count() == before, "net: connections per program and in total are limited");

    ok = true;
    for (int i = 0; i < 2; i++) {
        flags = irq_save();
        pmm_fail_after = i;
        ok = ok && net_tcp_connect(900, NET_LOCALHOST, 7700, &c[0]) == E_NOMEM;
        pmm_fail_after = -1;
        irq_restore(flags);
    }
    struct net_udp *u;
    pmm_fail_after = 0;
    ok = ok && net_udp_open(900, 0, 0, 0, &u) == E_NOMEM;
    pmm_fail_after = -1;
    struct net_udp *some[NET_UDP_PER_PROCESS + 1];
    int opened = 0;
    flags = irq_save();
    while (opened <= NET_UDP_PER_PROCESS && !net_udp_open(900, 0, 0, 0, &some[opened])) opened++;
    ok = ok && opened == NET_UDP_PER_PROCESS;
    while (opened) net_udp_release(some[--opened]);
    irq_restore(flags);
    check(ok && pmm_free_count() == before, "net: running out of memory is reported and loses nothing");
}
static void test_random(void) {
    uint64_t seen[64];
    bool ok = true;
    unsigned ones[64] = {0};
    for (int i = 0; i < 64; i++) {
        seen[i] = net_random();
        for (int k = 0; k < i; k++) ok = ok && seen[k] != seen[i];
        for (int b = 0; b < 64; b++) ones[b] += seen[i] >> b & 1;
    }
    for (int b = 0; b < 64; b++) ok = ok && ones[b] > 8 && ones[b] < 56;
    check(ok, "net: random numbers do not repeat and use every bit");
    struct net_tcp *a, *b;
    uint64_t flags = irq_save();
    ok = !net_tcp_connect(900, NET_LOCALHOST, 7799, &a);
    if (ok && !(ok = !net_tcp_connect(900, NET_LOCALHOST, 7799, &b))) net_tcp_release(a);
    if (ok) {
        uint32_t apart = b->iss - a->iss;
        ok = apart > 1000000 && apart < 0u - 1000000 && a->lport != b->lport && a->lport >= 49152;
        net_tcp_release(a);
        net_tcp_release(b);
    }
    irq_restore(flags);
    check(ok, "net: first sequence numbers and own ports cannot be guessed from the last ones");
}
static void test_web(void) {
    size_t before = pmm_free_count();
    int server = proc_spawn("serve", "7800", 0);
    thread_sleep(5);
    int good = finish(proc_spawn("fetch", "http://localhost:7800/", 0), 2000);
    int missing = finish(proc_spawn("fetch", "http://127.0.0.1:7800/none", 0), 2000);
    int escape = finish(proc_spawn("fetch", "http://127.0.0.1:7800/../etc", 0), 2000);
    int closed = finish(proc_spawn("fetch", "http://127.0.0.1:7801/", 0), 2000);
    int secure = finish(proc_spawn("fetch", "https://localhost/", 0), 2000);
    int list = finish(proc_spawn("netstat", "", 0), 2000);
    bool alive = !proc_finished((uint64_t)server);
    proc_kill((uint64_t)server, 0);
    proc_wait((uint64_t)server, 0);
    settle();
    check(!good && missing == 1 && escape == 1 && closed == 1 && secure == 2 && !list && alive, "net: serve and fetch work together");
    check(pmm_free_count() == before && !proc_count(), "net: the web server leaves nothing behind");
}
void selftest_net(void (*report)(bool ok, const char *name)) {
    check = report;
    test_random();
    test_limits();
    program("stream", "net: 200 KB each way arrive complete and in order");
    net_test_loss = 5;
    program("stream", "net: the same with every twentieth packet lost");
    net_test_loss = 0;
    program("refused", "net: closed ports, bad addresses and bad names are reported");
    program("limits", "net: ports, listeners and handles are limited");
    program("udp", "net: datagrams keep their borders, partners and limits");
    program("bad-pointers", "net: bad pointers and wrong handles are refused and lose no data");
    program("closing", "net: closing, timeouts and shared connections work");
    program("spray", "net: 300 short connections in a row");
    test_kill();
    test_web();
}
