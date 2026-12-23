/* Permissions as programs see them. Shared by the kernel and user programs (through syscall.h). */
#ifndef SE_OPENOS_PERM_ABI_H
#define SE_OPENOS_PERM_ABI_H
#include <stdint.h>

#define PERM_FILES_READ  1u                 /* open for reading, list, stat: only inside the allowed directories */
#define PERM_FILES_WRITE 2u                 /* create, change, rename, delete: only inside the allowed directories */
#define PERM_SPAWN       4u                 /* start other programs */
#define PERM_CONSOLE     8u                 /* type and print on the console */
#define PERM_SCREEN      16u                /* windows and drawing (checked by the window code) */
#define PERM_NETWORK     32u                /* sockets (checked by the network code) */
#define PERM_INSPECT     64u                /* see all programs, the kernel log and the audit files */
#define PERM_SYSTEM      128u               /* system control, such as shutting down (nothing uses it yet) */
#define PERM_ALL         255u
#define PERM_FILES       (PERM_FILES_READ | PERM_FILES_WRITE)

#define PERM_PATHS     4
#define PERM_PATH_MAX  64                   /* including the end marker */
#define PERM_UNLIMITED 0xffffffffu
struct perm_path { char path[PERM_PATH_MAX]; uint32_t rights; };       /* rights: FILES_READ, FILES_WRITE or both */
struct perm_set {
    uint32_t bits;
    uint32_t open_files;                    /* open files at one time, for the whole process tree */
    uint32_t disk_kib;                      /* how much the whole process tree may make the disk fuller */
    uint32_t path_count;
    struct perm_path path[PERM_PATHS];
};
struct perm_info { struct perm_set own, children; uint32_t tree_files, tree_disk_kib; };

/* perm_drop(keep, path, who): give up permissions for ever. path may be NULL. */
#define PERM_DROP_OWN      0                /* the calling program, and so also everything it starts later */
#define PERM_DROP_CHILDREN 1                /* only programs it starts later */

#define PERM_RANDOM_MAX    256              /* bytes per SYS_RANDOM call */
#define PERM_RANDOM_STRONG 1                /* flag: refuse with E_AGAIN if the source is only a weak one */
#endif
