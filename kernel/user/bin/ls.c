/* Lists directories, sorted by name. -l also shows sizes. */
#include "../lib/tool.h"

static int by_name(const void *a, const void *b, void *context) {
    (void)context;
    return tool_compare(((const struct dirent *)a)->name, ((const struct dirent *)b)->name);
}
static void show(const char *name, uint32_t type, uint64_t size, bool sizes) {
    bool dir = type == FILE_DIRECTORY;
    if (sizes && dir) tool_printf("     dir  ");
    else if (sizes) tool_printf("%8lu  ", size);
    tool_printf("%s%s\n", name, dir ? "/" : "");
}
static int64_t list(const char *path, bool sizes, bool title) {
    struct file_stat s;
    int64_t rc = sys_stat(path, &s);
    if (rc) return rc;
    if (s.type != FILE_DIRECTORY) { show(path, s.type, s.size, sizes); return 0; }
    if (title) tool_printf("%s:\n", path);
    struct dirent *all = NULL, d;
    size_t room = 0, n = 0;
    while ((rc = sys_list(path, n, &d)) == 1) {
        if (!tool_reserve((void **)&all, &room, (n + 1) * sizeof d)) { rc = E_NOMEM; break; }
        all[n++] = d;
    }
    const void **order = rc < 0 ? NULL : tool_alloc(2 * n * sizeof *order);
    if (rc >= 0 && !order) rc = E_NOMEM;
    if (order) {
        for (size_t i = 0; i < n; i++) order[i] = &all[i];
        tool_sort(order, order + n, n, by_name, NULL);
        for (size_t i = 0; i < n; i++) {
            const struct dirent *e = order[i];
            show(e->name, e->type, e->size, sizes);
        }
    }
    tool_free(order);
    tool_free(all);
    return rc;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    bool sizes = false;
    int status = 0;
    if (!tool_split(&a, arg)) return tool_usage("ls [-l] [PATH ...]");
    for (char o; (o = tool_option(&a));) if (o == 'l') sizes = true; else return tool_usage("ls [-l] [PATH ...]");
    int count = a.count - a.at;
    if (!count) a.word[a.count++] = "/";
    for (const char *path; (path = tool_next(&a));) {
        int64_t rc = list(path, sizes, count > 1);
        if (rc < 0) { tool_complain("ls", path, rc); status = 1; }
    }
    return tool_done(status);
}
