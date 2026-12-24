/* Copies files, and directories with -r. */
#include "copy.h"
#define USAGE "cp [-r] FROM ... TO"

static size_t cut;                          /* length of the source directory's path */
static char target[PATH_MAX];
static int status;

static void problem(const char *path, int64_t rc) { tool_complain("cp", path, rc); status = 1; }
/* Which of the two is the reason? */
static const char *culprit(const char *from, const char *to, int64_t rc) {
    struct file_stat s;
    return rc == E_NOSPC || (rc == E_PERM && !sys_stat(from, &s)) ? to : from;
}
static int64_t make(const char *path) {
    int64_t rc = sys_mkdir(path);
    return rc == E_EXIST && tool_is_directory(path) ? 0 : rc;
}
static enum tool_walk_next visit(void *context, const char *path, const struct dirent *d, bool after) {
    char to[PATH_MAX];
    (void)context;
    if (after) return TOOL_WALK_ON;
    if (!tool_copy(to, sizeof to, target) || !tool_append(to, sizeof to, path + cut)) { problem(path, E_LIMIT); return TOOL_WALK_SKIP; }
    int64_t rc = d->type == FILE_DIRECTORY ? make(to) : copy_file(path, to);
    if (rc) problem(path, rc);
    if (rc == E_NOSPC || rc == E_IO) return TOOL_WALK_STOP;     /* the rest would fail in the same way */
    return rc ? TOOL_WALK_SKIP : TOOL_WALK_ON;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    bool deep = false;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) if (o == 'r') deep = true; else return tool_usage(USAGE);
    if (a.count - a.at < 2) return tool_usage(USAGE);
    const char *to = a.word[--a.count];
    if (a.count - a.at > 1 && !tool_is_directory(to)) { tool_printf("cp: %s: not a directory\n", to); return tool_done(1); }
    for (const char *from; (from = tool_next(&a));) {
        int64_t rc;
        if (!copy_target(target, from, to)) problem(from, E_LIMIT);
        else if (!tool_is_directory(from)) {
            if (copy_same(from, target)) { tool_printf("cp: %s: this is the same file\n", from); status = 1; }
            else if ((rc = copy_file(from, target))) problem(culprit(from, target, rc), rc);
        }
        else if (!deep) { tool_printf("cp: %s: is a directory; use -r\n", from); status = 1; }
        else if (copy_inside(target, from)) { tool_printf("cp: %s: cannot copy a directory into itself\n", from); status = 1; }
        else if ((rc = make(target))) problem(target, rc);
        else {
            char path[PATH_MAX];
            tool_copy(path, sizeof path, from);
            cut = tool_len(path);
            if ((rc = tool_walk(path, visit, NULL)) < 0) problem(path, rc);
        }
    }
    return tool_done(status);
}
