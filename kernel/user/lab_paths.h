/* The directories that permissions of the laboratory are about. lab.c makes them and hands out rights by number,
 * lab_rights.c works out what must follow. */
#define LAB_PATHS "/", "/r", "/r/a", "/r/a/b", "/r/ab", "/r/b", "/bin", "/audit", "/etc", "/r/a/b/none"
#define LAB_PATH_COUNT 10
/* Everything outside /r that lab_rights.c can make while it tries. */
#define LAB_STRAYS "/r", "/rx", "/lab-x", "/lab-y", "/binlab-x", "/auditx", "/etclab-x", "/bin/lab-x", "/bin/lab-y", "/etc/lab-x", "/etc/lab-y"
