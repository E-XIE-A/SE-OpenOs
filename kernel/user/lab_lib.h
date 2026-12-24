/* What the programs of the virtual laboratory share (documentation/VIRTUAL-LAB.md): random numbers that the
 * host can work out too, a pattern for every byte that is written or sent, words, and what an exit status means. */
#ifndef SE_OPENOS_LAB_LIB_H
#define SE_OPENOS_LAB_LIB_H
#include "openos.h"

#define SHORT 100                           /* no memory, handles, process slots or disk space: allowed */
static uint64_t rng;
static inline uint64_t next(void) {         /* splitmix64; lab/content.py has the same one */
    uint64_t z = (rng += 0x9e3779b97f4a7c15UL);
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9UL;
    z = (z ^ z >> 27) * 0x94d049bb133111ebUL;
    return z ^ z >> 31;
}
static inline uint64_t below(uint64_t n) { return next() % n; }
/* What byte number at of the file or stream called key must be. */
static inline uint8_t pattern(uint64_t key, uint64_t at) { return (uint8_t)((key >> (at & 3) * 8) + at * 31 + (at >> 9) * 7); }

static inline uint64_t number(const char **s) {
    uint64_t v = 0;
    while (**s == ' ') ++*s;
    while (**s >= '0' && **s <= '9') v = v * 10 + (uint64_t)(*(*s)++ - '0');
    return v;
}
static inline bool command(const char **s, const char *word) {
    const char *p = *s;
    while (*word && *p == *word) { p++; word++; }
    if (*word || (*p && *p != ' ')) return false;
    *s = p;
    return true;
}
static inline char *add_text(char *to, const char *s) { while (*s) *to++ = *s++; *to = 0; return to; }
static inline char *add_number(char *to, uint64_t v) {
    char digits[20];
    int n = 0;
    do digits[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) *to++ = digits[--n];
    *to = 0;
    return to;
}
static inline void say(const char *what, uint64_t a, uint64_t b, uint64_t c) {     /* one write, so lines never mix */
    char line[96];
    add_text(add_number(add_text(add_number(add_text(add_number(add_text(line, what), a), " "), b), " "), c), "\n");
    print(line);
}
static inline bool scarce(int64_t rc) { return rc == E_NOMEM || rc == E_AGAIN || rc == E_LIMIT || rc == E_NOSPC; }
#endif
