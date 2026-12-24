/* Add-ons are folders in /addons. /addons/NAME/NAME is the program, /addons/NAME/about says in its first
 * line what it is, and "window" in its second line means that it opens a window of its own.
 * /addons/on lists the ones that are switched on, one name in each line. */
#ifndef OPENOS_TOOL_ADDON_H
#define OPENOS_TOOL_ADDON_H
#include "tool_line.h"
#include "tool_path.h"
#define TOOL_ADDONS "/addons"
#define TOOL_ADDONS_ON "/addons/on"

static inline bool tool_addon_file(char out[PATH_MAX], const char *name, const char *file) {
    char folder[PATH_MAX];
    return !tool_find(name, '/') && tool_path_in(folder, TOOL_ADDONS, name) && tool_path_in(out, folder, file);
}
/* The next name in the list: how long it is, or 0 at the end. */
static inline size_t tool_addon_next(const char **at, const char **name) {
    const char *p = *at;
    while (*p == '\n' || *p == '\r' || *p == ' ') p++;
    *name = p;
    while (*p && *p != '\n' && *p != '\r' && *p != ' ') p++;
    *at = p;
    return (size_t)(p - *name);
}
static inline bool tool_addon_in(const char *list, const char *name) {
    const char *one;
    for (size_t n; (n = tool_addon_next(&list, &one));) if (n == tool_len(name) && !tool_compare_bytes(one, name, n)) return true;
    return false;
}
/* The whole list as text. No file is an empty list. The caller frees it with tool_free. */
static inline int64_t tool_addon_list(char **out) {
    struct tool_text t = {0};
    static struct tool_reader r;
    *out = NULL;
    int64_t handle = sys_open(TOOL_ADDONS_ON, OPEN_READ), rc = handle;
    if (handle >= 0) {
        rc = tool_rest(tool_reader_init(&r, handle), &t);
        sys_close(handle);
    } else if (handle == E_NOENT) rc = 0;
    if (rc >= 0 && !tool_text_add(&t, "", 1)) rc = E_NOMEM;
    if (rc < 0) { tool_text_free(&t); return rc; }
    *out = t.at;
    return 0;
}
static inline bool tool_addon_is_on(const char *name) {
    char *list;
    bool on = !tool_addon_list(&list) && tool_addon_in(list, name);
    tool_free(list);
    return on;
}
#endif
