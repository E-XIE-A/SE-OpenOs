/* SEFS: a small journalled filesystem. This file is the on-disk format and the interface.
 *
 * All numbers are little-endian; blocks are 4 KiB. The disk holds, in order:
 *   block 0         superblock (never rewritten)
 *   journal         one header block, then JOURNAL_MAX blocks
 *   bitmap          one bit per block of the disk, 1 = used
 *   inode table     128 bytes each; number 1 is the root directory, 0 is never used
 *   data            file contents, directory blocks and pointer blocks
 *
 * Power cuts: changed metadata blocks stay in memory until commit. Commit flushes file data,
 * writes copies of the changed blocks to the journal with a checksum, flushes, writes them in
 * place, flushes, and clears the journal header. At mount a complete journal is copied into
 * place again; an incomplete one fails its checksum and is ignored, so every change happens
 * completely or not at all. File contents are not journalled: a power cut while a file is being
 * written can leave the part written since the last close or sync missing.
 *
 * fs.c does no locking: callers hold the storage lock (file.c). It also builds on a normal
 * computer for tests/fuzz_fs.c. */
#ifndef SE_OPENOS_FS_H
#define SE_OPENOS_FS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "syscall.h"

#define SEFS_BLOCK       4096u
#define SEFS_MAGIC       "SEFS\r\n\x1a\n"
#define SEFS_VERSION     1u
#define SEFS_ROOT        1u
#define JOURNAL_MAGIC    0x4c4e524au       /* "JRNL" */
#define JOURNAL_MAX      24u
#define BITS_PER_BLOCK   (SEFS_BLOCK * 8u)
#define MAX_BITMAP       8u                 /* 1 GiB */
#define MAX_INODE_BLOCKS 128u               /* 4096 files and directories */
#define INODES_PER_BLOCK 32u
#define ENTRIES_PER_BLOCK 64u
#define DIRECT           26u
#define POINTERS         1024u
#define MAX_FILE_BLOCKS  (DIRECT + POINTERS)
#define MAX_FILE_SIZE    ((uint64_t)MAX_FILE_BLOCKS * SEFS_BLOCK)       /* a little over 4 MiB */

struct sefs_super {
    char magic[8];
    uint32_t version, block_size, blocks, journal, bitmap, bitmap_blocks, inodes, inode_blocks, data;
    uint32_t crc;                           /* CRC-32 of everything before it */
};
struct sefs_inode {
    uint32_t crc;                           /* of the other 124 bytes; a free inode is all zero */
    uint16_t type, links;                   /* links 0: deleted while still open */
    uint64_t size;
    uint32_t direct[DIRECT], indirect;      /* 0 = not allocated, reads as zeros */
    uint32_t reserved;
};
struct sefs_entry {
    uint32_t inode, crc;                    /* inode 0 = free; CRC of the inode number and name */
    char name[FILE_NAME_MAX];
    uint8_t reserved[24];
};
struct sefs_journal {                       /* one sector */
    uint32_t magic, count, crc;             /* of this sector with crc = 0, then the copies */
    uint32_t block[JOURNAL_MAX];
    uint8_t reserved[512 - 12 - 4 * JOURNAL_MAX];
};
_Static_assert(sizeof(struct sefs_super) == 48 && sizeof(struct sefs_inode) == 128 &&
               sizeof(struct sefs_entry) == 64 && sizeof(struct sefs_journal) == 512, "on-disk format");

struct fs_usage { uint64_t blocks, free_blocks, inodes, free_inodes; };

uint32_t crc32(uint32_t crc, const void *data, size_t n);   /* start with 0; same as zlib */
bool crc32_agrees(void);                    /* tests only */
int fs_mount(void);                         /* 0, E_NOENT: not a SEFS disk, E_IO: damaged */
bool fs_mounted(void);
bool fs_path_ok(const char *path);
/* All return 0 or a negative error. A failed call changes nothing. */
int fs_open(const char *path, uint64_t flags, uint32_t *ino);   /* files only; pair with fs_close */
int fs_close(uint32_t ino);                 /* also makes everything written so far permanent */
int64_t fs_read(uint32_t ino, uint64_t offset, void *buf, size_t n);
int64_t fs_write(uint32_t ino, uint64_t offset, const void *buf, size_t n);     /* may write less than n */
int64_t fs_size(uint32_t ino);
int fs_list(const char *path, uint64_t index, struct dirent *out);     /* 1 = got one, 0 = past the end */
int fs_remove(const char *path);            /* files and empty directories */
int fs_mkdir(const char *path);
int fs_rename(const char *from, const char *to);        /* replaces an existing file in one step */
int fs_stat(const char *path, struct file_stat *out);
int fs_sync(void);
/* Keep this many blocks and files unused: whatever needs more gets E_NOSPC. True if that happened since the last call. */
bool fs_set_floor(uint32_t blocks, uint32_t inodes);
void fs_usage(struct fs_usage *out);
#endif
