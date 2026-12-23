/* Permissions, verified programs, the audit log and random numbers.
 *
 * Other parts of the kernel need only these two:
 *     if (!perm_check(PERM_NETWORK)) return E_PERM;                    before using a protected thing
 *     if (!perm_check_path(path, PERM_FILES_READ)) return E_PERM;      before using a path from a program
 * Both answer for the current process, are always true for kernel threads, and record a refusal.
 * A new system call also needs a line in the table in perm.c, or the kernel does not compile. */
#ifndef SE_OPENOS_PERM_H
#define SE_OPENOS_PERM_H
#include "kernel.h"

/* ---- perm.c: who may do what ---- */
struct perm_state {                         /* one in every process */
    struct perm_set own, children;          /* children: the most that a child can get */
    uint32_t noted;                         /* uses already in the audit log */
};
struct perm_state *process_perms(struct process *p);        /* proc.c */
uint64_t process_tree(struct process *p);
uint64_t process_pid(struct process *p);
const char *process_name(struct process *p);

bool perm_check(uint32_t bits);
bool perm_check_path(const char *path, uint32_t rights);    /* rights: FILES_READ and/or FILES_WRITE */
bool perm_check_entry(const char *path, uint32_t rights);   /* to rename or delete: not the allowed directory itself */
int perm_syscall(uint64_t nr);                              /* 0, or E_PERM: called before every system call */
bool perm_path_covers(const char *directory, const char *path);
bool perm_allows(const struct perm_set *set, const char *path, uint32_t rights);
void perm_intersect(struct perm_set *to, const struct perm_set *limit);     /* to = what both allow */
const struct perm_set *perm_full(void);                     /* everything; what the kernel console hands out */
const struct perm_set *perm_minimal(void);                  /* unsigned programs: console only */
bool perm_builtin(const char *name, struct perm_set *out);  /* the line of perm_programs.h; false: none, so the minimal set */
int64_t perm_sys(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2);

/* Quotas, counted per process tree. The disk calls need the storage lock. */
void perm_tree_enter(uint64_t tree);                        /* proc.c: a process of this tree starts or ends */
void perm_tree_leave(uint64_t tree);
#define PERM_KERNEL_BLOCKS 40                               /* disk blocks that only the kernel can fill: the audit log needs up to 20 */
bool perm_file_room(int in_tree);                           /* may the current process open one more? */
struct perm_disk { uint64_t blocks, inodes; bool limited; };
uint32_t perm_disk_limit(void);                             /* of the current process, in KiB */
void perm_disk_begin(struct perm_disk *d, uint32_t limit_kib);      /* around every change to the disk */
void perm_disk_end(const struct perm_disk *d);

/* ---- perm_sign.c: signed programs. FILE = PROGRAM, then a 512-byte footer (perm_sign.c, tools/sign.py) ---- */
#define PERM_FOOTER_SIZE 512u
struct perm_manifest { char name[32]; uint64_t version; struct perm_set wants; bool known; };      /* known: made by this build */
enum perm_verdict { PERM_SIGNED, PERM_UNSIGNED, PERM_BAD_FOOTER, PERM_UNKNOWN_KEY, PERM_BAD_SIGNATURE };
/* key: 32 bytes, or NULL to trust nobody. out is all zero unless the verdict is PERM_SIGNED. */
enum perm_verdict perm_verify(const uint8_t *file, size_t size, const uint8_t *key, struct perm_manifest *out);

/* May this program file run, and with which permissions at most? image is the whole file in kernel
 * memory; it must be loaded from that same memory, because the file may change in between.
 *   0         made by this build (perm.c), or signed by the trusted key; out->wants = its permissions
 *   E_NOSIG   neither; out->wants = the minimal set. Run it only if the user explicitly asked for that
 *   E_BADSIG  damaged, forged or signed by somebody else; out->wants = nothing. Never run it */
int perm_check_program(const uint8_t *image, size_t size, const char *file_name, struct perm_manifest *out);
bool perm_known(const uint8_t *image, size_t size, const char *file_name, struct perm_manifest *out);

/* proc.c. A name that starts with '/' is a file, and proc_spawn_io makes these checks for it. */
int proc_spawn_limited(const char *name, const char *arg, const struct perm_set *limit);       /* built-in, from the kernel */
int proc_spawn_unsigned(const char *path, const char *arg);     /* from the kernel console only: any program file, with the minimal set */
const char *proc_program(int i);                                /* name of a built-in program, NULL past the last */

/* ---- perm_audit.c ---- */
enum perm_event { AUDIT_BOOT = 1, AUDIT_DENIED, AUDIT_SIGNATURE, AUDIT_START, AUDIT_USE, AUDIT_KILL, AUDIT_FAULT,
                  AUDIT_QUOTA, AUDIT_LEFT_OUT, AUDIT_DAMAGE, AUDIT_EVENTS };
struct perm_record {                        /* on disk and in memory; little-endian */
    uint64_t number, ticks;                 /* numbers go on across restarts; ticks since that start */
    uint32_t event, reserved;
    uint64_t pid;
    char text[64];
    uint8_t hash[32];                       /* SHA-256 of a fixed label, the previous hash and everything above */
};
_Static_assert(sizeof(struct perm_record) == 128, "on-disk format");
#define AUDIT_RING 128u                     /* records kept in memory */
#define AUDIT_FILE_RECORDS 256u             /* records in each of the two files */
/* tree 0 = the kernel. Safe with interrupts masked. Never blocks. Text like klog: %s %d %lu %lx. */
void perm_audit(enum perm_event event, uint64_t tree, uint64_t pid, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
void perm_audit_tree_ended(uint64_t tree);
void perm_audit_refused(const char *name);          /* a file that is neither of this build nor signed */
void perm_audit_start(const char *name, int pid, const struct perm_set *set);    /* a program that is not of this build */
void perm_audit_init(void);                 /* after storage_init: checks and continues the files */
int perm_audit_flush(void);                 /* write everything now; thread context */
void perm_audit_pause(bool on);             /* tests only: leave the disk alone */
bool perm_audit_verify_memory(void);
enum perm_audit_state { AUDIT_OK, AUDIT_NO_DISK, AUDIT_NO_FILES, AUDIT_BROKEN, AUDIT_SHORTENED };
enum perm_audit_state perm_audit_verify_disk(uint64_t *records, uint64_t *bad);
void perm_audit_head(uint64_t *number, uint8_t hash[32]);
bool perm_audit_get(uint64_t number, struct perm_record *out);      /* from memory */
bool perm_audit_tamper(uint64_t number, size_t offset, uint8_t flip);   /* tests only: change a record in memory */
void perm_audit_command(const char *arg);
uint64_t perm_audit_dropped(void);

/* ---- perm_random.c ---- */
void perm_random_init(const void *device_tree, size_t size);    /* after sched_init */
bool perm_random_strong(void);              /* seeded from a hardware random source */
void perm_random(void *out, size_t n);
uint64_t perm_random64(void);
void perm_random_mix(const void *data, size_t n);
bool perm_random_key_changes(void);         /* tests only */
extern uint64_t __stack_chk_guard;

/* ---- perm_exec.c: console commands and boot modes ---- */
bool perm_command(char *line);              /* false: not one of ours */
void perm_help(void);
bool perm_boot_test(const char *mode);
void perm_print(const struct perm_set *set);

/* ---- selftest_perm.c ---- */
void selftest_perm(void (*check)(bool ok, const char *name));
#endif
