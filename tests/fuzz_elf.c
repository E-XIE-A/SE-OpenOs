/* Host fuzz test for kernel/elf.c (Linux). From the project root, after building the kernel:
 *   gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=all -include string.h -Ikernel tests/fuzz_elf.c kernel/elf.c -o /tmp/fuzz
 *   /tmp/fuzz kernel/user/probe.elf
 */
#include <stdio.h>
#include <stdlib.h>
#include "kernel.h"
int main(int argc, char **argv) {
    static uint8_t orig[1 << 20];
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    size_t size = f ? fread(orig, 1, sizeof orig, f) : 0;
    struct elf_image im;
    if (!elf_parse(orig, size, &im) || im.count != 3) return puts("the unmodified program was rejected"), 1;
    static const uint64_t nasty[] = {0, 1, ~0ul, 1ul << 63, 0x400000, 0x3fc000, 0xfffffff040200000ul, 0x100000000ul, 16384, 0x7fffffff};
    int accepted = 0;
    srand(1);
    for (int i = 0; i < 200000; i++) {
        size_t n = rand() % 8 ? size : rand() % size;       /* the exact size catches overreads */
        uint8_t *m = malloc(n ? n : 1);
        memcpy(m, orig, n);
        for (int e = 1 + rand() % 4; e && n >= 16; e--) {
            size_t at = rand() % (n < 240 ? n : 240);
            if (rand() % 2) m[at] = rand(); else if ((at &= ~7ul) + 8 <= n) memcpy(m + at, &nasty[rand() % 10], 8);
        }
        if (elf_parse(m, n, &im)) {
            accepted++;
            uint64_t end = USER_IMAGE_BASE;
            for (int s = 0; s < im.count; s++) {            /* whatever is accepted must be safe to load */
                struct elf_segment *g = &im.seg[s];
                if (g->va < end || g->va % PAGE_SIZE || g->va + g->memsz > USER_IMAGE_END || g->va + g->memsz < g->va ||
                    g->offset + g->filesz > n || g->filesz > g->memsz || (g->write && g->exec)) return puts("UNSAFE FILE ACCEPTED"), 1;
                end = g->va + g->memsz;
            }
        }
        free(m);
    }
    printf("fuzz: 200000 corrupted programs, %d accepted, all of those safe to load, no memory errors\n", accepted);
}
