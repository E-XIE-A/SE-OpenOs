/* The emulator as a WebAssembly module: what site/worker.js calls, and what it has to provide.
 * Times are milliseconds since the worker started, as a floating point number like performance.now(). */
#include "../emu/emu.h"

#define EXPORT(name) __attribute__((export_name(#name)))
#define IMPORT(name) __attribute__((import_module("host"), import_name(#name)))
IMPORT(now) double js_now(void);
IMPORT(utc) double js_utc(void);
IMPORT(serial) void js_serial(int c);
IMPORT(random) void js_random(uint8_t *to, uint32_t n);
IMPORT(flush) void js_flush(void);

uint64_t host_ns(void) { return (uint64_t)(js_now() * 1e6); }
uint64_t host_utc(void) { return (uint64_t)js_utc(); }
void host_serial(uint8_t c) { js_serial(c); }
void host_random(uint8_t *to, uint32_t n) { js_random(to, n); }
void host_disk_flush(void) { js_flush(); emu_stop(); }       /* the page stores the blocks as soon as run() has returned */

/* With the bulk memory instructions these are not calls to themselves. */
void *memcpy(void *restrict to, const void *restrict from, size_t n) { return __builtin_memcpy(to, from, n); }
void *memmove(void *to, const void *from, size_t n) { return __builtin_memmove(to, from, n); }
void *memset(void *to, int value, size_t n) { return __builtin_memset(to, value, n); }

/* Memory that is never given back: the kernel, the disk and the RAM. 0 when the browser has no more. */
extern uint8_t __heap_base;
static uintptr_t used;
EXPORT(allocate) uint32_t allocate(uint32_t n) {
    if (!used) used = (uintptr_t)&__heap_base;
    uint64_t from = ((uint64_t)used + 16383) & ~16383ull, end = from + n, have = (uint64_t)__builtin_wasm_memory_size(0) << 16;
    if (end >> 32) return 0;
    if (end > have && __builtin_wasm_memory_grow(0, (uint32_t)((end - have + 65535) >> 16)) == (size_t)-1) return 0;
    used = (uintptr_t)end;
    return (uint32_t)from;
}

static struct emu_config config;
static uint32_t *shown;                     /* the picture as red, green, blue, opaque */
static uint32_t shown_size, shown_w, shown_h, shown_first, shown_end;
/* ram, elf and disk are places from allocate(). Returns a text that says why not, or 0. */
EXPORT(start) const char *start(uint8_t *ram, uint32_t ram_size, const uint8_t *elf, uint32_t elf_size, const char *append, uint8_t *disk, uint32_t disk_size) {
    config = (struct emu_config){ .ram = ram, .ram_size = ram_size, .elf = elf, .elf_size = elf_size, .append = append, .disk = disk, .disk_size = disk_size,
                                  .screen = true, .keyboard = true, .tablet = true, .random = true };
    memset(ram, 0, ram_size);
    shown_w = shown_h = 0;
    return emu_start(&config);
}
EXPORT(run) int run(double until) { return (int)emu_run((uint64_t)(until * 1e6)); }
EXPORT(wake) double wake(void) { uint64_t t = emu_wake(); return t == ~0ull ? 1e300 : (double)t / 1e6; }
EXPORT(instructions) double instructions(void) { return (double)emu_instructions(); }
EXPORT(key) void key(uint32_t code, int down) { emu_key(code, down); }
EXPORT(pointer) void pointer(uint32_t x, uint32_t y, int down) { emu_pointer(x, y, down); }
EXPORT(type) int type(int c) { if (!emu_serial_room()) return 0; emu_serial_in((uint8_t)c); return 1; }

EXPORT(width) uint32_t width(void) { return shown_w; }
EXPORT(height) uint32_t height(void) { return shown_h; }
EXPORT(first_row) uint32_t first_row(void) { return shown_first; }
EXPORT(end_row) uint32_t end_row(void) { return shown_end; }
/* Brings the changed rows up to date and returns the place of the pixels; 0 when nothing has changed. */
EXPORT(picture) uint32_t *picture_now(void) {
    struct emu_picture p;
    if (!emu_picture(&p) || !emu_picture_changes(&shown_first, &shown_end)) return 0;
    uint32_t n = p.width * p.height * 4;
    if (n > shown_size) { shown = (uint32_t *)(uintptr_t)allocate(n); shown_size = shown ? n : 0; }
    if (!shown) return 0;
    if (p.width != shown_w || p.height != shown_h) { shown_first = 0; shown_end = p.height; }
    shown_w = p.width;
    shown_h = p.height;
    for (uint32_t y = shown_first; y < shown_end; y++) {
        const uint32_t *from = (const uint32_t *)(const void *)(p.pixels + y * p.stride);
        uint32_t *to = shown + y * p.width;
        for (uint32_t x = 0; x < p.width; x++) { uint32_t v = from[x]; to[x] = 0xff000000u | (v & 0xff) << 16 | (v & 0xff00) | (v >> 16 & 0xff); }
    }
    return shown;
}

/* All of it again at the next call of picture(). */
EXPORT(redraw) void redraw(void) { emu_picture_again(); }

EXPORT(changed_block) int changed_block(uint32_t from) {    /* the first changed block of the disk from there on, or -1 */
    for (uint32_t b = from; (uint64_t)b * EMU_BLOCK < config.disk_size; b++) if (emu_disk_dirty(b)) return (int)b;
    return -1;
}
EXPORT(block_saved) void block_saved(uint32_t block) { emu_disk_clean(block); }
EXPORT(block_changed) void block_changed(uint32_t block) { emu_disk_changed(block); }
EXPORT(flushed) void flushed(int ok) { emu_disk_flushed(ok); }
