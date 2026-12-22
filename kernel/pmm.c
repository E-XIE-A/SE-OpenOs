/* Physical page allocator: one bit per 16 KiB page, next-fit search. */
#include "kernel.h"

#define MAX_PAGES (1UL << 18)               /* 4 GiB of 16 KiB pages */
static uint64_t used[MAX_PAGES / 64];
static uint64_t base_pa, first_free_pa;
static size_t npages, nfree, hint;
int64_t pmm_fail_after = -1;

static bool is_used(size_t i) { return used[i / 64] >> (i % 64) & 1; }
static void set_used(size_t i, bool on) {
    uint64_t bit = 1UL << (i % 64);
    if (on) used[i / 64] |= bit; else used[i / 64] &= ~bit;
}

void pmm_init(uint64_t base, uint64_t size, uint64_t reserved_end) {
    base_pa = base;
    npages = size / PAGE_SIZE;
    if (npages > MAX_PAGES) npages = MAX_PAGES;
    first_free_pa = (reserved_end + PAGE_MASK) & ~PAGE_MASK;
    size_t reserved = (first_free_pa - base) / PAGE_SIZE;
    if (reserved >= npages) panic("not enough RAM for the kernel");
    for (size_t i = 0; i < reserved; i++) set_used(i, true);
    nfree = npages - reserved;
    hint = reserved;
}

uint64_t pmm_alloc_contig(size_t want) {
    uint64_t pa = 0, flags = irq_save();
    if (pmm_fail_after == 0) want = 0;      /* simulated shortage */
    else if (pmm_fail_after > 0) pmm_fail_after--;
    if (want && want <= nfree) {
        for (int pass = 0; pass < 2 && !pa; pass++) {
            size_t run = 0;
            for (size_t i = pass ? 0 : hint; i < npages; i++) {
                run = is_used(i) ? 0 : run + 1;
                if (run == want) {
                    size_t start = i + 1 - want;
                    for (size_t j = start; j <= i; j++) set_used(j, true);
                    nfree -= want;
                    hint = i + 1;
                    pa = base_pa + start * PAGE_SIZE;
                    break;
                }
            }
        }
    }
    irq_restore(flags);
    if (pa) memset((void *)P2V(pa), 0, want * PAGE_SIZE);
    return pa;
}
uint64_t pmm_alloc(void) { return pmm_alloc_contig(1); }

enum pmm_status pmm_free(uint64_t pa) {
    if ((pa & PAGE_MASK) || pa < base_pa || pa >= base_pa + npages * PAGE_SIZE) return PMM_BAD_ADDRESS;
    if (pa < first_free_pa) return PMM_RESERVED;
    size_t i = (pa - base_pa) / PAGE_SIZE;
    enum pmm_status status = PMM_DOUBLE_FREE;
    uint64_t flags = irq_save();
    if (is_used(i)) { set_used(i, false); nfree++; status = PMM_OK; }
    irq_restore(flags);
    return status;
}
size_t pmm_total(void) { return npages; }
size_t pmm_free_count(void) { return nfree; }
