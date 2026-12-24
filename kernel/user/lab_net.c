/* Network load for the virtual laboratory (documentation/VIRTUAL-LAB.md). Both ends check every byte. The other
 * end is another copy of this program, or lab/net.py on the host, which speaks the same small language:
 *
 *   the caller sends HEAD bytes (what to do, a key, how much each side sends), then "up" bytes of pattern(key);
 *   at the same time the other side sends "down" bytes of pattern(key + 1), and TAIL bytes once it has everything.
 *
 * Exit status 0 = fine, SHORT = no room, BROKE = a connection ended early or stood still (allowed only where the
 * network is bad or somebody was stopped), 60 to 63 = a broken promise. */
#include "lab_lib.h"
#define SELF  "lab_net"
#define HERE  0x7f000001u
#define BROKE 104
#define HEAD  24u
#define TAIL  8u
#define MAGIC 0x3142414cu
#define PATIENCE 3000                       /* ticks without any progress */
#define AT_ONCE 5                           /* of 8 handles, the console has two and the listener one */
#define MORE  (-1)
/* What the other side should do besides. lab/net.py has the same numbers. FINISH: the caller closes its half first. */
enum { FINISH = 1, SLOW = 2, MUTE = 4, BREAK = 8, EARLY = 16 };

struct talk {
    int64_t h;                              /* -1: not in use */
    bool caller, patient, finished, ended;  /* patient: waits in the kernel; finished: we send no more; ended: they send no more */
    uint32_t op, up, down;
    uint64_t key, sent, got, moved;
    uint8_t head[HEAD];
};
static uint8_t buf[IO_MAX], sent_before[NET_DATAGRAM_MAX];

static uint32_t get(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static uint8_t tail(const struct talk *t, uint64_t at) { return (uint8_t)(at < 4 ? t->up >> at * 8 : (uint8_t)"DONE"[at - 4]); }
static uint8_t byte_out(const struct talk *t, uint64_t at) {
    if (t->caller) return at < HEAD ? t->head[at] : pattern(t->key, at - HEAD);
    return at < t->down ? pattern(t->key + 1, at) : tail(t, at - t->down);
}
static uint8_t byte_in(const struct talk *t, uint64_t at) {
    if (!t->caller) return pattern(t->key, at - HEAD);
    return at < t->down ? pattern(t->key + 1, at) : tail(t, at - t->down);
}
static uint64_t all_in(const struct talk *t) { return t->caller ? (uint64_t)t->down + TAIL : t->got < HEAD ? HEAD : (uint64_t)HEAD + t->up; }
static uint64_t all_out(const struct talk *t) {
    if (t->caller) return (uint64_t)HEAD + t->up;
    if (t->got < HEAD) return 0;
    return t->down + (t->got == all_in(t) && (t->ended || !(t->op & FINISH)) ? TAIL : 0);
}
/* What an error on a connection means: only these can come from the network. */
static int broke(int64_t rc) { return rc == E_RESET || rc == E_PIPE || rc == E_TIMEDOUT || rc == E_REFUSED || rc == E_NONET ? BROKE : 63; }
static int ended(const struct talk *t, int64_t rc) {        /* one line for whoever has to find out why; rc 0: closed by them, or nothing moved */
    char line[200], *p = add_text(line, t->caller ? "      broken off, our call: error -" : "      broken off, their call: error -");
    uint64_t n[] = { (uint64_t)-rc, t->op, t->sent, all_out(t), t->got, all_in(t), (uint64_t)sys_ticks() - t->moved, t->patient };
    static const char *const names[] = { "", ", op ", ", sent ", " of ", ", got ", " of ", ", ticks since anything moved ", ", patient " };
    for (int i = 0; i < 8; i++) p = add_number(add_text(p, names[i]), n[i]);
    add_text(p, "\n");
    if (!(t->op & (BREAK | EARLY))) print(line);
    return rc ? broke(rc) : BROKE;
}
static int take(struct talk *t, uint64_t n) {       /* n bytes in buf have arrived */
    uint64_t i = 0;
    for (; i < n && !t->caller && t->got < HEAD; i++) {
        t->head[t->got++] = buf[i];
        if (t->got < HEAD) continue;
        if (get(t->head) != MAGIC) return 60;
        t->op = get(t->head + 4);
        t->key = get(t->head + 8) | (uint64_t)get(t->head + 12) << 32;
        t->up = get(t->head + 16);
        t->down = get(t->head + 20);
    }
    if (t->got + (n - i) > all_in(t)) return 61;    /* more than there should be */
    for (; i < n; i++, t->got++) {
        if (buf[i] == byte_in(t, t->got)) continue;
        say(t->caller ? "      wrong answer at byte, of, found: " : "      wrong data at byte, of, found: ", t->got, all_in(t), buf[i]);
        return 60;
    }
    return 0;
}
/* A little of both directions. MORE, or how it ended. */
static int step(struct talk *t) {
    uint64_t all = all_out(t), was = t->sent + t->got + t->ended;
    int64_t rc, start = sys_ticks();
    if (t->sent < all) {
        uint64_t n = 1 + below(sizeof buf);
        if (n > all - t->sent) n = all - t->sent;
        for (uint64_t i = 0; i < n; i++) buf[i] = byte_out(t, t->sent + i);
        rc = sys_hwrite(t->h, buf, n);
        if (rc > 0) t->sent += (uint64_t)rc;
        else if (rc != E_TIMEDOUT) return ended(t, rc);
    }
    if (t->caller && (t->op & FINISH) && t->sent == all && !t->finished) {
        t->finished = true;
        if (sys_net_control(t->h, NET_FINISH, 0)) return 63;
    }
    if (!t->ended && !(t->patient && t->sent < all)) {
        rc = sys_read(t->h, buf, 1 + below(!t->caller && t->op & SLOW ? 500 : sizeof buf));
        if (rc > 0) { int bad = take(t, (uint64_t)rc); if (bad) return bad; }
        else if (!rc) { t->ended = true; if (t->got < all_in(t)) return ended(t, 0); }
        else if (rc != E_TIMEDOUT) return ended(t, rc);
    }
    if (t->caller && t->ended) return t->sent == all ? 0 : 61;
    if (!t->caller && t->got >= HEAD) {
        if (t->sent == (uint64_t)t->down + TAIL) return 0;
        uint64_t half = ((uint64_t)t->up + t->down) / 2;
        bool there = t->sent + t->got > HEAD + half;
        if (there && t->op & (BREAK | EARLY)) return 0;     /* with unread data, that is a reset */
        if (there && t->op & MUTE) { t->op &= ~(uint32_t)MUTE; sys_sleep(50 + below(150)); }
        if (t->op & SLOW) sys_sleep(1);
    }
    int64_t now = sys_ticks();
    if (t->sent + t->got + t->ended != was) t->moved = (uint64_t)now;
    else if ((uint64_t)now - t->moved > PATIENCE) return ended(t, 0);
    else if (now == start) sys_sleep(1);
    return MORE;
}

/* ---- the caller ---- */
static uint32_t size(uint32_t most) { return (uint32_t)below(below(4) ? 3000 : below(4) ? 60000 : most); }
static int call(struct talk *t, uint32_t addr, uint16_t port) {
    uint32_t most = addr == HERE ? 60000 : 400000;
    *t = (struct talk){ .h = -1, .caller = true, .patient = !below(3), .key = next(), .up = size(most), .down = size(most) };
    t->op = (below(2) ? FINISH : 0) | (below(4) ? 0 : SLOW << below(4));
    put(t->head, MAGIC);
    put(t->head + 4, t->op);
    put(t->head + 8, (uint32_t)t->key);
    put(t->head + 12, (uint32_t)(t->key >> 32));
    put(t->head + 16, t->up);
    put(t->head + 20, t->down);
    int64_t h = sys_net_connect(addr, port, 0);
    if (h < 0) return scarce(h) ? SHORT : broke(h);
    if (sys_net_control(h, NET_SET_TIMEOUT, t->patient ? PATIENCE : 1 + below(3))) return 63;
    t->h = h;
    t->moved = (uint64_t)sys_ticks();
    return 0;
}
/* Datagrams may get lost, come late or twice, but whatever comes is a whole answer to something we asked. */
static int datagrams(uint32_t addr, uint16_t port) {
    int64_t h = sys_net_udp(0, addr, port), rc;
    if (h < 0) return scarce(h) ? SHORT : broke(h);
    if (sys_net_control(h, NET_SET_TIMEOUT, 50)) return 63;
    for (int round = 0; round < 4; round++) {
        uint64_t key = next() | 1, n = 8 + below(NET_DATAGRAM_MAX - 7);
        bool right = false, plain = n <= 512;       /* read and write take 512 bytes at a time (NETWORKING.md) */
        for (int tries = 0; tries < 8 && !right; tries++) {
            put(sent_before, (uint32_t)key);
            put(sent_before + 4, (uint32_t)(key >> 32));
            for (uint64_t i = 8; i < n; i++) sent_before[i] = pattern(key, i);
            rc = plain ? sys_hwrite(h, sent_before, n) : sys_net_send(h, sent_before, n, 0);
            if (rc != (int64_t)n) { sys_close(h); return broke(rc); }
            while (!right && (rc = sys_net_receive(h, buf, sizeof buf, 0)) >= 0) {
                for (int64_t i = 0; i < rc; i++) buf[i] ^= 255;
                uint64_t found = rc >= 8 ? get(buf) | (uint64_t)get(buf + 4) << 32 : 0;
                for (int64_t i = 8; i < rc; i++) if (buf[i] != pattern(found, (uint64_t)i)) return 60;
                if (rc < 8 || (found == key && rc != (int64_t)n)) return 60;
                right = found == key;
            }
            if (!right && rc != E_TIMEDOUT) { sys_close(h); return broke(rc); }
        }
        if (!right) { sys_close(h); return BROKE; }
    }
    return sys_close(h) ? 63 : 0;
}
static int ping(uint32_t addr) {
    int64_t rc = E_TIMEDOUT;
    for (int i = 0; i < 6 && rc == E_TIMEDOUT; i++) rc = sys_net_ping(addr, 100);
    return rc >= 0 ? 0 : scarce(rc) ? SHORT : broke(rc);
}
static int worse(int a, int b) {            /* a broken promise, then a broken connection, then a lack of something */
    int rank[] = { a, b };
    for (int i = 0; i < 2; i++) rank[i] = !rank[i] ? 0 : rank[i] == SHORT ? 1 : rank[i] == BROKE ? 2 : 3;
    return rank[0] >= rank[1] ? a : b;
}
static int talk(uint64_t n, uint32_t addr, uint16_t port) {
    struct talk t[AT_ONCE - 1];
    uint64_t open = 0, most = 1 + below(AT_ONCE - 1);
    int result = 0;
    for (int i = 0; i < AT_ONCE - 1; i++) t[i].h = -1;
    while (n || open) {
        for (int i = 0; i < AT_ONCE - 1; i++) {
            int rc;
            if (t[i].h < 0) {
                if (!n || open >= most || (open && below(4))) continue;
                n--;
                if (addr != HERE && !below(4)) result = worse(below(3) ? datagrams(addr, port) : ping(addr), result);
                rc = call(&t[i], addr, port);
                if (rc == SHORT) sys_sleep(5);
                if (!rc) open++;
                result = worse(rc, result);
                continue;
            }
            if ((rc = step(&t[i])) == MORE) continue;
            if (rc == BROKE && t[i].op & (BREAK | EARLY)) rc = 0;       /* we asked for it */
            sys_close(t[i].h);
            t[i].h = -1;
            open--;
            result = worse(rc, result);
        }
        if (result >= 60 && result <= 63) return result;
    }
    return result;
}

/* ---- the other side ---- */
/* Answers n calls, or as long as child runs. Whoever calls may go away in the middle. */
static int answer(int64_t l, uint64_t n, int64_t child, int64_t *status) {
    struct talk t[AT_ONCE];
    uint64_t open = 0;
    int result = 0;
    *status = E_AGAIN;
    for (int i = 0; i < AT_ONCE; i++) t[i].h = -1;
    while (open || (n && *status == E_AGAIN)) {
        int spare = -1;
        for (int i = 0; i < AT_ONCE; i++) {
            if (t[i].h < 0) { spare = i; continue; }
            int rc = step(&t[i]);
            if (rc == MORE) continue;
            sys_close(t[i].h);
            t[i].h = -1;
            open--;
            if (child > 0 || rc != BROKE) result = worse(rc, result);
        }
        if (n && spare >= 0) {
            if (sys_net_control(l, NET_SET_TIMEOUT, open ? 1 : 10)) return 63;
            int64_t h = sys_net_accept(l, 0);
            if (h >= 0) {
                t[spare] = (struct talk){ .h = h, .moved = (uint64_t)sys_ticks() };
                if (sys_net_control(h, NET_SET_TIMEOUT, 1 + below(3))) return 63;
                open++;
                n--;
            } else if (h != E_TIMEDOUT && !scarce(h)) return 63;
            else if (h != E_TIMEDOUT && !open) sys_sleep(5);
        }
        if (result >= 60 && result <= 63) return result;
        if (child > 0 && *status == E_AGAIN) *status = syscall(SYS_WAIT, (uint64_t)child, WAIT_NOW);
    }
    return result;
}
static int64_t listen(uint16_t *port, bool any) {
    int64_t l = E_EXIST;
    for (int i = 0; i < 20 && l == E_EXIST; i++) {
        if (any) *port = (uint16_t)(20000 + below(20000));
        l = sys_net_listen(*port);
        if (l == E_EXIST && !any) sys_sleep(20);
    }
    return l;
}
static int pair(void) {                     /* two programs on this machine */
    char arg[ARG_MAX];
    uint16_t port = 0;
    uint64_t n = 1 + below(5);
    int64_t l = listen(&port, true), status;
    if (l < 0) return scarce(l) || l == E_EXIST ? SHORT : 63;
    char *end = add_number(add_text(add_number(add_text(arg, "talk "), next() >> 32), " "), n);
    add_number(add_text(add_number(add_text(end, " "), HERE), " "), port);
    int64_t child = sys_spawn(SELF, arg);
    if (child < 0) return scarce(child) ? SHORT : 63;
    int result = answer(l, n, child, &status);
    if (result >= 60 && result <= 63) return result;
    if (sys_close(l)) return 63;
    if (status == E_AGAIN) status = sys_wait(child);
    if (status == STATUS_KILLED) return BROKE;
    return status < 0 || status > 255 ? 63 : worse((int)status, result);
}

int main(const char *arg, uint64_t leftovers) {
    if (leftovers) return 1;
    if (command(&arg, "talk")) {
        rng = number(&arg);
        uint64_t n = number(&arg), addr = number(&arg);
        return talk(n, (uint32_t)addr, (uint16_t)number(&arg));
    }
    if (command(&arg, "pair")) { rng = number(&arg); return pair(); }
    if (command(&arg, "answer")) {
        rng = number(&arg);
        uint16_t port = (uint16_t)number(&arg);
        int64_t l = listen(&port, false), status;
        return l < 0 ? SHORT : answer(l, ~0UL, 0, &status);
    }
    return 2;
}
