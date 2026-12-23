/* Minimal, bounds-checked flattened device tree reader: RAM size and boot arguments. */
#include "kernel.h"

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static uint64_t cells(const uint8_t *p, uint32_t n) {
    uint64_t v = 0;
    while (n--) { v = v << 32 | be32(p); p += 4; }
    return v;
}
static bool starts(const char *s, const char *prefix) {
    while (*prefix) if (*s++ != *prefix++) return false;
    return true;
}
/* Length of a NUL-terminated string that must end before `end`, or -1. */
static long bounded_len(const uint8_t *s, const uint8_t *end) {
    for (const uint8_t *p = s; p < end; p++) if (!*p) return p - s;
    return -1;
}

bool fdt_read(uint64_t dtb, struct boot_info *out) {
    const uint8_t *base = (const uint8_t *)(uintptr_t)dtb;
    if (be32(base) != 0xd00dfeed) return false;
    uint32_t total = be32(base + 4), off_struct = be32(base + 8), off_str = be32(base + 12);
    if (total < 40 || total > 0x200000 || off_struct >= total || off_str >= total) return false;

    const uint8_t *p = base + off_struct, *end = base + total;
    uint32_t addr_cells = 2, size_cells = 1;
    int depth = 0;
    bool in_memory = false, in_chosen = false, found = false;
    memset(out, 0, sizeof *out);

    while (p + 4 <= end) {
        uint32_t token = be32(p);
        p += 4;
        if (token == 1) {                   /* begin node */
            long len = bounded_len(p, end);
            if (len < 0) return false;
            depth++;
            if (depth == 2) {
                in_memory = starts((const char *)p, "memory");
                in_chosen = streq((const char *)p, "chosen");
            }
            p += ((size_t)len + 4) & ~3UL;
        } else if (token == 2) {            /* end node */
            if (depth-- == 2) in_memory = in_chosen = false;
        } else if (token == 3) {            /* property */
            if (p + 8 > end) return false;
            uint32_t len = be32(p), name_off = be32(p + 4);
            const uint8_t *val = p + 8, *name = base + off_str + name_off;
            if (len > (size_t)(end - val) || name_off >= total - off_str) return false;
            if (bounded_len(name, end) < 0) return false;
            const char *n = (const char *)name;
            if (depth == 1 && len == 4 && streq(n, "#address-cells")) addr_cells = be32(val);
            if (depth == 1 && len == 4 && streq(n, "#size-cells")) size_cells = be32(val);
            if (addr_cells > 2 || size_cells > 2) return false;
            if (depth == 2 && in_memory && !found && streq(n, "reg") &&
                len >= 4 * (addr_cells + size_cells)) {
                out->ram_base = cells(val, addr_cells);
                out->ram_size = cells(val + 4 * addr_cells, size_cells);
                found = true;
            }
            if (depth == 2 && in_chosen && streq(n, "bootargs")) {
                uint32_t keep = len < sizeof out->bootargs - 1 ? len : sizeof out->bootargs - 1;
                memcpy(out->bootargs, val, keep);
            }
            p = val + (((size_t)len + 3) & ~3UL);
        } else if (token == 9) {
            return found;
        } else if (token != 4) {
            return false;
        }
    }
    return false;
}
