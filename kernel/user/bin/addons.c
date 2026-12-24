/* Lists the add-ons on the disk, and switches them on and off. lib/tool_addon.h says what an add-on is. */
#include "../lib/tool.h"
#define USAGE "addons [on NAME ... | off NAME ... | remove NAME ...]"
static int64_t find(const char *name) {     /* 0: it is there */
    char path[PATH_MAX];
    struct file_stat s;
    if (!*name || !tool_addon_file(path, name, name)) return E_NOENT;
    int64_t rc = sys_stat(path, &s);
    return rc ? rc == E_INVAL ? E_NOENT : rc : s.type == FILE_REGULAR ? 0 : E_NOENT;
}
/* Writes the list again with name at its end, or without it. A new file takes the place of the old one. */
static int64_t set(const char *name, bool on) {
    char temp[PATH_MAX], *list;
    int64_t rc = tool_addon_list(&list);
    if (rc) return rc;
    if (!tool_path_temp(temp, TOOL_ADDONS_ON)) rc = E_LIMIT;
    int64_t out = rc ? rc : sys_open(temp, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    if (out < 0) { tool_free(list); return out; }
    static struct tool_writer w;
    w = (struct tool_writer){ .handle = out };
    const char *at = list, *one;
    for (size_t n; (n = tool_addon_next(&at, &one));)
        if (n != tool_len(name) || tool_compare_bytes(one, name, n)) tool_fprintf(&w, "%.*s\n", (int)n, one);
    if (on) tool_fprintf(&w, "%s\n", name);
    if (!tool_flush(&w)) rc = w.error;
    int64_t closed = sys_close(out);
    if (!rc) rc = closed;
    if (!rc) rc = sys_rename(temp, TOOL_ADDONS_ON);
    if (rc) sys_remove(temp);
    tool_free(list);
    return rc;
}
static int64_t erase(const char *name) {    /* its files, then its folder */
    char folder[PATH_MAX], path[PATH_MAX];
    struct dirent d;
    int64_t rc;
    if (!tool_path_in(folder, TOOL_ADDONS, name)) return E_LIMIT;
    while ((rc = sys_list(folder, 0, &d)) == 1) {
        if (!tool_path_in(path, folder, d.name)) return E_LIMIT;
        if ((rc = sys_remove(path))) return rc;
    }
    return rc ? rc : sys_remove(folder);
}
static int64_t show_one(const char *name, bool on) {    /* a strange or endless description must not hide the others */
    char path[PATH_MAX], about[160];
    int64_t handle = tool_addon_file(path, name, "about") ? sys_open(path, OPEN_READ) : E_LIMIT, n = handle;
    if (handle >= 0) { n = sys_read(handle, about, sizeof about); sys_close(handle); }
    int length = 0;
    while (length < n && about[length] && about[length] != '\n') length++;
    tool_printf("%-4s %-16s %.*s\n", on ? "on" : "off", name, length, about);
    return n < 0 && n != E_NOENT && n != E_INVAL ? n : 0;   /* no description, or not a file, is no error */
}
static int64_t show(void) {
    struct dirent d;
    char *list;
    bool any = false;
    int64_t rc = tool_addon_list(&list), found, one, bad = 0;
    for (uint64_t i = 0; !rc && (rc = sys_list(TOOL_ADDONS, i, &d)) == 1; i++) {
        rc = d.type == FILE_DIRECTORY && !(found = find(d.name)) ? (any = true, one = show_one(d.name, tool_addon_in(list, d.name)), bad = bad ? bad : one, 0)
           : d.type == FILE_DIRECTORY && found != E_NOENT ? found : 0;
    }
    tool_free(list);
    if (rc == E_NOENT) rc = 0;
    if (!rc) rc = bad;
    if (!rc && !any) tool_printf("There are no add-ons on this disk.\n");
    return rc;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    int status = 0;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    const char *what = tool_next(&a);
    if (!what) {
        int64_t rc = show();
        if (rc) { tool_complain("addons", TOOL_ADDONS, rc); status = 1; }
        return tool_done(status);
    }
    bool on = same(what, "on"), off = same(what, "off");
    if ((!on && !off && !same(what, "remove")) || a.at == a.count) return tool_usage(USAGE);
    for (const char *name; (name = tool_next(&a));) {
        int64_t rc = find(name);
        if (!rc) rc = set(name, on);
        if (!rc && !on && !off) rc = erase(name);
        if (rc) { tool_complain("addons", name, rc); status = 1; }
    }
    return tool_done(status);
}
