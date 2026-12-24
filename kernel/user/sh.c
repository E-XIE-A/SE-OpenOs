/* A small shell. PROGRAM [ARGUMENT] with | < > >> & ; && || # quotes, $? and $1 to $9.
 * "sh LINE" runs one line, "sh /FILE [WORD ...]" runs the lines of a file. The kernel knows nothing
 * about a current directory: the shell turns names into absolute paths before it starts a program.
 * Another shell is told with "sh -C DIR ...". */
#include "lib/tool.h"
#define MAX_STAGES 6
#define MAX_JOBS 16                         /* at least as many as the kernel lets us start */
#define LINE_MAX 512
#define TEXT_MAX 1024                       /* a line after $1 and the like are filled in */
#define HISTORY 32
#define SCRIPT_MAX (256u * 1024)
#define MAX_DEPTH 4                         /* files that run files with "source" */
#define SYNTAX 2
static int64_t jobs[MAX_JOBS];
static char cwd[PATH_MAX] = "/";
static int last_status, depth;
static bool leaving, stopped;               /* "exit" was typed; a program was killed or a line was wrong */
static struct tool_args params;             /* of the file that is running */
static char history[HISTORY][LINE_MAX];
static uint64_t lines_typed;

static void say(const char *who, const char *what) { print("sh: "); print(who); print(what); print("\n"); }
static int syntax(const char *what) { say("syntax", what); stopped = true; return SYNTAX; }
static void show(const char *name, int64_t status) {
    if (status == STATUS_FAULT) say(name, ": stopped by a fault");
    else if (status == STATUS_KILLED) say(name, ": killed");
    else if (status) { print("sh: "); print(name); print(": status "); print_number((uint64_t)status); print("\n"); }
}
static void show_file_error(const char *path, int64_t rc) {
    print("sh: "); print(path); print(": "); print(tool_error(rc)); print("\n");
}
static void show_error(const char *name, int64_t rc) {
    if (rc == E_NOENT) say(name, ": no such program");
    else if (rc == E_AGAIN) say(name, ": too many programs running");
    else if (rc == E_INVAL) say(name, ": name or argument too long");
    else if (rc == E_PERM || rc == E_NOSIG || rc == E_BADSIG) show_file_error(name, rc);
    else if (rc == E_BADELF) say(name, ": not a program or a script (a script starts with #! or ends in .sh)");
    else {
        print("sh: "); print(name); print(": cannot start (error -"); print_number((uint64_t)-rc); print(")\n");
    }
}
static void collect(void) {                 /* background jobs that have ended */
    for (int i = 0; i < MAX_JOBS; i++) {
        int64_t status = jobs[i] ? sys_wait_now(jobs[i]) : E_AGAIN;
        if (status == E_AGAIN) continue;
        print("[pid "); print_number((uint64_t)jobs[i]); print("] ended\n");
        show("background program", status);
        jobs[i] = 0;
    }
}
static void remember(int64_t pid) {
    for (int i = 0; i < MAX_JOBS; i++) if (!jobs[i]) { jobs[i] = pid; return; }
}

/* ---- arguments that are paths ---- */
static const struct rule {
    const char *name;
    int first, last;                        /* which words, without options, are paths */
    bool here;                              /* without one, it means the current directory */
    char value;                             /* an option that is followed by a word of its own */
} rules[] = {
    {"ls", 0, 999, true, 0}, {"find", 0, 0, true, 0}, {"grep", 1, 999, false, 0}, {"head", 0, 999, false, 'n'},
    {"tail", 0, 999, false, 'n'}, {"hexdump", 0, 999, false, 'n'}, {"cat", 0, 999, false, 0}, {"wc", 0, 999, false, 0},
    {"cp", 0, 999, false, 0}, {"mv", 0, 999, false, 0}, {"rm", 0, 999, false, 0}, {"mkdir", 0, 999, false, 0},
    {"sort", 0, 999, false, 0}, {"uniq", 0, 999, false, 0}, {"edit", 0, 999, false, 0}, {"echo", 1, 0, false, 0},
};
static bool is_file(const char *name) {
    char path[PATH_MAX];
    struct file_stat s;
    return (tool_find(name, '/') || tool_ends(name, ".sh")) && tool_path_join(path, cwd, name) && !sys_stat(path, &s) && s.type == FILE_REGULAR;
}
/* Copies the argument text, with relative paths made absolute. Everything else stays as it was typed. */
static int64_t fill_paths(const char *program, const char *text, char out[ARG_MAX]) {
    const struct rule *r = NULL;
    const char *base = tool_path_base(program), *s = text;
    char word[TEXT_MAX], path[PATH_MAX];
    int index = 0;
    bool options = true, value = false;
    size_t n = 0;
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) if (same(rules[i].name, base)) r = &rules[i];
    for (;;) {
        const char *blank = s;
        while (tool_blank(*s)) s++;
        const char *start = s;
        int rc = tool_next_word(&s, word, sizeof word);
        if (rc < 0) return rc;
        if (!rc) break;
        bool is_path;
        if (r && value) { is_path = false; value = false; }
        else if (r && options && word[0] == '-' && word[1]) {
            is_path = false;
            if (same(word, "--")) options = false;
            else value = r->value && word[tool_len(word) - 1] == r->value;
        }
        else if (r) { is_path = index >= r->first && index <= r->last; options = false; index++; }
        else if (same(base, "sh")) is_path = !index++ && is_file(word);     /* a script, not a line */
        else is_path = tool_starts(word, "./") || tool_starts(word, "../");
        size_t gap = (size_t)(start - blank), len = (size_t)(s - start);
        if (gap + len >= ARG_MAX - n) return E_LIMIT;
        tool_move(out + n, blank, gap);
        n += gap;
        out[n] = '\0';
        if (is_path && word[0]) {
            if (!tool_path_join(path, cwd, word) || !tool_quote(out, ARG_MAX, path)) return E_LIMIT;
            n = tool_len(out);
        } else { tool_move(out + n, start, len); n += len; }
        out[n] = '\0';
    }
    out[n] = '\0';
    if (r && r->here && !index && ((n && !tool_append(out, ARG_MAX, " ")) || !tool_quote(out, ARG_MAX, cwd))) return E_LIMIT;
    return 0;
}

/* ---- starting programs ---- */
static int64_t start_shell(const char *script, const char *arg, int64_t in, int64_t out) {
    char text[ARG_MAX] = "";
    bool ok = same(cwd, "/") || (tool_append(text, sizeof text, "-C ") && tool_quote(text, sizeof text, cwd) && tool_append(text, sizeof text, " "));
    if (*script) ok = ok && tool_quote(text, sizeof text, script) && (!*arg || tool_append(text, sizeof text, " "));
    return ok && tool_append(text, sizeof text, arg) ? sys_spawn_io("sh", text, in, out) : E_INVAL;
}
static int64_t start_program(const char *name, const char *arg, int64_t in, int64_t out) {
    char path[PATH_MAX];
    struct file_stat s;
    if (same(name, "sh")) return start_shell("", arg, in, out);
    if (!tool_find(name, '/')) {
        int64_t rc = tool_len(name) < NAME_MAX ? sys_spawn_io(name, arg, in, out) : E_NOENT;
        if (rc != E_NOENT) return rc;
        if (!tool_path_in(path, "/bin", name)) return E_INVAL;
        if (sys_stat(path, &s) && tool_addon_is_on(name) && !tool_addon_file(path, name, name)) return E_INVAL;
    } else if (!tool_path_join(path, cwd, name)) return E_INVAL;
    if (sys_stat(path, &s) || s.type != FILE_REGULAR) return E_NOENT;
    char head[4] = "";
    int64_t h = sys_open(path, OPEN_READ), n = h < 0 ? h : sys_read(h, head, sizeof head);
    if (h >= 0) sys_close(h);
    if (n < 0) return n;
    if (n == 4 && !tool_compare_bytes(head, "\177ELF", 4)) return sys_spawn_io(path, arg, in, out);
    if (!tool_starts(head, "#!") && !tool_ends(path, ".sh")) return E_BADELF;
    /* Names are looked up in these folders and the launcher lists them, but the kernel cannot check a
     * script. One that came with somebody else's disk must not start with all that a shell may do. */
    if (tool_starts(path, "/bin/") || tool_starts(path, TOOL_ADDONS "/")) return E_NOSIG;
    return start_shell(path, arg, in, out);
}

/* ---- commands of the shell itself ---- */
static void out_text(int64_t h, const char *s) { write_all(h, s, tool_len(s)); }
static int run_file(const char *path, const char *args);
static bool is_builtin(const char *name) {
    static const char *const names[] = {"help", "cd", "pwd", "exit", "kill", "history", "source", "."};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (same(name, names[i])) return true;
    return false;
}
static int builtin(const char *name, const char *arg, int64_t out) {
    uint64_t n;
    char path[PATH_MAX], word[LINE_MAX], buf[32];
    const char *s = arg;
    bool one = tool_next_word(&s, word, sizeof word) == 1;
    while (tool_blank(*s)) s++;
    if (same(name, "help")) {
        out_text(out, "PROGRAM [ARGUMENT] [| PROGRAM ...] [&]\n"
              "Programs: echo cat upper wc ps sleep log hello counter spin init sh, and those in /bin (ls /bin)\n"
              "Built in: help, cd, pwd, exit [STATUS], kill PID (programs started here), history, source FILE\n"
              "< FILE, > FILE, >> FILE; ONE ; TWO, ONE && TWO, ONE || TWO; 'text' and \"text\"; $? is the last status.\n"
              "!! repeats a line, !5 repeats line 5 of the history.\n"
              "Ctrl+C stops a program, Ctrl+D ends input, Ctrl+\\ returns to the kernel console.\n");
    } else if (same(name, "kill")) {
        if (!parse_number(arg, &n) || !n || sys_kill((int64_t)n)) { say("kill", ": not a program started here"); return 1; }
        sys_sleep(2);
    } else if (same(name, "pwd")) {
        out_text(out, cwd);
        out_text(out, "\n");
    } else if (same(name, "cd")) {
        if ((*arg && !one) || *s || !tool_path_join(path, cwd, one ? word : "/")) { say("cd", ": needs one directory"); return 1; }
        if (!tool_is_directory(path) && !same(path, "/")) { say(path, ": no such directory"); return 1; }
        tool_copy(cwd, sizeof cwd, path);
    } else if (same(name, "exit")) {
        n = (uint64_t)last_status;
        if (*arg && !tool_number(arg, 255, &n)) { say("exit", ": the status must be from 0 to 255"); return 1; }
        leaving = true;
        return (int)n;
    } else if (same(name, "history")) {
        for (uint64_t i = lines_typed > HISTORY ? lines_typed - HISTORY : 0; i < lines_typed; i++) {
            tool_format(buf, sizeof buf, "%4lu  ", i + 1);
            out_text(out, buf);
            out_text(out, history[i % HISTORY]);
            out_text(out, "\n");
        }
    } else {                                /* source FILE [WORD ...] */
        if (!one || !tool_path_join(path, cwd, word)) { say(name, ": needs a file"); return 1; }
        return run_file(path, s);
    }
    return 0;
}

/* ---- one pipeline ---- */
struct stage { char name[PATH_MAX], arg[ARG_MAX], in[PATH_MAX], out[PATH_MAX]; bool append; };

/* Takes "< FILE" and the like out of the n characters at s; the rest is the program and its argument. */
static int read_stage(const char *s, size_t n, struct stage *t) {
    char text[TEXT_MAX], rest[TEXT_MAX], word[TEXT_MAX];
    const char *p = text;
    size_t kept = 0, used = 0;              /* used: without the blanks at the end */
    char state = 0;
    bool quoted;
    tool_move(text, s, n);
    text[n] = '\0';
    t->in[0] = t->out[0] = '\0';
    while (*p) {
        const char *from = p;
        int c = tool_scan(&p, &state, &quoted);
        if (quoted || (c != '<' && c != '>')) {
            for (; from < p; from++) rest[kept++] = *from;
            if (quoted || !tool_blank((char)c)) used = kept;
            continue;
        }
        bool input = c == '<', append = !input && *p == '>';
        p += append;
        while (tool_blank(*p)) p++;
        from = p;
        while (*p) {                        /* the name ends at a blank or at the next < or > */
            const char *before = p;
            c = tool_scan(&p, &state, &quoted);
            if (!quoted && (tool_blank((char)c) || c == '<' || c == '>')) { p = before; break; }
        }
        n = (size_t)(p - from);
        tool_move(word, from, n);
        word[n] = '\0';
        char *to = input ? t->in : t->out;
        if (*to) return syntax(": two files for the same purpose");
        tool_unquote(word);
        if (!word[0]) return syntax(": a file name is missing");
        if (!tool_path_join(to, cwd, word)) return syntax(": a file name is too long");
        if (!input) t->append = append;
        rest[kept++] = ' ';
    }
    rest[used] = '\0';
    p = rest;
    int rc = tool_next_word(&p, t->name, sizeof t->name);
    if (rc == E_LIMIT) return syntax(": a program name is too long");
    if (rc != 1 || !t->name[0]) return syntax(": a program name is missing");
    while (tool_blank(*p)) p++;
    if (!is_builtin(t->name)) {
        if (!fill_paths(t->name, p, t->arg)) return 0;
    } else if (tool_copy(t->arg, sizeof t->arg, p)) return 0;
    show_error(t->name, E_INVAL);
    return 127;
}
static int64_t open_file(const char *path, uint64_t flags) {
    int64_t h = sys_open(path, flags);
    if (h < 0) show_file_error(path, h);
    return h;
}
static int64_t open_output(const struct stage *t) {
    return open_file(t->out, OPEN_WRITE | OPEN_CREATE | (t->append ? OPEN_APPEND : OPEN_TRUNCATE));
}
/* A file is saved when its last user closes it, mostly when a program ends, and nobody tells that
 * program if the disk fails then. After such an error the disk stays off, so we can still see it. */
static int saved(const char *out, int status) {
    struct file_stat s;
    if (!out[0] || sys_stat(out, &s) != E_IO) return status;
    show_file_error(out, E_IO);
    return status ? status : 1;
}
/* quiet: somebody will look at the status, so do not print it. */
static int run_pipeline(const char *text, bool background, bool quiet) {
    static struct stage stage[MAX_STAGES];
    int64_t pid[MAX_STAGES], in = -1, rc = 0;
    int count = 0, started = 0, status = 0;
    const char *from = text, *p = text;
    char state = 0;
    bool quoted;
    for (;;) {                              /* read everything before anything starts */
        const char *before = p;
        int c = tool_scan(&p, &state, &quoted);
        if (c != -1 && (quoted || c != '|')) continue;
        if (count == MAX_STAGES) return syntax(": too many stages");
        if ((status = read_stage(from, (size_t)(before - from), &stage[count]))) return status;
        count++;
        from = p;
        if (c == -1) break;
    }
    for (int i = 0; i < count; i++) for (int k = 0; k < count; k++)
        if (stage[i].in[0] && !stage[k].append && same(stage[i].in, stage[k].out)) return syntax(": > would empty the file before < reads it");
    if (is_builtin(stage[0].name) && count == 1 && !background) {
        char name[16], arg[ARG_MAX], file[PATH_MAX];    /* "source" comes back here and uses the stages again */
        int64_t out = stage[0].out[0] ? open_output(&stage[0]) : 1;
        if (out < 0) return 1;
        tool_copy(file, sizeof file, stage[0].out);
        tool_copy(name, sizeof name, stage[0].name);
        tool_copy(arg, sizeof arg, stage[0].arg);
        status = builtin(name, arg, out);
        if (out != 1) sys_close(out);
        return saved(file, status);
    }
    for (int i = 0; i < count; i++) if (is_builtin(stage[i].name)) return syntax(": a command of the shell cannot be in a pipeline or in the background");

    for (int i = 0; i < count && rc >= 0; i++) {
        int32_t ends[2] = {-1, -1};
        int64_t file_in = -1, file_out = -1;
        const struct stage *t = &stage[i];
        if (i < count - 1 && (rc = sys_pipe(ends))) { say(t->name, ": cannot make a pipe"); break; }
        if (t->in[0]) rc = file_in = open_file(t->in, OPEN_READ);
        if (rc >= 0 && t->out[0]) rc = file_out = open_output(t);
        if (rc >= 0) {
            rc = pid[i] = start_program(t->name, t->arg, file_in >= 0 ? file_in : in, file_out >= 0 ? file_out : ends[1]);
            if (rc < 0) show_error(t->name, rc);
        }
        if (file_in >= 0) sys_close(file_in);
        if (file_out >= 0) sys_close(file_out);
        if (in >= 0) sys_close(in);         /* the children have their own copies */
        if (ends[1] >= 0) sys_close(ends[1]);
        in = ends[0];
        if (rc < 0) break;
        started++;
        if (!background) sys_foreground(pid[i]);    /* refused if we are not in front ourselves: fine */
    }
    if (in >= 0) sys_close(in);
    if (rc < 0) for (int i = 0; i < started; i++) sys_kill(pid[i]);
    if (background && rc >= 0) {
        for (int i = 0; i < started; i++) remember(pid[i]);
        print("[pid "); print_number((uint64_t)pid[started - 1]); print("] started\n");
        return 0;
    }
    for (int i = 0; i < started; i++) {
        int64_t ended = sys_wait(pid[i]);
        if (rc >= 0 && (!quiet || ended > 255)) show(stage[i].name, ended);
        if (ended == STATUS_KILLED && rc >= 0) stopped = true;
        status = ended == STATUS_FAULT ? 139 : ended == STATUS_KILLED ? 137 : (int)ended;
        if (rc >= 0) status = saved(stage[i].out, status);
    }
    sys_foreground(sys_getpid());
    return rc < 0 ? 127 : status;
}

/* ---- lines ---- */
/* Puts the values of $? $# and $1 to $9 into the text, quoted where needed. $ in '' stays as it is. */
static bool expand(const char *s, size_t n, char *out, size_t size) {
    const char *end = s + n;
    char state = 0;
    bool quoted;
    *out = '\0';
    while (s < end) {
        const char *from = s;
        char before = state, value[TEXT_MAX] = "";
        int c = tool_scan(&s, &state, &quoted);
        if (c == '$' && s - from == 1 && before != '\'' && s < end && (*s == '?' || *s == '#' || (*s >= '1' && *s <= '9'))) {
            char what = *s++;
            const char *word = value;
            if (what == '?') tool_format(value, sizeof value, "%d", last_status);
            else if (what == '#') tool_format(value, sizeof value, "%d", params.count);
            else if (what - '1' < params.count) word = params.word[what - '1'];
            if (before) {                   /* inside "": only these two would mean something */
                for (; *word; word++) if (((*word == '"' || *word == '\\') && !tool_append(out, size, "\\")) || !tool_append(out, size, (char[2]){ *word, '\0' })) return false;
            } else if (*word && !tool_quote(out, size, word)) return false;
            continue;
        }
        tool_move(value, from, (size_t)(s - from));     /* one or two characters */
        value[s - from] = '\0';
        if (!tool_append(out, size, value)) return false;
    }
    return true;
}
static bool separates(int c) { return tool_blank((char)c) || c == ';' || c == '&' || c == '|'; }
/* Runs a line: pipelines with ; & && || between them. */
static int run_line(const char *line) {
    const char *p = line, *from = line;
    char state = 0, op = ';', text[TEXT_MAX];      /* op: what stands before this part; 'a' is &&, 'o' is || */
    bool quoted, blank = true, more = true;
    stopped = false;
    for (const char *q = line; tool_scan(&q, &state, &quoted) >= 0;) if (blank && !quoted && q[-1] == '#') break;
        else blank = !quoted && separates(q[-1]);
    if (state) return last_status = syntax(": a quote is not closed");
    blank = true;
    while (more) {
        const char *before = p;
        int c = tool_scan(&p, &state, &quoted);
        char next = 0;
        if (c == -1 || (blank && !quoted && c == '#')) more = false;    /* # starts a comment */
        else if (!quoted && c == ';') next = ';';
        else if (!quoted && c == '&') { next = '&'; if (*p == '&') { p++; next = 'a'; } }
        else if (!quoted && c == '|' && *p == '|') { p++; next = 'o'; }
        blank = !quoted && separates(c);
        if (more && !next) continue;
        while (from < before && tool_blank(*from)) from++;
        size_t n = (size_t)(before - from);
        if (!n) {                           /* fine at the end of a line, but not after && or || */
            if (next || op == 'a' || op == 'o') return last_status = syntax(": a program name is missing");
        } else if ((op == 'a' && last_status) || (op == 'o' && !last_status)) { }
        else if (!expand(from, n, text, sizeof text)) return last_status = syntax(": the line is too long");
        else {
            last_status = run_pipeline(text, next == '&', next == 'a' || next == 'o');
            if (leaving || stopped) return last_status;
        }
        op = next;
        from = p;
    }
    return last_status;
}
static int run_file(const char *path, const char *args) {
    static struct tool_reader r;
    struct tool_text all = {0};
    struct tool_args before = params;
    int64_t h = depth < MAX_DEPTH ? sys_open(path, OPEN_READ) : E_LIMIT, rc = h;
    if (h >= 0) {                           /* all of it first: the file may change while it runs */
        struct file_stat s;
        rc = sys_stat(path, &s);
        if (!rc) rc = s.size > SCRIPT_MAX ? E_LIMIT : tool_rest(tool_reader_init(&r, h), &all);
        sys_close(h);
    }
    if (!rc && !tool_text_add(&all, "\n", 1)) rc = E_NOMEM;
    if (rc) { show_file_error(path, rc); tool_text_free(&all); return 127; }
    tool_split(&params, args);
    depth++;
    int status = last_status = 0;
    uint64_t number = 0;
    for (size_t at = 0; at < all.n && !leaving;) {
        char *line = all.at + at;
        size_t n = 0;
        bool text = true;
        for (; line[n] != '\n'; n++) text = text && line[n];
        at += n + 1;
        number++;
        if (n && line[n - 1] == '\r') n--;
        line[n] = '\0';
        if (text && n < LINE_MAX) status = run_line(line);
        else { say("syntax", text ? ": the line is too long" : ": this is not a text file"); status = SYNTAX; stopped = true; }
        if (stopped) { print("sh: "); print(path); print(": stopped at line "); print_number(number); print("\n"); break; }
    }
    depth--;
    params = before;
    tool_text_free(&all);
    return status;
}
/* One line from handle 0, which may be the console or a pipe: 1, 0 at the end, -1 if it is too long. */
static int get_line(char *out, size_t size) {
    static struct tool_reader in = { .handle = 0 };
    size_t n = 0;
    int c;
    while ((c = tool_getc(&in)) >= 0 && c != '\n') if (n < size) out[n++] = (char)c;
    if (c < 0) in.end = false;              /* Ctrl+D ends the shell, but the console goes on */
    if (n == size) { out[0] = '\0'; return -1; }
    out[n] = '\0';
    return c >= 0 || n;
}
/* !! and !NUMBER. False if there is no such line. */
static bool recall(char line[LINE_MAX]) {
    uint64_t n = lines_typed;
    if (line[0] != '!') return true;
    if (!same(line, "!!") && !tool_number(line + 1, UINT64_MAX, &n)) return true;       /* some other text */
    if (!n || n > lines_typed || lines_typed - n >= HISTORY) { say(line, ": no such line in the history"); return false; }
    tool_copy(line, LINE_MAX, history[(n - 1) % HISTORY]);
    print(line);
    print("\n");
    return true;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static char line[LINE_MAX], file[PATH_MAX];
    struct file_stat s;
    if (tool_starts(arg, "-C ")) {
        const char *p = arg + 3;
        if (tool_next_word(&p, file, sizeof file) == 1 && tool_path_join(line, "/", file)) tool_copy(cwd, sizeof cwd, line);
        while (tool_blank(*p)) p++;
        arg = p;
    }
    const char *rest = arg;
    if (*arg == '/' && tool_next_word(&rest, file, sizeof file) == 1 && !sys_stat(file, &s) && s.type == FILE_REGULAR) {
        char head[4] = "";
        int64_t h = sys_open(file, OPEN_READ);
        if (h >= 0) { sys_read(h, head, sizeof head); sys_close(h); }
        /* A file of lines. Its programs stay in our job, so Ctrl+C stops all of us. */
        if (tool_compare_bytes(head, "\177ELF", 4)) return run_file(file, rest) & 0xff;
    }
    sys_foreground(0);                      /* we run jobs: Ctrl+C is for them, not for us */
    if (*arg) {
        const char *p = arg;
        tool_copy(line, sizeof line, arg);
        /* All of it in quotes, as in sh "one | two": the quotes belong to us. */
        if ((*arg == '"' || *arg == '\'') && tool_next_word(&p, file, sizeof file) == 1 && !*p) tool_copy(line, sizeof line, file);
        return run_line(line) & 0xff;
    }
    print("SE OpenOS shell. Type 'help'.\n");
    while (!leaving) {
        collect();
        print("sh> ");
        int rc = get_line(line, sizeof line);
        if (!rc) { print("\n"); return last_status & 0xff; }
        if (rc < 0) { say("syntax", ": the line is too long"); last_status = SYNTAX; continue; }
        size_t blanks = 0;
        while (tool_blank(line[blanks])) blanks++;
        if (!line[blanks] || !recall(line)) continue;
        tool_copy(history[lines_typed++ % HISTORY], LINE_MAX, line);
        run_line(line);
    }
    return last_status & 0xff;
}
