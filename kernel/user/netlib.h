/* Text helpers for network programs. */
#ifndef OPENOS_NETLIB_H
#define OPENOS_NETLIB_H
#include "openos.h"

static inline void net_print_addr(uint32_t a) {
    for (int shift = 24; shift >= 0; shift -= 8) { print_number(a >> shift & 255); if (shift) print("."); }
}
static inline const char *net_reason(int64_t rc) {
    switch (rc) {
    case E_NOENT:     return "no such name";
    case E_INVAL:     return "not a usable address or name";
    case E_NOMEM: case E_LIMIT: return "too many connections, or out of memory";
    case E_EXIST:     return "that port is already in use";
    case E_NONET:     return "no network";
    case E_TIMEDOUT:  return "no answer";
    case E_REFUSED:   return "connection refused";
    case E_RESET:     return "the other side broke off the connection";
    case E_PERM:      return "this program may not use the network";
    default:          return "failed";
    }
}
static inline size_t net_length(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
/* Copies the next word and returns the text after it. Longer words are cut and *ok becomes false. */
static inline const char *net_word(const char *s, char *out, size_t size, bool *ok) {
    size_t n = 0;
    while (*s == ' ') s++;
    for (; *s && *s != ' '; s++) if (n < size - 1) out[n++] = *s; else *ok = false;
    out[n] = '\0';
    return s;
}
#endif
