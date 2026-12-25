/* A small emulator of the parts of QEMU's "virt" board that SE OpenOS uses: one 64-bit ARM core
 * and a handful of devices. This header is what a host (native.c or wasm.c) sees.
 *
 * Written from public documentation: the ARM Architecture Reference Manual, the GICv2, PL011 and
 * PL031 manuals, virtio 1.x and QEMU's description of fw_cfg and ramfb. No C library is needed. */
#ifndef EMU_H
#define EMU_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef EMU_WASM
#define EMU_MAX_RAM (512u << 20)
#else
#define EMU_MAX_RAM (2048u << 20)
#endif

struct emu_config {
    uint8_t *ram;                           /* zeroed, 16 KiB aligned */
    uint64_t ram_size;                      /* whole MiB */
    const uint8_t *elf;                     /* the kernel, an ELF file */
    size_t elf_size;
    const char *append;                     /* the kernel's command line, or NULL */
    uint8_t *disk;                          /* NULL for no disk */
    uint64_t disk_size;                     /* a multiple of 512 */
    bool disk_read_only;
    bool screen, keyboard, tablet, random;  /* which devices are there */
    uint32_t icount;                        /* 0: real time. Else each instruction takes this many ns, for tests */
};
/* NULL, or why it cannot start. May be called again to start over; the host clears the RAM first. */
const char *emu_start(const struct emu_config *config);

enum emu_state { EMU_BUSY, EMU_IDLE, EMU_OFF, EMU_RESET };
/* Runs until host_ns() reaches until, or there is nothing to do. */
enum emu_state emu_run(uint64_t until);
void emu_stop(void);                        /* emu_run returns soon, for the host to do something */
uint64_t emu_wake(void);                    /* after EMU_IDLE: host_ns() of the next timer event; ~0: only input wakes it */
uint64_t emu_instructions(void);            /* executed so far */

/* Input. Key codes and pointer places are those of virtio-input (Linux codes, 0 to 32767). */
void emu_key(unsigned code, bool down);
void emu_pointer(unsigned x, unsigned y, bool down);
void emu_serial_in(uint8_t c);
unsigned emu_serial_room(void);             /* how many characters fit now */

/* The picture. */
struct emu_picture { const uint8_t *pixels; uint32_t width, height, stride; };  /* XR24: blue, green, red, unused */
bool emu_picture(struct emu_picture *out);  /* false while the guest has none */
/* Rows that may have changed since the last call; false when none did. */
bool emu_picture_changes(uint32_t *first, uint32_t *end);
void emu_picture_again(void);               /* report all rows next time */

/* The disk. After host_disk_flush the host stores all blocks that are marked, clears the marks, and
 * calls emu_disk_flushed. Only then does the guest learn that its data is safe. */
#define EMU_BLOCK 4096u
bool emu_disk_dirty(uint64_t block);
void emu_disk_clean(uint64_t block);
void emu_disk_changed(uint64_t block);
void emu_disk_flushed(bool ok);

/* What the host provides. */
uint64_t host_ns(void);                     /* a clock that never goes back */
uint64_t host_utc(void);                    /* seconds since 1970 */
void host_serial(uint8_t c);
void host_random(uint8_t *to, uint32_t n);
void host_disk_flush(void);                 /* may call emu_disk_flushed at once, or much later */
#endif
