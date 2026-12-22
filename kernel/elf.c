/* Strict, bounds-checked parser for user program files. It maps nothing itself. */
#include "kernel.h"

static uint64_t get(const uint8_t *p, int n) {
    uint64_t v = 0;
    while (n--) v = v << 8 | p[n];
    return v;
}
bool elf_parse(const uint8_t *f, size_t size, struct elf_image *out) {
    memset(out, 0, sizeof *out);
    if (size < 64 || get(f, 4) != 0x464c457f || f[4] != 2 || f[5] != 1) return false;
    if (get(f + 16, 2) != 2 || get(f + 18, 2) != 183) return false;     /* static AArch64 program */
    uint64_t entry = get(f + 24, 8), phoff = get(f + 32, 8), phnum = get(f + 56, 2);
    if (get(f + 54, 2) != 56 || phnum > 16 || phoff > size || phnum * 56 > size - phoff) return false;

    bool entry_ok = false;
    uint64_t last_end = USER_IMAGE_BASE;
    for (uint64_t i = 0; i < phnum; i++) {
        const uint8_t *p = f + phoff + i * 56;
        if (get(p, 4) != 1) continue;                                   /* PT_LOAD only */
        struct elf_segment s = { .va = get(p + 16, 8), .offset = get(p + 8, 8), .filesz = get(p + 32, 8),
                                 .memsz = get(p + 40, 8), .write = f[phoff + i * 56 + 4] & 2, .exec = f[phoff + i * 56 + 4] & 1 };
        if (!s.memsz) continue;
        if (out->count == ELF_MAX_SEGMENTS || (s.write && s.exec)) return false;
        if (s.filesz > s.memsz || s.offset > size || s.filesz > size - s.offset) return false;
        /* Page aligned, in order and never sharing a page. */
        if ((s.va & PAGE_MASK) || s.va < last_end || s.va >= USER_IMAGE_END || s.memsz > USER_IMAGE_END - s.va) return false;
        last_end = (s.va + s.memsz + PAGE_MASK) & ~PAGE_MASK;
        if (s.exec && !(entry & 3) && entry >= s.va && entry - s.va < s.filesz) entry_ok = true;
        out->seg[out->count++] = s;
    }
    out->entry = entry;
    return entry_ok;
}
