/* A calculator for 64-bit whole numbers. Without an argument it reads one sum per line.
 * From weakest to strongest: |  ^  &  << >>  + -  * / %  ** (from the right)  - + ~  ( )
 * -2 ** 2 is -4, as in mathematics. A result that does not fit is an error, never a wrong number. */
#include "../lib/tool.h"
#define DEEPEST 40
static const char *at, *problem;
static int depth;

static int64_t expression(int level);
static int64_t bad(const char *why) { if (!problem) problem = why; return 0; }
static void skip(void) { while (tool_blank(*at)) at++; }

static int64_t number(void) {
    uint64_t v = 0;
    unsigned base = 10;
    if (at[0] == '0' && (at[1] == 'x' || at[1] == 'b')) { base = at[1] == 'x' ? 16 : 2; at += 2; }
    const char *start = at;
    for (;; at++) {
        char c = tool_lower(*at);
        unsigned d = tool_digit(c) ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a') + 10 : 99;
        if (d >= base) break;
        if (__builtin_mul_overflow(v, base, &v) || __builtin_add_overflow(v, d, &v) || v > (uint64_t)INT64_MAX + 1) return bad("number too large");
    }
    if (at == start) return bad("a number is missing");
    if (v == (uint64_t)INT64_MAX + 1) return bad("number too large");
    return (int64_t)v;
}
static int64_t power(int64_t base, int64_t n) {
    int64_t v = 1;
    if (n < 0) return bad("negative power");
    if (base == 0 || base == 1) return n ? base : 1;
    if (base == -1) return n % 2 ? -1 : 1;
    while (n--) if (__builtin_mul_overflow(v, base, &v)) return bad("the result is too large");     /* at most 64 rounds */
    return v;
}
static int64_t signs(void) {                /* - + ~ and what they stand before */
    skip();
    char c = *at;
    if (++depth > DEEPEST) { depth--; return bad("too many brackets or signs"); }
    int64_t v;
    if (c == '-' || c == '+' || c == '~') {
        at++;
        skip();
        /* The smallest number has no positive counterpart, so it needs its own case. */
        if (c == '-' && tool_starts(at, "9223372036854775808") && !tool_digit(at[19])) {
            at += 19;
            skip();
            v = at[0] == '*' && at[1] == '*' ? bad("the result is too large") : INT64_MIN;
        } else {
            v = signs();
            if (c == '-' && __builtin_sub_overflow((int64_t)0, v, &v)) v = bad("the result is too large");
            if (c == '~') v = ~v;
        }
    } else {
        if (c == '(') {
            at++;
            v = expression(0);
            skip();
            if (*at == ')') at++; else v = bad("a ) is missing");
        } else v = tool_digit(c) ? number() : bad(c ? "a number is missing" : "it ends too early");
        skip();
        if (!problem && at[0] == '*' && at[1] == '*') { at += 2; v = power(v, signs()); }
    }
    depth--;
    return v;
}
static int64_t apply(char op, int64_t a, int64_t b) {
    int64_t v = 0;
    bool over = false;
    switch (op) {
    case '|': return a | b;
    case '^': return a ^ b;
    case '&': return a & b;
    case '+': over = __builtin_add_overflow(a, b, &v); break;
    case '-': over = __builtin_sub_overflow(a, b, &v); break;
    case '*': over = __builtin_mul_overflow(a, b, &v); break;
    case '<': case '>':
        if (b < 0 || b > 63) return bad("a shift must be from 0 to 63");
        if (op == '>') return a >> b;
        v = (int64_t)((uint64_t)a << b);
        over = v >> b != a;
        break;
    default:
        if (!b) return bad("division by zero");
        if (a == INT64_MIN && b == -1) { over = op == '/'; break; }
        return op == '/' ? a / b : a % b;
    }
    return over ? bad("the result is too large") : v;
}
static int64_t expression(int level) {
    static const char *const ops[] = {"|", "^", "&", "<>", "+-", "*/%"};
    if (level == 6) return signs();
    int64_t v = expression(level + 1);
    for (;;) {
        skip();
        char op = *at;
        if (problem || !op || !tool_find(ops[level], op)) return v;
        if ((op == '<' || op == '>') && *++at != op) return bad("use << or >>");
        at++;
        int64_t right = expression(level + 1);
        if (!problem) v = apply(op, v, right);
    }
}
static bool answer(const char *text) {
    at = text;
    problem = NULL;
    depth = 0;
    int64_t v = expression(0);
    skip();
    if (!problem && *at) bad("cannot read this");
    if (problem) tool_printf("calc: %s, at character %lu\n", problem, (uint64_t)(at - text) + 1);
    else tool_printf("%ld\n", v);
    return !problem;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static struct tool_reader in;
    char line[512];
    bool ok = true;
    if (*arg) {
        tool_copy(line, sizeof line, arg);
        tool_unquote(line);
        return tool_done(!answer(line));
    }
    tool_reader_init(&in, 0);
    while (tool_ask(&in, line, sizeof line)) {
        if (tool_len(line) == sizeof line - 1) { tool_printf("calc: the line is too long\n"); ok = false; }
        else if (*line) ok = answer(line) && ok;
    }
    if (in.error) { tool_complain("calc", "input", in.error); ok = false; }
    return tool_done(!ok);
}
