/* Network tests that need real programs. "nettest MODE [HOST PORT NUMBER]"; status 0 = passed.
 * Modes with a host are used by tests/net_scenarios.py, the others by kernel/selftest_net.c. */
#include "netlib.h"
#define ME 0x7f000001u
#define MAX_TEST_LISTEN 4                   /* NET_LISTENERS_PER_PROCESS in net.h */
#define CHECK(x) do { if (!(x)) { print("nettest: line "); print_number(__LINE__); print("\n"); return 1; } } while (0)
static char buf[8192];

/* The same bytes come out of pattern() in tests/net_scenarios.py. */
static uint32_t fill(uint32_t seed, char *p, size_t n) {
    for (size_t i = 0; i < n; i++) { seed = seed * 1103515245u + 12345u; p[i] = (char)(seed >> 16); }
    return seed;
}
static uint32_t check_seed;
static bool matches(const char *p, size_t n) {
    for (size_t i = 0; i < n; i++) { check_seed = check_seed * 1103515245u + 12345u; if (p[i] != (char)(check_seed >> 16)) return false; }
    return true;
}
static bool send_pattern(int64_t h, uint32_t seed, uint64_t total, uint64_t piece) {
    for (uint64_t left = total; left;) {
        size_t n = left < piece ? left : piece;
        seed = fill(seed, buf, n);
        if (!write_all(h, buf, n)) return false;
        left -= n;
    }
    return true;
}
static uint64_t receive_pattern(int64_t h, uint32_t seed) {  /* bytes that were right, up to the end */
    uint64_t total = 0;
    int64_t n;
    check_seed = seed;
    while ((n = sys_read(h, buf, sizeof buf)) > 0) { if (!matches(buf, (size_t)n)) return ~0UL; total += (uint64_t)n; }
    return n ? ~1UL : total;
}
static int64_t child(const char *mode) { return sys_spawn("nettest", mode); }
static int64_t call(uint16_t port) {        /* the listener may not be there yet */
    int64_t h = E_REFUSED;
    for (int i = 0; i < 200 && h == E_REFUSED; i++) { h = sys_net_connect(ME, port, 1000); if (h == E_REFUSED) sys_sleep(1); }
    return h;
}

/* ---- inside this machine ---- */
#define STREAM 200000
static int stream(void) {
    int64_t l = sys_net_listen(7001), pid = child("stream-client");
    struct net_addr from;
    CHECK(l >= 0 && pid > 0);
    int64_t h = sys_net_accept(l, &from);
    CHECK(h >= 0 && from.addr == ME && from.port >= 49152);
    CHECK(receive_pattern(h, 1) == STREAM);
    CHECK(send_pattern(h, 2, STREAM, 700)); /* the other direction, after the first one has ended */
    CHECK(!sys_close(h) && !sys_close(l));
    CHECK(sys_wait(pid) == 0);
    return 0;
}
static int stream_client(void) {
    int64_t h = call(7001);
    CHECK(h >= 0 && send_pattern(h, 1, STREAM, 8192));
    CHECK(!sys_net_control(h, NET_FINISH, 0) && sys_hwrite(h, "x", 1) == E_PIPE);
    CHECK(receive_pattern(h, 2) == STREAM);
    return 0;
}
static int refused(void) {
    for (int i = 0; i < 40; i++) CHECK(sys_net_connect(ME, 7999, 0) == E_REFUSED);      /* more than one program may hold: a failed call leaves nothing behind */
    CHECK(sys_net_connect(0, 80, 0) == E_INVAL && sys_net_connect(0xe0000001, 80, 0) == E_INVAL && sys_net_connect(0xffffffff, 80, 0) == E_INVAL);
    CHECK(sys_net_connect(ME, 0, 0) == E_INVAL && sys_net_listen(0) == E_INVAL);
    CHECK(syscall4(SYS_NET_CONNECT, 1UL << 32 | ME, 80, 0, 0) == E_INVAL && syscall4(SYS_NET_CONNECT, ME, 65616, 0, 0) == E_INVAL && syscall(SYS_NET_LISTEN, 65616, 0) == E_INVAL);
    CHECK(sys_net_resolve("127.0.0.1", 0) == ME && sys_net_resolve("LocalHost", 0) == ME);
    CHECK(sys_net_resolve("", 0) == E_INVAL && sys_net_resolve("a..b", 0) == E_INVAL && sys_net_resolve("a b", 0) == E_INVAL);
    return 0;
}
static int limits(void) {
    int64_t h[MAX_TEST_LISTEN + 1];
    for (int i = 0; i < MAX_TEST_LISTEN; i++) CHECK((h[i] = sys_net_listen((uint16_t)(7100 + i))) >= 0);
    CHECK(sys_net_listen(7100) == E_EXIST && sys_net_listen(7190) == E_LIMIT);
    CHECK(!sys_close(h[0]) && (h[0] = sys_net_listen(7100)) >= 0);
    int64_t a = sys_net_connect(ME, 7100, 0), b = sys_net_connect(ME, 7100, 0);     /* all 8 handles are now in use */
    CHECK(a >= 0 && b >= 0 && sys_net_connect(ME, 7100, 0) == E_LIMIT && sys_net_accept(h[0], NULL) == E_LIMIT);
    CHECK(!sys_close(a) && !sys_close(h[1]));
    CHECK(!sys_net_control(h[0], NET_SET_TIMEOUT, 100));
    for (int i = 0; i < 3; i++) CHECK((a = sys_net_accept(h[0], NULL)) >= 0 && (i == 2 || !sys_close(a)));  /* all three are still there: the refused accept took nobody */
    int64_t u = sys_net_udp(0, 0, 0);
    CHECK(u >= 0 && sys_net_udp(0, 0, 0) == E_LIMIT);
    return 0;                               /* the kernel closes everything */
}
static int udp(void) {
    int64_t a = sys_net_udp(7200, 0, 0), b = sys_net_udp(0, ME, 7200), c = sys_net_udp(0, 0, 0);
    struct net_addr from, to = { ME, 7200, 0 };
    CHECK(a >= 0 && b >= 0 && c >= 0 && sys_net_udp(7200, 0, 0) == E_EXIST && sys_net_udp(68, 0, 0) == E_EXIST);
    CHECK(sys_hwrite(b, "one", 3) == 3 && sys_net_receive(a, buf, sizeof buf, &from) == 3 && buf[0] == 'o' && from.addr == ME);
    fill(5, buf, NET_DATAGRAM_MAX);
    CHECK(sys_net_send(a, buf, NET_DATAGRAM_MAX, &from) == NET_DATAGRAM_MAX);
    CHECK(sys_net_receive(b, buf, sizeof buf, &from) == NET_DATAGRAM_MAX && from.port == 7200);
    check_seed = 5;
    CHECK(matches(buf, NET_DATAGRAM_MAX) && sys_net_send(a, buf, NET_DATAGRAM_MAX + 1, &to) == E_INVAL);
    /* b only hears its partner; c is a stranger who guesses the port. */
    struct net_entry e;
    uint16_t port = 0;
    for (uint64_t i = 0; sys_net_list(i, &e) != E_INVAL; i++) if (e.state == NET_UDP_OPEN && e.remote.port == 7200 && e.owner == (uint64_t)sys_getpid()) port = e.local.port;
    to.port = port;
    CHECK(port && sys_net_send(c, "bad", 3, &to) == 3 && !sys_net_control(b, NET_SET_TIMEOUT, 5) && sys_read(b, buf, 10) == E_TIMEDOUT);
    to.port = 7200;
    for (int i = 0; i < 100; i++) CHECK(sys_net_send(c, &i, sizeof i, &to) == sizeof i);    /* more than the queue holds */
    CHECK(!sys_net_control(a, NET_SET_TIMEOUT, 5));
    int n = 0, last = -1;
    while (sys_read(a, buf, 4) == 4) { CHECK(*(int *)(void *)buf > last); last = *(int *)(void *)buf; n++; }
    CHECK(n >= 11 && n <= 100);
    return 0;
}
static int bad_pointers(void) {
    static struct net_addr from;
    uint64_t kernel = 0xfffffff040200000UL, unmapped = 0x500000000UL;
    int64_t u = sys_net_udp(7300, 0, 0), l = sys_net_listen(7300);
    CHECK(u >= 0 && l >= 0);
    for (int i = 0; i < 2; i++) {
        uint64_t bad = i ? kernel : unmapped;
        CHECK(syscall4(SYS_NET_SEND, (uint64_t)u, bad, 10, (uintptr_t)&from) == E_FAULT && syscall4(SYS_NET_SEND, (uint64_t)u, (uintptr_t)buf, 10, bad) == E_FAULT);
        CHECK(syscall(SYS_NET_STATUS, bad, 0) == E_FAULT && syscall(SYS_NET_RESOLVE, bad, 0) == E_FAULT);
        struct net_addr self = { ME, 7300, 0 };
        CHECK(sys_net_send(u, "keep", 4, &self) == 4);
        CHECK(syscall4(SYS_NET_RECEIVE, (uint64_t)u, bad, 4, 0) == E_FAULT && syscall4(SYS_NET_RECEIVE, (uint64_t)u, (uintptr_t)buf, 4, bad) == E_FAULT);
        CHECK(sys_net_receive(u, buf, 4, &from) == 4 && buf[3] == 'p' && from.port == 7300);
        bool found = false;
        for (uint64_t k = 0; k < 400; k++) found |= syscall(SYS_NET_LIST, k, bad) == E_FAULT;
        CHECK(found);
        int64_t c = sys_net_connect(ME, 7300, 0);       /* a bad pointer must not cost us the connection */
        CHECK(c >= 0 && syscall(SYS_NET_ACCEPT, (uint64_t)l, bad) == E_FAULT);
        int64_t h = sys_net_accept(l, &from);
        CHECK(h >= 0 && sys_hwrite(c, "abc", 3) == 3 && syscall4(SYS_READ, (uint64_t)h, bad, 3, 0) == E_FAULT);
        CHECK(sys_read(h, buf, 3) == 3 && buf[2] == 'c' && !sys_close(h) && !sys_close(c));
    }
    CHECK(sys_net_accept(u, NULL) == E_BADH && sys_net_accept(77, NULL) == E_BADH && sys_net_receive(l, buf, 1, NULL) == E_BADH && sys_net_send(1, buf, 1, &from) == E_BADH);
    CHECK(sys_read(l, buf, 1) == E_BADH && sys_hwrite(l, buf, 1) == E_BADH && sys_net_control(1, NET_FINISH, 0) == E_BADH && sys_net_control(l, NET_FINISH, 0) == E_INVAL && sys_net_control(u, 9, 0) == E_INVAL);
    return 0;
}
static int closing(void) {
    int64_t l = sys_net_listen(7400), a = sys_net_connect(ME, 7400, 0), b = sys_net_accept(l, NULL);
    CHECK(l >= 0 && a >= 0 && b >= 0);
    CHECK(!sys_net_control(a, NET_SET_TIMEOUT, 10));
    int64_t t = sys_ticks();
    CHECK(sys_read(a, buf, 1) == E_TIMEDOUT && sys_ticks() - t >= 10 && sys_ticks() - t < 60);
    CHECK(sys_hwrite(b, "last words", 10) == 10 && !sys_close(b));
    sys_sleep(5);
    CHECK(sys_read(a, buf, 4) == 4 && sys_read(a, buf, 100) == 6 && buf[5] == 's' && sys_read(a, buf, 100) == 0 && sys_read(a, buf, 100) == 0);
    CHECK(!sys_close(a));
    /* Closing with unread data must not look like success to the sender. */
    CHECK((a = sys_net_connect(ME, 7400, 0)) >= 0 && (b = sys_net_accept(l, NULL)) >= 0);
    CHECK(sys_hwrite(a, "unread", 6) == 6);
    sys_sleep(5);
    CHECK(!sys_close(b) && !sys_net_control(a, NET_SET_TIMEOUT, 200) && sys_read(a, buf, 1) == E_RESET && sys_hwrite(a, "x", 1) == E_RESET && !sys_close(a));
    /* A connection waiting to be accepted ends when the listener closes. */
    CHECK((a = sys_net_connect(ME, 7400, 0)) >= 0);
    sys_sleep(5);
    CHECK(!sys_close(l) && !sys_net_control(a, NET_SET_TIMEOUT, 200) && sys_read(a, buf, 1) == E_RESET);
    /* A connection given to a child stays open until both have closed it. */
    CHECK((l = sys_net_listen(7400)) >= 0 && !sys_close(a) && (a = sys_net_connect(ME, 7400, 0)) >= 0 && (b = sys_net_accept(l, NULL)) >= 0);
    int64_t pid = sys_spawn_io("echo", "from the child", 0, b);
    CHECK(pid > 0 && !sys_close(b) && sys_wait(pid) == 0);
    int64_t got = 0, n;
    while ((n = sys_read(a, buf + got, 100)) > 0) got += n;
    CHECK(!n && got == 15 && buf[0] == 'f');
    return 0;
}
/* Waits for ever in the given call; the parent or the kernel kills us. */
static int stuck(char how) {
    int64_t l = sys_net_listen((uint16_t)(7500 + how)), a, b;
    if (how == 'a') sys_net_accept(l, NULL);
    if (how == 'u') { a = sys_net_udp(0, 0, 0); sys_read(a, buf, 1); }
    a = sys_net_connect(ME, (uint16_t)(7500 + how), 0);
    if (how == 'c') {                       /* nobody accepts: once the queue is full, a call is not answered */
        for (int i = 0; i < 4; i++) { if (sys_net_connect(ME, (uint16_t)(7500 + how), 0) < 0) return 2; }
        for (int i = 0; i < 3; i++) if (sys_spawn("nettest", "fill-queue") < 0) return 3;
        for (;;) sys_sleep(100);
    }
    b = sys_net_accept(l, NULL);
    if (how == 'r') sys_read(b, buf, 1);
    if (how == 'w') while (sys_hwrite(b, buf, sizeof buf) > 0) { }
    return 1;                               /* must not get here */
}
static int fill_queue(void) {
    for (int i = 0; i < 6; i++) sys_net_connect(ME, 7500 + 'c', 100000);
    return 1;
}
static int spray(void) {                    /* many short connections in a row */
    int64_t l = sys_net_listen(7600);
    for (int i = 0; i < 300; i++) {
        int64_t a = sys_net_connect(ME, 7600, 0), b = sys_net_accept(l, NULL);
        if (a < 0 || b < 0) { print_number((uint64_t)i); print(" "); print(net_reason(a < 0 ? a : b)); print("\n"); return 1; }
        CHECK(sys_hwrite(a, &i, 4) == 4 && !sys_close(a) && sys_read(b, buf, 100) == 4 && *(int *)(void *)buf == i && sys_read(b, buf, 1) == 0 && !sys_close(b));
    }
    return 0;
}

/* ---- with a partner outside ---- */
static int get(uint32_t addr, uint16_t port, uint64_t n) {
    int64_t t = sys_ticks(), h = sys_net_connect(addr, port, 0);
    if (h < 0) { print(net_reason(h)); print("\n"); return 1; }
    uint64_t got = receive_pattern(h, 1);
    CHECK(got == n);
    print("got "); print_number(got); print(" bytes, all right, ticks "); print_number((uint64_t)(sys_ticks() - t)); print("\n");
    return 0;
}
static int put(uint32_t addr, uint16_t port, uint64_t n) {
    int64_t t = sys_ticks(), h = sys_net_connect(addr, port, 0);
    if (h < 0) { print(net_reason(h)); print("\n"); return 1; }
    CHECK(send_pattern(h, 1, n, sizeof buf) && !sys_net_control(h, NET_FINISH, 0));
    int64_t got = sys_read(h, buf, 100);
    CHECK(got > 0);
    print("partner says: "); sys_write(buf, (size_t)got); print("ticks "); print_number((uint64_t)(sys_ticks() - t)); print("\n");
    return buf[0] == 'O' && buf[1] == 'K' ? 0 : 1;
}
static int many(uint32_t addr, uint16_t port, uint64_t n) {     /* five at a time */
    for (uint64_t done = 0; done < n;) {
        int64_t h[5];
        for (int i = 0; i < 5; i++) CHECK((h[i] = sys_net_connect(addr, port, 0)) >= 0);
        for (int i = 0; i < 5; i++, done++) { uint64_t v = done; CHECK(sys_hwrite(h[i], &v, sizeof v) == sizeof v); }
        for (int i = 4; i >= 0; i--) { uint64_t v = 0; CHECK(sys_read(h[i], &v, sizeof v) == sizeof v && v == ~(done - 5 + (uint64_t)i) && !sys_close(h[i])); }
    }
    print("many: all answers right\n");
    return 0;
}
static int udp_out(uint32_t addr, uint16_t port, uint64_t n) {
    int64_t h = sys_net_udp(0, addr, port);
    CHECK(h >= 0 && !sys_net_control(h, NET_SET_TIMEOUT, 100));
    for (uint64_t i = 0; i < n; i++) {
        CHECK(sys_hwrite(h, &i, sizeof i) == sizeof i);
        CHECK(sys_read(h, buf, sizeof buf) == sizeof i && *(uint64_t *)(void *)buf == ~i);
    }
    print("udp: all answers right\n");
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    char mode[ARG_MAX], host[ARG_MAX], port[ARG_MAX], number[ARG_MAX];
    bool ok = true;
    uint64_t p = 0, n = 0;
    net_word(net_word(net_word(net_word(arg, mode, sizeof mode, &ok), host, sizeof host, &ok), port, sizeof port, &ok), number, sizeof number, &ok);
    if (same(mode, "stream")) return stream();
    if (same(mode, "stream-client")) return stream_client();
    if (same(mode, "refused")) return refused();
    if (same(mode, "limits")) return limits();
    if (same(mode, "udp")) return udp();
    if (same(mode, "bad-pointers")) return bad_pointers();
    if (same(mode, "closing")) return closing();
    if (same(mode, "stuck")) return stuck(host[0]);
    if (same(mode, "fill-queue")) return fill_queue();
    if (same(mode, "spray")) return spray();
    int64_t addr = sys_net_resolve(host, 0);
    if (addr < 0 || !parse_number(port, &p) || !parse_number(number, &n)) { print("nettest: "); print(addr < 0 ? net_reason(addr) : "bad arguments"); print("\n"); return 2; }
    if (same(mode, "get")) return get((uint32_t)addr, (uint16_t)p, n);
    if (same(mode, "put")) return put((uint32_t)addr, (uint16_t)p, n);
    if (same(mode, "many")) return many((uint32_t)addr, (uint16_t)p, n);
    if (same(mode, "udp-out")) return udp_out((uint32_t)addr, (uint16_t)p, n);
    return 2;
}
