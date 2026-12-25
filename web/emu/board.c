/* The board: time, the serial port, the clock, fw_cfg with the picture, power, and starting it all. */
#include "cpu.h"

static struct emu_config config;

/* ---- time ---- */
/* The guest's clock follows the host's. When the host stopped the whole emulator for a while (a page in
 * the background), that time is left out: the guest would take it for a disk that does not answer. */
static uint64_t skipped, last_ns, idle_ns;
static uint64_t host_was, host_was_at;      /* some browsers show the time only in steps of 1 ms */
uint64_t emu_instructions(void) { return cpu.taken + (uint64_t)((cpu.filled - cpu.budget) / 16); }
static uint64_t guest_ns(void) {
    uint64_t now, done = emu_instructions();
    if (config.icount) now = done * config.icount + idle_ns;
    else {
        uint64_t host = host_ns();
        if (host != host_was) { host_was = host; host_was_at = done; }
        uint64_t guess = (done - host_was_at) * 4;          /* within a step, count instructions */
        now = host - skipped + (guess < 900000 ? guess : 900000);
    }
    if (now > last_ns) last_ns = now;
    return last_ns;
}
uint64_t ticks_now(void) { return guest_ns() / TICK_NS; }

static bool due(uint32_t ctl, uint64_t cval, uint64_t now) { return (ctl & 3) == 1 && now >= cval; }
void timers_update(void) {
    if (!((cpu.cntv_ctl | cpu.cntp_ctl) & 1)) return;
    uint64_t now = ticks_now();
    gic_line(IRQ_TIMER_V, due(cpu.cntv_ctl, cpu.cntv_cval, now));
    gic_line(IRQ_TIMER_P, due(cpu.cntp_ctl, cpu.cntp_cval, now));
}
uint64_t timers_next(void) {
    uint64_t next = ~0ull;
    if ((cpu.cntv_ctl & 3) == 1) next = cpu.cntv_cval;
    if ((cpu.cntp_ctl & 3) == 1 && cpu.cntp_cval < next) next = cpu.cntp_cval;
    return next;
}
uint64_t emu_wake(void) {
    uint64_t next = timers_next();
    return next >= ~0ull / TICK_NS ? ~0ull : next * TICK_NS + skipped;
}

/* ---- PL011 serial port ---- */
static struct { uint8_t in[16]; unsigned first, n; uint32_t ibrd, fbrd, lcr, cr, ifls, mask, raw, dma; } uart;
static void uart_update(void) { gic_line(IRQ_UART, uart.raw & uart.mask); }
void uart_reset(void) { memset(&uart, 0, sizeof uart); uart.cr = 0x300; uart.ifls = 0x12; }
unsigned emu_serial_room(void) { return (uart.lcr & 0x10 ? 16 : 1) - uart.n; }
void emu_serial_in(uint8_t c) {
    if (!emu_serial_room()) return;
    uart.in[(uart.first + uart.n++) % 16] = c;
    if (!(uart.lcr & 0x10) || uart.n >= (unsigned)((const uint8_t[]){ 2, 4, 8, 12, 14, 14, 14, 14 })[uart.ifls >> 3 & 7]) uart.raw |= 0x10;
    uart.raw |= 0x40;                       /* nobody sends more for a while */
    uart_update();
}
uint32_t uart_read(uint32_t offset) {
    static const uint8_t id[] = { 0x11, 0x10, 0x14, 0x00, 0x0d, 0xf0, 0x05, 0xb1 };
    if (offset >= 0xfe0 && offset < 0x1000 && !(offset & 3)) return id[(offset - 0xfe0) / 4];
    switch (offset) {
    case 0x00: {
        uint32_t c = uart.in[uart.first];
        if (!uart.n) return 0;
        uart.first = (uart.first + 1) % 16;
        if (!--uart.n) uart.raw &= ~0x50u;
        uart_update();
        return c;
    }
    case 0x18: return 0x80u | (uint32_t)!uart.n << 4 | (uint32_t)!emu_serial_room() << 6;   /* sending never waits */
    case 0x24: return uart.ibrd;
    case 0x28: return uart.fbrd;
    case 0x2c: return uart.lcr;
    case 0x30: return uart.cr;
    case 0x34: return uart.ifls;
    case 0x38: return uart.mask;
    case 0x3c: return uart.raw;
    case 0x40: return uart.raw & uart.mask;
    case 0x48: return uart.dma;
    }
    return 0;
}
void uart_write(uint32_t offset, uint32_t v) {
    switch (offset) {
    case 0x00: host_serial((uint8_t)v); uart.raw |= 0x20; break;
    case 0x24: uart.ibrd = v & 0xffff; break;
    case 0x28: uart.fbrd = v & 0x3f; break;
    case 0x2c: if ((uart.lcr ^ v) & 0x10) uart.n = uart.first = 0; uart.lcr = v & 0xff; break;
    case 0x30: uart.cr = v & 0xffff; break;
    case 0x34: uart.ifls = v & 0x3f; break;
    case 0x38: uart.mask = v & 0x7ff; break;
    case 0x44: uart.raw &= ~v; break;
    case 0x48: uart.dma = v & 7; break;
    }
    uart_update();
}

/* ---- PL031 clock ---- */
static uint32_t rtc_offset, rtc_match, rtc_mask, rtc_raw;
static uint32_t rtc_read(uint32_t offset) {
    static const uint8_t id[] = { 0x31, 0x10, 0x14, 0x00, 0x0d, 0xf0, 0x05, 0xb1 };
    if (offset >= 0xfe0 && offset < 0x1000 && !(offset & 3)) return id[(offset - 0xfe0) / 4];
    switch (offset) {
    case 0x00: return (uint32_t)host_utc() + rtc_offset;
    case 0x04: return rtc_match;
    case 0x0c: return 1;
    case 0x10: return rtc_mask;
    case 0x14: return rtc_raw;
    case 0x18: return rtc_raw & rtc_mask;
    }
    return 0;
}
static void rtc_write(uint32_t offset, uint32_t v) {    /* the alarm is not there: nothing ever sets rtc_raw */
    switch (offset) {
    case 0x04: rtc_match = v; break;
    case 0x08: rtc_offset = v - (uint32_t)host_utc(); break;
    case 0x10: rtc_mask = v & 1; break;
    case 0x1c: rtc_raw &= ~v; break;
    }
}

/* ---- fw_cfg: one file, which says where the picture is ---- */
#define KEY_SIGNATURE 0x00u
#define KEY_ID        0x01u
#define KEY_DIRECTORY 0x19u
#define KEY_RAMFB     0x20u
static uint8_t ramfb[28], directory[4 + 64];
static bool has_screen;
static uint32_t key, key_at;
static uint64_t dma_address;
static struct { bool on; uint64_t pa; uint32_t width, height, stride; } picture;
static uint32_t shown_from, shown_end;      /* rows changed because the picture itself did */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static void ramfb_changed(void) {
    uint64_t pa = be64(ramfb);
    uint32_t format = be32(ramfb + 8), w = be32(ramfb + 16), h = be32(ramfb + 20), stride = be32(ramfb + 24);
    if (!stride && w <= 8192) stride = w * 4;
    picture.on = format == 0x34325258 && w >= 16 && w <= 8192 && h >= 16 && h <= 8192 && stride >= w * 4 && stride <= 65536 &&
                 ram_at(pa, (uint64_t)stride * h);
    picture.pa = pa;
    picture.width = w;
    picture.height = h;
    picture.stride = stride;
    shown_from = 0;
    shown_end = h;
}
static const uint8_t *item(uint32_t *n) {
    static const uint8_t signature[] = { 'Q', 'E', 'M', 'U' }, id[] = { 3, 0, 0, 0 };  /* 3: the old way and DMA */
    switch (key) {
    case KEY_SIGNATURE: *n = 4; return signature;
    case KEY_ID: *n = 4; return id;
    case KEY_DIRECTORY: *n = has_screen ? sizeof directory : 4; return directory;
    case KEY_RAMFB: if (has_screen) { *n = sizeof ramfb; return ramfb; }
    }
    *n = 0;
    return NULL;
}
static uint8_t item_byte(void) {
    uint32_t n;
    const uint8_t *p = item(&n);
    uint8_t v = key_at < n ? p[key_at] : 0;
    if (key_at < 0x40000000) key_at++;
    return v;
}
static void fwcfg_dma(uint64_t at) {
    uint8_t *c = ram_at(at, 16);
    if (!c) return;                         /* nowhere to put an answer */
    uint32_t control = be32(c), n = be32(c + 4);
    uint64_t pa = be64(c + 8);
    bool bad = false;
    if (control & 8) { key = control >> 16 & 0x3fff; key_at = 0; }
    uint8_t *data = control & 0x12 ? ram_at(pa, n) : NULL;
    if (control & 2) {                      /* read: zeros after the end of the item */
        if (data) { ram_changed(pa, n); for (uint32_t i = 0; i < n; i++) data[i] = item_byte(); }
        else bad = true;
    } else if (control & 0x10) {
        if (data && has_screen && key == KEY_RAMFB && key_at <= sizeof ramfb && n <= sizeof ramfb - key_at) {
            memcpy(ramfb + key_at, data, n);
            key_at += n;
            ramfb_changed();
        } else bad = true;
    } else if (control & 4) key_at = n < 0x40000000 - key_at ? key_at + n : 0x40000000;
    ram_changed(at, 4);
    c[0] = c[1] = c[2] = 0;
    c[3] = bad;
}
void fwcfg_reset(bool screen) {
    static const uint8_t entry[] = "\0\0\0\1" "\0\0\0\34" "\0\40" "\0\0" "etc/ramfb";      /* one file, 28 bytes, number 0x20 */
    has_screen = screen;
    memset(directory, 0, sizeof directory);
    if (screen) memcpy(directory, entry, sizeof entry);
    memset(ramfb, 0, sizeof ramfb);
    memset(&picture, 0, sizeof picture);
    key = key_at = 0;
    dma_address = 0;
}
uint64_t fwcfg_read(uint32_t offset, unsigned size) {
    uint64_t v = 0;
    if (offset < 8) for (unsigned i = 0; i < size; i++) v |= (uint64_t)item_byte() << 8 * i;
    else if (offset >= 16 && offset + size <= 24) for (unsigned i = 0; i < size; i++) v |= (uint64_t)(uint8_t)"QEMU CFG"[offset - 16 + i] << 8 * i;
    return v;
}
void fwcfg_write(uint32_t offset, unsigned size, uint64_t v) {
    if (offset == 8 && size == 2) { key = __builtin_bswap16((uint16_t)v) & 0x3fff; key_at = 0; }
    else if (offset == 16 && size == 8) fwcfg_dma(__builtin_bswap64(v));
    else if (offset == 16 && size == 4) dma_address = (uint64_t)__builtin_bswap32((uint32_t)v) << 32;
    else if (offset == 20 && size == 4) { uint64_t at = dma_address | __builtin_bswap32((uint32_t)v); dma_address = 0; fwcfg_dma(at); }
}

bool emu_picture(struct emu_picture *out) {
    if (!picture.on) return false;
    *out = (struct emu_picture){ ram_at(picture.pa, (uint64_t)picture.stride * picture.height), picture.width, picture.height, picture.stride };
    return true;
}
bool emu_picture_changes(uint32_t *first, uint32_t *end) {
    if (!picture.on) return false;
    uint64_t size = (uint64_t)picture.stride * picture.height, from = shown_from * (uint64_t)picture.stride, to = shown_end * (uint64_t)picture.stride;
    uint64_t base = picture.pa - RAM_BASE;
    picture_track(picture.pa, size);
    for (uint64_t p = base >> PAGE_SHIFT; p <= (base + size - 1) >> PAGE_SHIFT; p++) {
        if (!ram_touched[p]) continue;
        ram_touched[p] = 0;
        uint64_t start = p << PAGE_SHIFT, a = start > base ? start - base : 0, b = start + PAGE_SIZE - base;
        if (b > size) b = size;
        if (from >= to) { from = a; to = b; }
        else { if (a < from) from = a; if (b > to) to = b; }
    }
    shown_from = shown_end = 0;
    if (from >= to) return false;
    *first = (uint32_t)(from / picture.stride);
    *end = (uint32_t)((to + picture.stride - 1) / picture.stride);
    return true;
}

void emu_picture_again(void) { shown_from = 0; shown_end = picture.height; }

/* ---- what is where ---- */
bool device_read(uint64_t pa, unsigned size, uint64_t *v) {
    uint32_t offset = (uint32_t)pa & 0xffff;
    *v = 0;
    if (pa >> 32) return false;
    switch ((uint32_t)pa >> 16) {
    case 0x0800: if (size <= 4 && offset < 0x1000) *v = gicd_read(offset, size); return true;
    case 0x0801: if (size == 4) *v = gicc_read(offset); return true;
    case 0x0900: if (offset < 0x1000) { *v = uart_read(offset); return true; } return false;
    case 0x0901: if (offset < 0x1000) { *v = rtc_read(offset); return true; } return false;
    case 0x0902: if (offset < 0x18) { *v = fwcfg_read(offset, size); return true; } return false;
    case 0x0a00: if (offset < 0x4000) { if (size <= 4) *v = virtio_read(offset, size); return true; } return false;
    }
    return false;
}
bool device_write(uint64_t pa, unsigned size, uint64_t v) {
    uint32_t offset = (uint32_t)pa & 0xffff;
    if (pa >> 32) return false;
    switch ((uint32_t)pa >> 16) {
    case 0x0800: if (size <= 4 && offset < 0x1000) gicd_write(offset, size, (uint32_t)v); return true;
    case 0x0801: if (size == 4) gicc_write(offset, (uint32_t)v); return true;
    case 0x0900: if (offset < 0x1000) { uart_write(offset, (uint32_t)v); return true; } return false;
    case 0x0901: if (offset < 0x1000) { rtc_write(offset, (uint32_t)v); return true; } return false;
    case 0x0902: if (offset < 0x18) { fwcfg_write(offset, size, v); return true; } return false;
    case 0x0a00: if (offset < 0x4000) { if (size <= 4) virtio_write(offset, size, (uint32_t)v); return true; } return false;
    }
    return false;
}

/* ---- power (PSCI): one processor ---- */
uint64_t psci(uint32_t function, uint64_t a1) {
    enum { NOT_SUPPORTED = -1, INVALID = -2, DENIED = -3, ALREADY_ON = -4 };
    switch (function) {
    case 0x84000000: return 0x00010001;
    case 0x84000002: return (uint64_t)DENIED;               /* switching off the only processor */
    case 0x84000003: case 0xc4000003: return a1 ? (uint64_t)INVALID : (uint64_t)ALREADY_ON;
    case 0x84000004: case 0xc4000004: return a1 ? (uint64_t)INVALID : 0;
    case 0x84000006: return 2;
    case 0x84000008: cpu.off = true; return 0;
    case 0x84000009: cpu.off = cpu.reset = true; return 0;
    case 0x8400000a:
        switch ((uint32_t)a1) {
        case 0x84000000: case 0x84000002: case 0x84000003: case 0xc4000003: case 0x84000004: case 0xc4000004:
        case 0x84000006: case 0x84000008: case 0x84000009: case 0x8400000a: return 0;
        }
    }
    return (uint64_t)NOT_SUPPORTED;
}

/* ---- starting and running ---- */
#define DEVICE_TREE_ROOM 0x100000u          /* at the start of RAM; no program may lie there */
static const char *load(const uint8_t *file, size_t size) {
    if (size < 64 || *(const g32 *)file != 0x464c457f || file[4] != 2 || file[5] != 1 || *(const g16 *)(file + 18) != 183) return "The kernel is not a 64-bit ARM ELF file.";
    uint64_t table = *(const g64 *)(file + 32), entry = *(const g64 *)(file + 24);
    unsigned count = *(const g16 *)(file + 56);
    if (*(const g16 *)(file + 54) != 56 || table > size || count > (size - table) / 56) return "The kernel file is damaged.";
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *p = file + table + 56 * (size_t)i;
        if (*(const g32 *)p != 1) continue;
        uint64_t offset = *(const g64 *)(p + 8), pa = *(const g64 *)(p + 24), n = *(const g64 *)(p + 32), all = *(const g64 *)(p + 40);
        uint8_t *to = ram_at(pa, all);
        if (offset > size || n > size - offset || n > all) return "The kernel file is damaged.";
        if (!to || pa < RAM_BASE + DEVICE_TREE_ROOM) return "The kernel does not fit into the memory.";
        memcpy(to, file + offset, (size_t)n);
    }
    if (!ram_at(entry, 4)) return "The kernel has no place to start.";
    cpu.pc = entry;
    return NULL;
}
const char *emu_start(const struct emu_config *c) {
    config = *c;
    if (!c->ram || (uintptr_t)c->ram & PAGE_LOW || c->ram_size < 2 << 20 || c->ram_size > EMU_MAX_RAM || c->ram_size & 0xfffff) return "This amount of memory is not possible.";
    if (c->disk && (c->disk_size < 512 || c->disk_size > 1u << 30 || c->disk_size % 512)) return "The disk has an impossible size.";
    ram = c->ram;
    ram_size = c->ram_size;
    skipped = last_ns = idle_ns = 0;
    host_was = host_was_at = 0;
    cpu_reset();
    mem_reset();
    gic_reset();
    uart_reset();
    rtc_offset = rtc_match = rtc_mask = rtc_raw = 0;
    fwcfg_reset(c->screen);
    virtio_reset_all(c);
    if (!config.icount) skipped = host_ns();
    if (!fdt_build(ram, DEVICE_TREE_ROOM, c)) return "The command line is too long.";
    return load(c->elf, c->elf_size);
}

static bool stop_asked;
void emu_stop(void) { stop_asked = true; cpu_attention(); }
#define SLICE 50000                         /* instructions between looks at the clock */
enum emu_state emu_run(uint64_t until) {
    static uint64_t ended;                  /* when the host last saw this function return, or had to call it again */
    uint64_t now = host_ns();
    if (!config.icount && ended && now > ended + 1000000000u) skipped += now - ended;
    for (;;) {
        timers_update();
        if (cpu.off) { ended = 0; return cpu.reset ? EMU_RESET : EMU_OFF; }
        if (cpu.irq && !(cpu.daif & PS_I)) cpu_interrupt();
        if (cpu.waiting && cpu.irq) cpu.waiting = false;    /* a masked interrupt ends the waiting too */
        now = host_ns();
        if (cpu.waiting) {
            uint64_t next = timers_next();
            if (config.icount && next < ~0ull / TICK_NS) {  /* time jumps to the next event */
                uint64_t ns = guest_ns();
                if (next * TICK_NS > ns) idle_ns += next * TICK_NS - ns;
                if (now < until) continue;
            }
            ended = emu_wake();
            if (ended == ~0ull || ended < now) ended = now;
            return EMU_IDLE;
        }
        if (now >= until || stop_asked) { stop_asked = false; ended = now; return EMU_BUSY; }
        cpu.filled = cpu.budget = SLICE * 16;
        cpu_loop();
        cpu.taken += (uint64_t)((cpu.filled - cpu.budget) / 16);
        cpu.filled = cpu.budget = 0;
    }
}
