/* Two kinds of pattern. Both take time proportional to text times pattern, whatever the pattern is. */
#ifndef OPENOS_TOOL_MATCH_H
#define OPENOS_TOOL_MATCH_H
#include "tool_str.h"

/* File names: * stands for any text, ? for one character. The whole name must match. */
static inline bool tool_match_name(const char *pattern, const char *name) {
    const char *star = NULL, *from = name;
    while (*name) {
        if (*pattern == '*') { star = ++pattern; from = name; }
        else if (*pattern == '?' || *pattern == *name) { pattern++; name++; }
        else if (star) { pattern = star; name = ++from; }
        else return false;
    }
    while (*pattern == '*') pattern++;
    return !*pattern;
}

/* Text: . any character, [abc] [a-z] [^a-z] one of a set, x* any number of x, ^ and $ the start
 * and the end of the line, \ takes the next character as it is. */
#define TOOL_PATTERN_MAX 128                /* parts in a pattern */
struct tool_pattern {
    int count;
    bool start, end, fold;                  /* ^, $, ignore upper and lower case */
    struct tool_part { bool repeat; uint64_t set[4]; } part[TOOL_PATTERN_MAX];
};
static inline void tool_set_add(struct tool_part *p, uint8_t c) { p->set[c / 64] |= 1UL << c % 64; }
/* False if the pattern has a mistake or is too long. "plain" gives no character a special meaning. */
static inline bool tool_pattern_init(struct tool_pattern *p, const char *s, bool plain, bool fold) {
    p->count = 0;
    p->start = p->end = false;
    p->fold = fold;
    if (!plain && *s == '^') { p->start = true; s++; }
    while (*s) {
        if (!plain && *s == '$' && !s[1]) { p->end = true; break; }
        if (p->count == TOOL_PATTERN_MAX) return false;
        struct tool_part *t = &p->part[p->count++];
        *t = (struct tool_part){0};
        uint8_t c = (uint8_t)*s++;
        bool not = false;
        if (!plain && c == '.') for (int i = 0; i < 4; i++) t->set[i] = ~0UL;
        else if (!plain && c == '[') {
            not = *s == '^';
            s += not;
            for (bool first = true; first || *s != ']'; first = false) {
                if (*s == '\\' && s[1]) s++;
                if (!*s) return false;
                uint8_t low = (uint8_t)*s++, high = low;
                if (*s == '-' && s[1] && s[1] != ']') {
                    s++;
                    if (*s == '\\' && s[1]) s++;
                    high = (uint8_t)*s++;
                }
                if (high < low) return false;
                for (unsigned i = low; i <= high; i++) tool_set_add(t, (uint8_t)i);
            }
            s++;
        } else {
            if (!plain && c == '*') return false;       /* nothing to repeat */
            if (!plain && c == '\\') { if (!*s) return false; c = (uint8_t)*s++; }
            tool_set_add(t, c);
        }
        if (fold) for (unsigned i = 'a'; i <= 'z'; i++) {
            if ((t->set[i / 64] >> i % 64 & 1) || (t->set[(i - 32) / 64] >> (i - 32) % 64 & 1)) { tool_set_add(t, (uint8_t)i); tool_set_add(t, (uint8_t)(i - 32)); }
        }
        for (int i = 0; not && i < 4; i++) t->set[i] = ~t->set[i];
        if (!plain && *s == '*') { t->repeat = true; while (*s == '*') s++; }
    }
    return true;
}
/* Does the pattern occur in the n bytes? Follows every possible position in the pattern at once. */
static inline bool tool_pattern_in(const struct tool_pattern *p, const char *text, size_t n) {
    bool now[TOOL_PATTERN_MAX + 1] = {0}, next[TOOL_PATTERN_MAX + 1];
    int count = p->count;
    for (size_t i = 0;; i++) {
        if (!i || !p->start) now[0] = true;
        for (int k = 0; k < count; k++) if (now[k] && p->part[k].repeat) now[k + 1] = true;     /* none at all */
        if (now[count] && (!p->end || i == n)) return true;
        if (i == n) return false;
        uint8_t c = (uint8_t)text[i];
        for (int k = 0; k <= count; k++) next[k] = false;
        for (int k = 0; k < count; k++)
            if (now[k] && (p->part[k].set[c / 64] >> c % 64 & 1)) next[p->part[k].repeat ? k : k + 1] = true;
        for (int k = 0; k <= count; k++) now[k] = next[k];
    }
}
#endif
