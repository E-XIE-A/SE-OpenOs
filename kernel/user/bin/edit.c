/* A line editor for text files. Type h for its commands. The file is only changed by w, in one
 * step: a full disk or a power cut leaves the old one. */
#include "../lib/tool.h"
struct row { char *at; size_t n; };
static struct row *rows;
static size_t count, room;
static bool changed;
static char file[PATH_MAX];
static struct tool_reader in;
static struct tool_text typed;

static bool insert(size_t where, const char *text, size_t n) {      /* as line number where + 1 */
    for (size_t i = 0; i < n; i++) if (!text[i]) { tool_printf("Only text, please.\n"); return false; }
    char *copy = tool_alloc(n);
    if (!copy || !tool_reserve((void **)&rows, &room, (count + 1) * sizeof *rows)) {
        tool_free(copy);
        tool_printf("There is no memory for more text.\n");
        return false;
    }
    tool_move(copy, text, n);
    tool_move(rows + where + 1, rows + where, (count - where) * sizeof *rows);
    rows[where] = (struct row){ copy, n };
    count++;
    changed = true;
    return true;
}
static void drop(size_t from, size_t to) {      /* lines from + 1 to to */
    for (size_t i = from; i < to; i++) tool_free(rows[i].at);
    tool_move(rows + from, rows + to, (count - to) * sizeof *rows);
    count -= to - from;
    changed = true;
}
static int64_t load(void) {
    static struct tool_reader r;
    struct tool_text line = {0};
    int64_t h = sys_open(file, OPEN_READ), rc;
    if (h < 0) return h;
    tool_reader_init(&r, h);
    bool open_end = false;
    while ((rc = tool_line(&r, &line)) == 1 && insert(count, line.at, line.n)) open_end = !line.ended;
    sys_close(h);
    tool_text_free(&line);
    if (open_end) tool_printf("The last line has no line end; saving adds one.\n");
    changed = false;
    return rc;
}
static void save(void) {
    static struct tool_writer w;
    char temp[PATH_MAX];
    uint64_t bytes = 0;
    int64_t rc = E_LIMIT;
    if (tool_path_temp(temp, file) && (rc = w.handle = sys_open(temp, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE)) >= 0) {
        w.error = 0;
        w.used = 0;
        for (size_t i = 0; i < count; i++) {
            tool_put(&w, rows[i].at, rows[i].n);
            tool_put(&w, "\n", 1);
            bytes += rows[i].n + 1;
        }
        tool_flush(&w);
        sys_close(w.handle);
        rc = w.error ? w.error : sys_rename(temp, file);
        if (rc) sys_remove(temp);
    }
    if (rc) { tool_complain("edit", file, rc); tool_printf("NOT saved.\n"); return; }
    changed = false;
    tool_printf("Saved %lu lines, %lu bytes.\n", count, bytes);
}
static void show(size_t from, size_t to) {
    for (size_t i = from; i < to && !tool_out.error; i++) {
        tool_printf("%5lu  ", i + 1);
        tool_put(&tool_out, rows[i].at, rows[i].n);
        tool_put(&tool_out, "\n", 1);
    }
}
static void add(size_t where) {
    tool_printf("Type lines; a line with only a dot ends this.\n");
    for (;;) {
        tool_flush(&tool_out);
        if (tool_line(&in, &typed) != 1 || (typed.n == 1 && typed.at[0] == '.')) return;
        if (!insert(where, typed.at, typed.n)) return;
        where++;
    }
}
static bool at(const struct row *r, size_t i, const char *text, size_t len) {
    return len && r->n - i >= len && !tool_compare_bytes(r->at + i, text, len);
}
static size_t find(const char *text, size_t from) {     /* a line with that text, or count */
    size_t len = tool_len(text);
    for (; from < count; from++) for (size_t i = 0; i < rows[from].n; i++) if (at(&rows[from], i, text, len)) return from;
    return count;
}
static bool replace(size_t row, const char *old, const char *new) {     /* every time it occurs in the line */
    struct tool_text t = {0};
    size_t len = tool_len(old), hits = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < rows[row].n;) {
        bool hit = at(&rows[row], i, old, len);
        ok = hit ? tool_text_add(&t, new, tool_len(new)) : tool_text_add(&t, rows[row].at + i, 1);
        i += hit ? len : 1;
        hits += hit;
    }
    ok = ok && hits && insert(row, t.at ? t.at : "", t.n);
    if (ok) drop(row + 1, row + 2);
    tool_text_free(&t);
    return ok;
}
static void help(void) {
    tool_printf("p [A [B]]       show lines A to B (all)      a [N]       add lines after N (at the end)\n"
                "d A [B]         delete lines                 r N TEXT    replace line N\n"
                "s N OLD NEW     replace OLD by NEW in line N; use quotes for blanks\n"
                "f TEXT          find lines                   w           save\n"
                "q               quit                         q!          quit without saving\n");
}
/* False when the editor should end. */
static bool command(void) {
    char word[4][256];
    const char *s, *rest[4];
    int words = 0, rc = 0;
    if (!tool_text_add(&typed, "", 1)) { tool_printf("There is no memory.\n"); return true; }
    s = typed.at;
    for (; words < 4; words++) {
        while (tool_blank(*s)) s++;
        rest[words] = s;
        if ((rc = tool_next_word(&s, word[words], sizeof word[0])) != 1) break;
    }
    if (!words && !rc) return true;
    char c = words ? word[0][0] : '?', more = words ? word[0][1] : 0;
    uint64_t a = 0, b = 0;
    bool na = words > 1 && tool_number(word[1], UINT64_MAX, &a), nb = words > 2 && tool_number(word[2], UINT64_MAX, &b);
    if (c == 'q' && (!more || same(word[0], "q!"))) {
        if (!changed || more) return false;
        tool_printf("There are changes that are not saved. w saves them, q! drops them.\n");
        return true;
    }
    if (more) c = '?';
    switch (c) {
    case 'h': help(); return true;
    case 'w': if (words == 1) { save(); return true; } break;
    case 'f':
        if (words < 2) break;
        for (size_t i = 0, any = 0;; i++) {
            if ((i = find(rest[1], i)) >= count) { if (!any) tool_printf("Not found.\n"); return true; }
            show(i, i + 1);
            any = 1;
        }
    case 'p':
        if (words == 1) { show(0, count); return true; }
        if (!na || words > 3 || (words == 3 && !nb)) break;
        if (words == 2) b = a;
        if (!a || a > count || b < a) goto range;
        show(a - 1, b < count ? b : count);
        return true;
    case 'a':
        if (words > 2 || (words == 2 && !na)) break;
        if (words == 1) a = count;
        if (a > count) goto range;
        add(a);
        return true;
    case 'd':
        if (!na || words > 3 || (words == 3 && !nb)) break;
        if (words == 2) b = a;
        if (!a || b > count || b < a) goto range;
        drop(a - 1, b);
        return true;
    case 'r': {
        if (!na) break;
        if (!a || a > count) goto range;
        const char *text = rest[1];         /* exactly as typed, after one blank */
        while (tool_digit(*text)) text++;
        if (*text) text++;
        if (insert(a - 1, text, tool_len(text))) drop(a, a + 1);
        return true;
    }
    case 's':
        if (!na || words != 4 || rc != 1) break;
        while (tool_blank(*s)) s++;
        if (*s) break;                      /* more words: probably a missing quote */
        if (!a || a > count) goto range;
        if (!replace(a - 1, word[2], word[3])) tool_printf("Not found.\n"); else show(a - 1, a);
        return true;
    default: break;
    }
    tool_printf("That is not a command. Type h for help.\n");
    return true;
range:
    tool_printf("There is no such line; the text has %lu.\n", count);
    return true;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    int status = 0;
    if (!tool_split(&a, arg) || a.count != 1 || !tool_copy(file, sizeof file, a.word[0])) return tool_usage("edit FILE");
    int64_t rc = load();
    if (rc == E_NOENT) tool_printf("New file.\n");
    else if (rc) { if (rc < 0) tool_complain("edit", file, rc); status = 1; }
    if (!status) {
        tool_printf("%s: %lu lines. h for help.\n", file, count);
        tool_reader_init(&in, 0);
        for (bool on = true; on;) {
            tool_printf("* ");
            tool_flush(&tool_out);
            rc = tool_line(&in, &typed);
            if (rc != 1) {
                tool_printf("\n");
                if (rc < 0) { tool_complain("edit", "input", rc); status = 1; }
                if (changed) { tool_printf("The changes were NOT saved.\n"); status = 1; }
                break;
            }
            on = command();
        }
    }
    for (size_t i = 0; i < count; i++) tool_free(rows[i].at);
    tool_free(rows);
    tool_text_free(&typed);
    return tool_done(status);
}
