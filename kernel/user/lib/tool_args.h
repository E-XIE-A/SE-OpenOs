/* A program gets one text as its argument. These functions split it into words and build it.
 * Words are separated by blanks. 'text' keeps everything as it is; in "text" and outside quotes
 * a backslash keeps the next character (inside "" only " and \ need it). */
#ifndef OPENOS_TOOL_ARGS_H
#define OPENOS_TOOL_ARGS_H
#include "tool_str.h"

/* Moves *s past one character, quotes included. *quoted says whether it stood inside quotes or after
 * a backslash. Returns the character, 0 for a quote sign itself, or -1 at the end.
 * *state is 0 at the start of a text, and nonzero at its end if a quote was never closed. */
static inline int tool_scan(const char **s, char *state, bool *quoted) {
    char c = **s;
    if (!c) return -1;
    ++*s;
    *quoted = *state != 0;
    if (*state) {
        if (c == *state) { *state = 0; return 0; }
        if (*state == '"' && c == '\\' && (**s == '"' || **s == '\\')) return (uint8_t)*(*s)++;
        return (uint8_t)c;
    }
    if (c == '\'' || c == '"') { *state = c; *quoted = true; return 0; }
    if (c == '\\' && **s) { *quoted = true; return (uint8_t)*(*s)++; }
    return (uint8_t)c;
}
/* The next word, without its quotes. 1 = a word, 0 = no more, E_INVAL = a quote is not closed,
 * E_LIMIT = longer than size. *s moves to its end. */
static inline int tool_next_word(const char **s, char *out, size_t size) {
    size_t n = 0;
    char state = 0;
    while (tool_blank(**s)) ++*s;
    if (!**s) return 0;
    while (**s && (state || !tool_blank(**s))) {
        bool quoted;
        int c = tool_scan(s, &state, &quoted);
        if (c <= 0) continue;
        if (n + 1 >= size) return E_LIMIT;
        out[n++] = (char)c;
    }
    out[n] = '\0';
    return state ? E_INVAL : 1;
}
struct tool_args {
    int count, at;                          /* at: the next word to use */
    const char *inside;                     /* the rest of an option word such as -rn */
    char *word[ARG_MAX / 2 + 1];
    char text[ARG_MAX + 1];
};
/* False if a quote is not closed; the argument is then taken as one word. */
static inline bool tool_split(struct tool_args *a, const char *arg) {
    const char *s = arg;
    size_t used = 0;
    int rc;
    a->count = a->at = 0;
    a->inside = "";
    /* A word needs at least as much room in the argument as here, so everything fits. */
    while ((rc = tool_next_word(&s, a->text + used, sizeof a->text - used)) == 1) {
        a->word[a->count++] = a->text + used;
        used += tool_len(a->text + used) + 1;
    }
    if (!rc) return true;
    a->count = 1;
    a->word[0] = a->text;
    tool_copy(a->text, sizeof a->text, arg);
    return false;
}
static inline const char *tool_next(struct tool_args *a) { return a->at < a->count ? a->word[a->at++] : NULL; }
/* The next option letter, or 0 when the options end: at a word without '-', at "-", or after "--". */
static inline char tool_option(struct tool_args *a) {
    if (!*a->inside) {
        const char *w = a->at < a->count ? a->word[a->at] : "";
        if (w[0] != '-' || !w[1]) return 0;
        a->at++;
        if (w[1] == '-' && !w[2]) return 0;
        a->inside = w + 1;
    }
    return *a->inside++;
}
/* The number that belongs to an option: -n5 or -n 5. */
static inline bool tool_option_number(struct tool_args *a, uint64_t max, uint64_t *out) {
    const char *text = *a->inside ? a->inside : tool_next(a);
    a->inside = "";
    return text && tool_number(text, max, out);
}
/* Adds a word to a text so that tool_split gives it back unchanged. False if it does not fit. */
static inline bool tool_quote(char *out, size_t size, const char *word) {
    bool plain = *word;
    for (const char *p = word; *p; p++)
        if (!(tool_digit(*p) || (tool_lower(*p) >= 'a' && tool_lower(*p) <= 'z') || tool_find("/._-+,:=@%", *p))) plain = false;
    if (plain) return tool_append(out, size, word);
    bool ok = tool_append(out, size, "\"");
    for (; ok && *word; word++) {
        char part[3] = { '\\', *word, '\0' };
        ok = tool_append(out, size, *word == '"' || *word == '\\' ? part : part + 1);
    }
    return ok && tool_append(out, size, "\"");
}
/* Removes the quotes from a text but keeps its blanks, for programs such as echo. */
static inline void tool_unquote(char *text) {
    const char *s = text;
    char state = 0;
    bool quoted;
    while (tool_scan(&s, &state, &quoted) >= 0) { }
    if (state) return;                      /* not closed: leave it alone */
    char *to = text;
    s = text;
    for (int c; (c = tool_scan(&s, &state, &quoted)) >= 0;) if (c) *to++ = (char)c;
    *to = '\0';
}
#endif
