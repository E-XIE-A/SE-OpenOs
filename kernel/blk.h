/* The disk: 512-byte sectors. One request at a time; the caller holds the storage lock. */
#ifndef SE_OPENOS_BLK_H
#define SE_OPENOS_BLK_H
#include <stdbool.h>
#include <stdint.h>

#define SECTOR 512u
#define BLK_MAX_SECTORS 8u                  /* per request */
bool blk_init(void);                        /* false: no usable disk */
uint64_t blk_sectors(void);                 /* 0 without a disk */
bool blk_read_only(void);
int blk_read(uint64_t sector, void *buf, uint32_t count);           /* 0 or E_IO */
int blk_write(uint64_t sector, const void *buf, uint32_t count);
int blk_flush(void);                        /* everything written so far is now safe from a power cut */
extern int64_t blk_stop_after;              /* test hook: power off after this many more sectors; -1 = off */
extern uint64_t blk_written;                /* sectors written since boot */
#endif
