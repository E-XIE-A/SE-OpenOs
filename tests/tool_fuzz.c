/* Random tests for kernel/user/lib on Linux, compared with the C library where it does the same.
 * Built and run by tests/test_tools.py: tool_fuzz SEED ROUNDS. The real heap is used. */
#include <fnmatch.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lib/tool.h"

#define CHECK(ok, ...) do { if (!(ok)) { fprintf(stderr, "FAILED line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); abort(); } } while (0)
static uint64_t seed;
static uint64_t next(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static unsigned below(unsigned n) { return (unsigned)((next() >> 20) % n); }
/* A text in a block of its exact size, so that reading past its end is noticed. */
static char *random_text(const char *alphabet, unsigned most) {
    unsigned n = below(most + 1), m = (unsigned)strlen(alphabet);
    char *s = malloc(n + 1);
    for (unsigned i = 0; i < n; i++) s[i] = alphabet[below(m)];
    s[n] = '\0';
    return s;
}

#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic ignored "-Wformat-security"
#pragma GCC diagnostic ignored "-Wsuggest-attribute=format"
static size_t ours(char *b, size_t n, const char *f, ...) { va_list a; va_start(a, f); size_t r = tool_vformat(b, n, f, a); va_end(a); return r; }
static void format(void) {
    static const uint64_t special[] = {0, 1, 9, 10, 127, 128, 255, 256, 32768, 65535, INT32_MAX, 1ul << 31, UINT32_MAX, INT64_MAX, 1ul << 63, UINT64_MAX};
    static const char *const sizes[] = {"", "h", "hh", "l", "ll", "z"};
    static const char kinds[] = "diuxXocsp";
    char f[64] = "<%", a[200], b[200];
    char kind = kinds[below(9)];
    bool text = kind == 's' || kind == 'c' || kind == 'p';
    if (below(3) == 0) strcat(f, "-");
    else if (!text && below(3) == 0) strcat(f, "0");
    if ((kind == 'd' || kind == 'i') && below(3) == 0) strcat(f, "+");
    if (below(2)) sprintf(f + strlen(f), "%u", 1 + below(30));
    if (kind != 'c' && kind != 'p' && below(3) == 0) sprintf(f + strlen(f), ".%u", below(30));
    const char *size = text ? "" : sizes[below(6)];
    sprintf(f + strlen(f), "%s%c|%%%%>", size, kind);
    uint64_t v = below(3) ? next() >> below(64) : special[below(16)];
    size_t room = below(4) ? sizeof a : below(20);
    memset(a, 1, sizeof a);
    memset(b, 1, sizeof b);
    size_t x, y;
    char *s = random_text("abc", 20);
    if (kind == 's') { x = ours(a, room, f, s); y = (size_t)snprintf(b, room, f, s); }
    else if (kind == 'c') { x = ours(a, room, f, 'a' + (int)(v % 26)); y = (size_t)snprintf(b, room, f, 'a' + (int)(v % 26)); }
    else if (kind == 'p') { v |= 1; x = ours(a, room, f, (void *)v); y = (size_t)snprintf(b, room, f, (void *)v); }
    else if (*size && *size != 'h') { x = ours(a, room, f, v); y = (size_t)snprintf(b, room, f, v); }
    else { x = ours(a, room, f, (unsigned)v); y = (size_t)snprintf(b, room, f, (unsigned)v); }
    CHECK(x == y && !memcmp(a, b, sizeof a), "format %s of %lx: '%s' instead of '%s'", f, v, room ? a : "", room ? b : "");
    free(s);
}
static void names(void) {
    char *p = random_text("ab*?", 9), *s = random_text("aab", 12);
    CHECK(tool_match_name(p, s) == !fnmatch(p, s, FNM_NOESCAPE), "name %s with %s", s, p);
    free(p);
    free(s);
}
static void patterns(void) {
    static const char *const parts[] = {"a", "b", "c", ".", "[ab]", "[^a]", "[a-b]", "[]a]", "[^]c]", "\\.", "\\*", "ab", "[a-]", "$a", "a^"};
    char p[128] = "";
    if (below(4) == 0) strcat(p, "^");
    for (unsigned n = 1 + below(5); n; n--) { strcat(p, parts[below(15)]); if (below(3) == 0 && !tool_ends(p, "$")) strcat(p, "*"); }
    if (below(4) == 0) strcat(p, "$");
    char *s = random_text("aabbc.*]-$^A", 12);
    static struct tool_pattern t;
    regex_t r;
    bool fold = below(4) == 0;
    CHECK(!regcomp(&r, p, REG_NOSUB | (fold ? REG_ICASE : 0)), "the C library does not take %s", p);
    CHECK(tool_pattern_init(&t, p, false, fold), "pattern %s refused", p);
    CHECK(tool_pattern_in(&t, s, strlen(s)) == !regexec(&r, s, 0, NULL, 0), "'%s' with '%s' fold %d", s, p, fold);
    regfree(&r);
    free(s);
    char *any = random_text("ab*[]^$\\-.\xff", 20), *part = random_text("ab", 4), *whole = random_text("ab", 12);
    if (tool_pattern_init(&t, any, false, false)) tool_pattern_in(&t, whole, strlen(whole));    /* no harm */
    CHECK(tool_pattern_init(&t, part, true, false) && tool_pattern_in(&t, whole, strlen(whole)) == (strstr(whole, part) != NULL), "plain %s in %s", part, whole);
    free(any);
    free(part);
    free(whole);
}
static void words(void) {
    char *word[5], text[ARG_MAX] = "";
    unsigned n = below(6);
    struct tool_args a;
    for (unsigned i = 0; i < n; i++) {
        word[i] = random_text("ab \"'\\$|<>&;#\t/", 12);
        CHECK(tool_append(text, sizeof text, i ? " " : "") && tool_quote(text, sizeof text, word[i]), "no room");
    }
    CHECK(tool_split(&a, text) && a.count == (int)n, "%s: %d words instead of %u", text, a.count, n);
    for (unsigned i = 0; i < n; i++) { CHECK(!strcmp(a.word[i], word[i]), "%s: word %u is %s", text, i, a.word[i]); free(word[i]); }
    /* Anything at all: no harm, and nothing is longer than before. */
    char *any = random_text("ab \"'\\\t", ARG_MAX - 1);
    tool_split(&a, any);
    size_t before = strlen(any);
    tool_unquote(any);
    CHECK(strlen(any) <= before && a.count <= ARG_MAX / 2, "split");
    free(any);
    struct tool_args o;
    char *options = random_text("-ab 1", 12);
    uint64_t v;
    tool_split(&o, options);
    for (int i = 0; (i = tool_option(&o));) if (i == 'a') tool_option_number(&o, 99, &v);
    CHECK(o.at <= o.count, "options %s", options);
    free(options);
}
static void paths(void) {
    char *from = random_text("ab/.", 200), *path = random_text("ab/.", 200), out[PATH_MAX], again[PATH_MAX], temp[PATH_MAX];
    if (tool_path_join(out, from, path)) {
        CHECK(out[0] == '/' && !strstr(out, "//") && !strstr(out, "/./") && !strstr(out, "/../") && !tool_ends(out, "/.") && !tool_ends(out, "/..")
              && (!out[1] || !tool_ends(out, "/")), "%s + %s = %s", from, path, out);
        CHECK(tool_path_join(again, "/x", out) && !strcmp(out, again), "%s is not final", out);
        CHECK(!strcmp(tool_path_base(out), strrchr(out, '/') + 1), "base of %s", out);
        if (tool_path_temp(temp, out)) CHECK(tool_path_base(temp) - temp == tool_path_base(out) - out && !memcmp(temp, out, (size_t)(tool_path_base(out) - out)), "temp %s", temp);
    } else CHECK(strlen(from) + strlen(path) + 2 >= PATH_MAX, "%s + %s refused", from, path);
    free(from);
    free(path);
}
static int order(const void *a, const void *b, void *context) {
    ++*(size_t *)context;
    int x = *(const int *)a / 1000, y = *(const int *)b / 1000;
    return x < y ? -1 : x > y;
}
static void sorting(void) {
    size_t n = below(200), count = 0;
    int *v = malloc((n + 1) * sizeof *v);
    const void **p = malloc((n + 1) * sizeof *p), **spare = malloc((n + 1) * sizeof *p);
    for (size_t i = 0; i < n; i++) { v[i] = (int)(below(1 + below(50)) * 1000 + i); p[i] = &v[i]; }
    tool_sort(p, spare, n, order, &count);
    for (size_t i = 1; i < n; i++) CHECK(*(const int *)p[i - 1] < *(const int *)p[i], "sort");     /* so equal ones keep their order */
    CHECK(count <= n * 8, "sort: %lu comparisons for %lu", count, n);
    free(v);
    free(p);
    free(spare);
}
static void numbers(void) {
    char *s = random_text("0123456789", 22);
    uint64_t v = 5;
    char *end;
    errno = 0;
    unsigned long want = strtoul(s, &end, 10);
    CHECK(tool_number(s, UINT64_MAX, &v) == (*s && !errno) && (errno || !*s ? v == 5 : v == want), "number %s", s);
    if (*s && !errno && want) CHECK(!tool_number(s, want - 1, &v), "limit %s", s);
    free(s);
}
static void heap(void) {
    static struct { uint8_t *p; size_t n; uint8_t v; } b[40];
    unsigned k = below(40);
    size_t n = below(10) ? below(200) : below(200000);
    for (size_t i = 0; b[k].p && i < b[k].n; i++) CHECK(b[k].p[i] == b[k].v, "heap contents");
    if (b[k].p && below(3) == 0) {
        uint8_t *q = tool_resize(b[k].p, n);
        if (!q) return;
        for (size_t i = 0; i < n && i < b[k].n; i++) CHECK(q[i] == b[k].v, "resize");
        b[k].p = q;
    } else { tool_free(b[k].p); b[k].p = tool_alloc(n); }
    if (!b[k].p) { b[k].n = 0; return; }
    b[k].n = n;
    b[k].v = (uint8_t)next();
    memset(b[k].p, b[k].v, n);
    if (below(20) == 0) tool_heap_check();
    if (below(300) == 0) {
        for (int i = 0; i < 40; i++) { tool_free(b[i].p); b[i].p = NULL; }
        tool_heap_check();
        CHECK(!tool_heap.blocks && !tool_heap.bytes && tool_heap.pages <= TOOL_AREA_PAGES, "heap keeps %lu pages", tool_heap.pages);
    }
}
int program_main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    char *end;
    seed = strtoul(arg, &end, 10) * 0x9e3779b97f4a7c15u + 88172645463325252u;
    unsigned rounds = (unsigned)strtoul(end, NULL, 10);
    void (*const tests[])(void) = {format, format, names, patterns, words, paths, sorting, numbers, heap};
    for (unsigned i = 0; i < rounds; i++) for (size_t k = 0; k < sizeof tests / sizeof *tests; k++) tests[k]();
    for (int i = 0; i < 5000; i++) heap();
    static struct tool_pattern p;           /* a pattern that takes for ever in a simple program */
    static char line[100000];
    memset(line, 'a', sizeof line);
    CHECK(tool_pattern_init(&p, "a*a*a*a*a*a*a*a*a*a*a*b", false, false) && !tool_pattern_in(&p, line, sizeof line), "slow pattern");
    CHECK(!tool_match_name("*a*a*a*a*a*a*b", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), "slow name");
    char long_pattern[TOOL_PATTERN_MAX + 2];
    memset(long_pattern, 'a', sizeof long_pattern);
    long_pattern[TOOL_PATTERN_MAX + 1] = '\0';
    CHECK(!tool_pattern_init(&p, long_pattern, false, false) && tool_pattern_init(&p, long_pattern + 1, false, false), "pattern length");
    print("fuzz: passed\n");
    return 0;
}
