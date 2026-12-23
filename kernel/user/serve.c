/* serve [PORT]: a tiny web server for the files in /www, or a built-in page when there are none.
 * Plain HTTP, only GET and HEAD. Every connection gets a copy of this program of its own, with the
 * connection as its handles 0 and 1, so a slow visitor does not stop the others. */
#include "netlib.h"
#define MAX_CHILDREN 8
#define VISITOR "-visitor"
static const char page[] = "<!doctype html><title>SE OpenOS</title><h1>SE OpenOS</h1><p>This page comes from a small kernel in QEMU. "
                           "Put files in /www to serve them.</p>\n";

static bool ends(const char *s, const char *with) {
    size_t n = net_length(s), m = net_length(with);
    return n >= m && same(s + n - m, with);
}
static int answer(const char *status, const char *type, uint64_t length) {
    print("HTTP/1.0 "); print(status);
    print("\r\nServer: SE-OpenOS\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\nContent-Type: "); print(type);
    print("\r\nContent-Length: "); print_number(length); print("\r\n\r\n");
    return 0;
}
static int refuse(const char *status) {
    answer(status, "text/plain", net_length(status) + 1);
    print(status); print("\n");
    return 0;
}
static int visitor(void) {
    static char request[2049];
    size_t n = 0;
    bool whole = false;
    int64_t until = sys_ticks() + 1000;
    while (!whole) {                        /* ten seconds for the whole request, however it trickles in */
        int64_t left = until - sys_ticks();
        if (left <= 0) return refuse("408 Too Slow");
        if (n == sizeof request - 1) return refuse("431 Request Too Large");
        sys_net_control(0, NET_SET_TIMEOUT, (uint64_t)left);
        int64_t got = sys_read(0, request + n, sizeof request - 1 - n);
        if (got == E_TIMEDOUT) return refuse("408 Too Slow");
        if (got <= 0) return 1;
        n += (size_t)got;
        for (size_t i = 1; i < n; i++) if (request[i] == '\n' && (request[i - 1] == '\n' || (i > 2 && request[i - 1] == '\r' && request[i - 2] == '\n'))) whole = true;
    }
    sys_net_control(1, NET_SET_TIMEOUT, 1000);
    request[n] = '\0';
    bool head_only = request[0] == 'H' && request[1] == 'E' && request[2] == 'A' && request[3] == 'D' && request[4] == ' ';
    if (!head_only && !(request[0] == 'G' && request[1] == 'E' && request[2] == 'T' && request[3] == ' ')) return refuse("405 Only GET and HEAD");
    static char path[PATH_MAX] = "/www";
    const char *s = request + (head_only ? 5 : 4);
    if (*s != '/') return refuse("400 Bad Request");
    size_t p = 4;
    for (; *s > 32 && *s < 127 && *s != '?'; s++) {
        if (p > PATH_MAX - 12) return refuse("414 Address Too Long");
        path[p++] = *s;
    }
    if (*s != ' ' && *s != '?' && *s != '\r' && *s != '\n') return refuse("400 Bad Request");
    if (path[p - 1] == '/') for (const char *i = "index.html"; *i; i++) path[p++] = *i;
    path[p] = '\0';
    struct file_stat info;
    int64_t file = sys_stat(path, &info);   /* the file system refuses "..", empty parts and odd names */
    if (!file && info.type != FILE_REGULAR) file = E_NOENT;
    if (!file) file = sys_open(path, OPEN_READ);
    if (file < 0) {
        if (!same(path, "/www/index.html")) return refuse(file == E_LIMIT ? "503 Busy" : "404 Not Found");
        answer("200 OK", "text/html", sizeof page - 1);
        if (!head_only) print(page);
        return 0;
    }
    answer("200 OK", ends(path, ".html") ? "text/html" : ends(path, ".txt") ? "text/plain" : "application/octet-stream", info.size);
    static char data[4096];
    for (uint64_t left = head_only ? 0 : info.size; left;) {
        int64_t got = sys_read(file, data, left < sizeof data ? left : sizeof data);
        if (got <= 0 || !write_all(1, data, (size_t)got)) return 1;
        left -= (uint64_t)got;
    }
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (same(arg, VISITOR)) return visitor();
    uint64_t port = 8080, served = 0;
    if (*arg && (!parse_number(arg, &port) || !port || port > 65535)) { print("usage: serve [PORT]   (plain HTTP, not encrypted)\n"); return 2; }
    static int64_t child[MAX_CHILDREN];
    int64_t listener = sys_net_listen((uint16_t)port);
    if (listener < 0) { print("serve: "); print(net_reason(listener)); print("\n"); return 1; }
    print("serve: port "); print_number(port); print(", plain HTTP\n");
    for (;;) {
        int free = -1, busy = 0;
        for (int i = 0; i < MAX_CHILDREN; i++) {
            if (child[i] && sys_wait_now(child[i]) != E_AGAIN) child[i] = 0;
            if (child[i]) busy++; else free = i;
        }
        if (free < 0) { sys_sleep(2); continue; }
        sys_net_control(listener, NET_SET_TIMEOUT, busy ? 50 : 0);      /* look after finished visitors now and then */
        struct net_addr from;
        int64_t h = sys_net_accept(listener, &from);
        if (h == E_TIMEDOUT) continue;
        if (h == E_LIMIT) { sys_sleep(5); continue; }
        if (h < 0) { print("serve: "); print(net_reason(h)); print("\n"); return 1; }
        int64_t pid;
        for (int tries = 0; (pid = sys_spawn_io("serve", VISITOR, h, h)) == E_AGAIN && tries < 100; tries++) sys_sleep(2);
        sys_close(h);
        if (pid > 0) child[free] = pid;
        print("serve: visitor "); print_number(++served); print(" from "); net_print_addr(from.addr); print(pid > 0 ? "\n" : ", no room\n");
    }
}
