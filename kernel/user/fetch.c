/* fetch http://HOST[:PORT][/PATH]: gets one file with HTTP/1.0 and writes it to standard output.
 * Plain HTTP only. There is no encryption: anyone on the way can read and change what is sent. */
#include "netlib.h"
#define HEAD_MAX 8192
static char head[HEAD_MAX + 1];

static int fail(const char *what, const char *why) { print("fetch: "); print(what); print(why); print("\n"); return 1; }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool starts(const char *s, const char *with) {       /* with is in small letters */
    while (*with) if (lower(*s++) != *with++) return false;
    return true;
}
static const char *field(const char *name) {                /* the value, up to the end of its line */
    for (const char *s = head; *s; s++) {
        if (*s != '\n' || !starts(s + 1, name)) continue;
        s += 1 + net_length(name);
        while (*s == ' ' || *s == '\t') s++;
        return s;
    }
    return NULL;
}
static bool split_url(const char *url, char *host, uint16_t *port, const char **path) {
    size_t n = 0;
    uint64_t number = 80;
    if (!starts(url, "http://")) return false;
    for (url += 7; *url && *url != '/' && *url != ':'; url++) host[n++] = *url;      /* the argument is shorter than host */
    host[n] = '\0';
    if (*url == ':') {
        char digits[ARG_MAX];
        for (n = 0, url++; *url && *url != '/'; url++) digits[n++] = *url;
        digits[n] = '\0';
        if (!parse_number(digits, &number) || !number || number > 65535) return false;
    }
    *port = (uint16_t)number;
    *path = *url ? url : "/";
    return host[0] != '\0';
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    char host[ARG_MAX], request[ARG_MAX + 96];
    const char *path;
    uint16_t port;
    if (starts(arg, "https:")) { print("fetch: https needs encryption, which this system does not have. Only plain http works.\n"); return 2; }
    if (!split_url(arg, host, &port, &path)) { print("usage: fetch http://HOST[:PORT][/PATH]   (plain HTTP, not encrypted)\n"); return 2; }
    for (const char *s = path; *s; s++) if (*s <= 32 || *s > 126) return fail(arg, ": odd character in the address") + 1;
    int64_t addr = sys_net_resolve(host, 0);
    if (addr < 0) return fail(host, addr == E_NOENT ? ": no such name" : addr == E_NONET ? ": no network" : addr == E_PERM ? ": not allowed" : ": cannot find its address");
    int64_t h = sys_net_connect((uint32_t)addr, port, 0);
    if (h < 0) { print("fetch: "); print(host); print(": "); print(net_reason(h)); print("\n"); return 1; }
    sys_net_control(h, NET_SET_TIMEOUT, 3000);

    const char *parts[] = {"GET ", path, " HTTP/1.0\r\nHost: ", host, "\r\nUser-Agent: SE-OpenOS\r\nConnection: close\r\n\r\n"};
    size_t n = 0;
    for (size_t i = 0; i < sizeof parts / sizeof *parts; i++) for (const char *s = parts[i]; *s; s++) request[n++] = *s;     /* the argument and at most 70 more */
    if (!write_all(h, request, n)) return fail(host, ": the connection broke");

    size_t have = 0, body = 0;                              /* the head ends at the first empty line */
    int64_t got;
    while (!body) {
        if (have == HEAD_MAX) return fail(host, ": the answer has an endless header");
        got = sys_read(h, head + have, HEAD_MAX - have);
        if (got <= 0) return fail(host, got ? ": the connection broke" : ": the answer ends inside its header");
        size_t from = have > 3 ? have - 3 : 0;
        have += (size_t)got;
        for (size_t i = from; i < have && !body; i++) {
            if (head[i] != '\n') continue;
            if (i + 1 < have && head[i + 1] == '\n') body = i + 2;
            else if (i + 2 < have && head[i + 1] == '\r' && head[i + 2] == '\n') body = i + 3;
        }
    }
    char first[512];
    size_t extra = have - body;                             /* at most one read, so at most 512 bytes */
    for (size_t i = 0; i < extra && i < sizeof first; i++) first[i] = head[body + i];
    head[body] = '\0';
    if (!starts(head, "http/1.") || head[8] != ' ' || head[9] < '0' || head[9] > '9') return fail(host, ": this is not an HTTP answer");
    bool good = head[9] == '2';
    const char *value = field("content-length:");
    if (field("transfer-encoding:")) return fail(host, ": the answer uses an encoding we do not know");
    uint64_t expect = 0, total = extra;
    bool known = value && *value >= '0' && *value <= '9';
    if (known) for (; *value >= '0' && *value <= '9'; value++) { if (expect > 1UL << 50) return fail(host, ": impossible length"); expect = expect * 10 + (uint64_t)(*value - '0'); }
    if (known && total > expect) total = expect;
    if (total && !write_all(1, first, total)) return 1;
    while (!known || total < expect) {
        size_t want = sizeof first;
        if (known && expect - total < want) want = expect - total;
        got = sys_read(h, first, want);
        if (got < 0) return fail(host, got == E_TIMEDOUT ? ": the server stopped sending" : ": the connection broke");
        if (!got) break;
        if (!write_all(1, first, (size_t)got)) return 1;
        total += (uint64_t)got;
    }
    if (known && total < expect) return fail(host, ": the file is incomplete");
    if (!good) { print("\nfetch: the server answered "); head[12] = '\0'; print(head + 9); print("\n"); return 1; }
    return 0;
}
