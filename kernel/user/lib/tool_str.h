/* Strings, memory and numbers. */
#ifndef OPENOS_TOOL_STR_H
#define OPENOS_TOOL_STR_H
#include "../openos.h"

static inline size_t tool_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static inline void tool_move(void *to, const void *from, size_t n) {    /* may overlap */
    uint8_t *d = to;
    const uint8_t *s = from;
    if ((uintptr_t)d <= (uintptr_t)s) for (size_t i = 0; i < n; i++) d[i] = s[i];
    else while (n--) d[n] = s[n];
}
static inline void tool_fill(void *to, uint8_t value, size_t n) {
    uint8_t *d = to;
    for (size_t i = 0; i < n; i++) d[i] = value;
}
static inline int tool_compare_bytes(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}
static inline int tool_compare(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (uint8_t)*a == (uint8_t)*b ? 0 : (uint8_t)*a < (uint8_t)*b ? -1 : 1;
}
/* Copies as much as fits and always ends the copy. False if something was cut off. */
static inline bool tool_copy(char *to, size_t size, const char *from) {
    size_t n = 0;
    if (!size) return false;
    for (; from[n] && n < size - 1; n++) to[n] = from[n];
    to[n] = '\0';
    return !from[n];
}
static inline bool tool_append(char *to, size_t size, const char *more) {
    size_t n = tool_len(to);
    return n < size && tool_copy(to + n, size - n, more);
}
static inline const char *tool_find(const char *s, char c) {            /* NULL if it is not there */
    for (; *s; s++) if (*s == c) return s;
    return NULL;
}
static inline bool tool_starts(const char *s, const char *with) {
    while (*with) if (*s++ != *with++) return false;
    return true;
}
static inline bool tool_ends(const char *s, const char *with) {
    size_t n = tool_len(s), m = tool_len(with);
    return n >= m && !tool_compare(s + n - m, with);
}
static inline bool tool_blank(char c) { return c == ' ' || c == '\t'; }
static inline bool tool_digit(char c) { return c >= '0' && c <= '9'; }
static inline char tool_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* A whole decimal number up to max. False for anything else, and *out is then unchanged. */
static inline bool tool_number(const char *s, uint64_t max, uint64_t *out) {
    uint64_t v = 0;
    if (!*s) return false;
    for (; *s; s++) {
        if (!tool_digit(*s) || __builtin_mul_overflow(v, 10, &v) || __builtin_add_overflow(v, (uint64_t)(*s - '0'), &v)) return false;
    }
    if (v > max) return false;
    *out = v;
    return true;
}
static inline const char *tool_error(int64_t rc) {
    switch (rc) {
    case E_FAULT:  return "bad address";
    case E_INVAL:  return "bad path (they start with /), or the wrong kind of file";
    case E_NOENT:  return "not found";
    case E_NOMEM:  return "not enough memory";
    case E_AGAIN:  return "busy";
    case E_BADH:   return "cannot do that with this file";
    case E_LIMIT:  return "too large, or too many open files";
    case E_EXIST:  return "already exists, or the directory is not empty";
    case E_IO:     return "damaged or read-only disk, or no disk";
    case E_NOSPC:  return "the disk is full";
    case E_PERM:   return "not allowed";
    case E_NOSIG:  return "not from this build, and not signed";
    case E_BADSIG: return "its signature is wrong, or its key is not trusted";
    case E_PIPE:   return "nobody is reading";
    default:       return "failed";
    }
}
#endif
