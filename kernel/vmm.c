/*
 * Virtual memory with 16 KiB pages. Each half is 36 bits wide:
 *   upper half (TTBR1): the kernel, a linear map of RAM and devices
 *   lower half (TTBR0): the running process, or nothing
 * Level 2 entries cover 32 MiB each and point to level 3 tables. Kernel memory is
 * mapped page by page so any page can become a guard page.
 */
#include "kernel.h"

#define ENTRIES   2048u
#define PTE_VALID 3UL
#define PTE_AF    (1UL << 10)
#define PTE_SH    (3UL << 8)
#define PTE_NG    (1UL << 11)
#define PTE_USER  (1UL << 6)
#define PTE_RO    (1UL << 7)
#define PTE_ATTR(i) ((uint64_t)(i) << 2)
#define PTE_PXN   (1UL << 53)
#define PTE_UXN   (1UL << 54)
#define PTE_ADDR  0x0000ffffffffc000UL
#define TABLE(pa) ((uint64_t *)P2V(pa))

static uint64_t kernel_root[ENTRIES] __attribute__((aligned(16384)));
static uint64_t empty_root[ENTRIES] __attribute__((aligned(16384)));
extern void switch_kernel_root(uint64_t new_root, uint64_t empty);

static uint64_t *lookup(uint64_t *root, uint64_t va) {
    uint64_t l2 = root[va >> 25 & (ENTRIES - 1)];
    return l2 & 1 ? TABLE(l2 & PTE_ADDR) + (va >> PAGE_SHIFT & (ENTRIES - 1)) : NULL;
}
static void flush(uint64_t va) {
    __asm__ volatile("dsb ishst\n tlbi vaae1is, %0\n dsb ish\n isb" :: "r"(va >> 12 & 0xfffffffffffUL) : "memory");
}

/* ---- kernel half ---- */
void vmm_map(uint64_t va, enum vm_kind kind) {
    static const uint64_t bits[] = {
        [VM_CODE]   = PTE_ATTR(1) | PTE_SH | PTE_RO | PTE_UXN,
        [VM_RODATA] = PTE_ATTR(1) | PTE_SH | PTE_RO | PTE_UXN | PTE_PXN,
        [VM_DATA]   = PTE_ATTR(1) | PTE_SH | PTE_UXN | PTE_PXN,
        [VM_DEVICE] = PTE_ATTR(0) | PTE_UXN | PTE_PXN,
    };
    va &= ~PAGE_MASK;
    if (va < KERNEL_BASE) panic("0x%lx is not a kernel address", va);
    uint64_t *pte = lookup(kernel_root, va);
    if (!pte) {
        uint64_t table = pmm_alloc();
        if (!table) panic("out of memory for kernel page tables");
        __asm__ volatile("dsb ishst");
        kernel_root[va >> 25 & (ENTRIES - 1)] = table | PTE_VALID;
        pte = lookup(kernel_root, va);
    }
    if (*pte & 1) {                         /* break before make */
        if (kind == VM_DEVICE) panic("device page 0x%lx is mapped already", va);    /* its driver would lose it for a moment */
        *pte = 0;
        flush(va);
    }
    *pte = V2P(va) | PTE_VALID | PTE_AF | bits[kind];
    flush(va);
}
void vmm_unmap(uint64_t va) {
    uint64_t *pte = va >= KERNEL_BASE ? lookup(kernel_root, va) : NULL;
    if (pte) { *pte = 0; flush(va); }
}
bool vmm_mapped(uint64_t va) {
    uint64_t *pte = va >= KERNEL_BASE ? lookup(kernel_root, va) : NULL;
    return pte && (*pte & 1);
}

static void map_span(uint64_t start, uint64_t end, enum vm_kind kind) {
    for (uint64_t a = start; a < end; a += PAGE_SIZE) vmm_map(a, kind);
}
#define ADDR(sym) ((uint64_t)(uintptr_t)(sym))

void vmm_init(uint64_t ram_base, uint64_t ram_size) {
    map_span(P2V(ram_base), ADDR(__kernel_start), VM_RODATA);       /* device tree */
    map_span(ADDR(__kernel_start), ADDR(__text_end), VM_CODE);
    map_span(ADDR(__rodata_start), ADDR(__rodata_end), VM_RODATA);
    map_span(ADDR(__data_start), P2V(ram_base + ram_size), VM_DATA);
    vmm_unmap(ADDR(__boot_guard));
    vmm_unmap(ADDR(__fault_guard));
    vmm_map(UART_BASE, VM_DEVICE);
    vmm_map(RTC_BASE, VM_DEVICE);
    vmm_map(GICD_BASE, VM_DEVICE);
    vmm_map(GICC_BASE, VM_DEVICE);
    __asm__ volatile("dsb ish");
    switch_kernel_root(V2P(kernel_root), V2P(empty_root));
    uvm_activate(uvm_none());
    write_sysreg(sctlr_el1, read_sysreg(sctlr_el1) | 1UL << 19);    /* WXN: writable is never executable */
    isb();
    __asm__ volatile("tlbi vmalle1\n dsb nsh\n isb" ::: "memory");
    if (read_sysreg(id_aa64mmfr1_el1) >> 20 & 0xf)
        __asm__ volatile(".inst 0xd500419f");                       /* PAN: kernel cannot touch user pages */
}

/* ---- user half ---- */
uint64_t uvm_none(void) { return V2P(empty_root); }
void uvm_activate(uint64_t ttbr0) {
    write_sysreg(ttbr0_el1, ttbr0);
    isb();
}
uint64_t uvm_create(void) { return pmm_alloc(); }

int uvm_map(uint64_t root, uint64_t va, uint64_t pa, enum vm_kind kind, size_t *tables) {
    if (va >> 36 || (va & PAGE_MASK)) return E_INVAL;
    uint64_t bits = PTE_ATTR(1) | PTE_SH | PTE_NG | PTE_USER | PTE_PXN;
    switch (kind) {
    case VM_CODE:   bits |= PTE_RO; break;
    case VM_RODATA: bits |= PTE_RO | PTE_UXN; break;
    case VM_DATA:   bits |= PTE_UXN; break;
    default: return E_INVAL;
    }
    uint64_t *pte = lookup(TABLE(root), va);
    if (!pte) {
        uint64_t table = pmm_alloc();
        if (!table) return E_NOMEM;
        ++*tables;
        __asm__ volatile("dsb ishst");
        TABLE(root)[va >> 25] = table | PTE_VALID;
        pte = lookup(TABLE(root), va);
    }
    if (*pte & 1) return E_INVAL;
    *pte = pa | PTE_VALID | PTE_AF | bits;
    __asm__ volatile("dsb ishst\n isb");
    return 0;
}
uint64_t uvm_unmap(uint64_t root, uint64_t va) {
    uint64_t *pte = va >> 36 ? NULL : lookup(TABLE(root), va);
    if (!pte || !(*pte & 1)) return 0;
    uint64_t pa = *pte & PTE_ADDR;
    *pte = 0;
    flush(va);
    return pa;
}
uint64_t uvm_entry(uint64_t root, uint64_t va) { return *lookup(TABLE(root), va); }
bool uvm_lookup(uint64_t root, uint64_t va, bool write, uint64_t *pa) {
    uint64_t *pte = va >> 36 ? NULL : lookup(TABLE(root), va);
    if (!pte || !(*pte & 1) || !(*pte & PTE_USER) || (write && (*pte & PTE_RO))) return false;
    *pa = (*pte & PTE_ADDR) | (va & PAGE_MASK);
    return true;
}
/* The caller has already stopped using this address space. */
void uvm_destroy(uint64_t root, uint64_t asid) {
    __asm__ volatile("dsb ish\n tlbi aside1is, %0\n dsb ish\n isb" :: "r"(asid << 48) : "memory");
    for (unsigned i = 0; i < ENTRIES; i++) {
        uint64_t l2 = TABLE(root)[i];
        if (!(l2 & 1)) continue;
        uint64_t *l3 = TABLE(l2 & PTE_ADDR);
        for (unsigned j = 0; j < ENTRIES; j++)
            if ((l3[j] & 1) && pmm_free(l3[j] & PTE_ADDR) != PMM_OK) panic("user page freed twice");
        if (pmm_free(l2 & PTE_ADDR) != PMM_OK) panic("user page table freed twice");
    }
    if (pmm_free(root) != PMM_OK) panic("user root table freed twice");
}

/* The kernel never follows a user pointer. It looks the page up in that process's
 * tables, checks user permission, and copies through the kernel's own mapping. */
static bool copy(uint64_t root, uint64_t user, uint8_t *kernel, size_t n, bool to_user) {
    while (n) {
        uint64_t pa;
        if (!uvm_lookup(root, user, to_user, &pa)) return false;
        size_t part = PAGE_SIZE - (user & PAGE_MASK);
        if (part > n) part = n;
        if (to_user) memcpy((void *)P2V(pa), kernel, part); else memcpy(kernel, (void *)P2V(pa), part);
        user += part;
        kernel += part;
        n -= part;
    }
    return true;
}
bool uvm_copy_in(uint64_t root, void *dst, uint64_t src, size_t n) { return copy(root, src, dst, n, false); }
bool uvm_copy_out(uint64_t root, uint64_t dst, const void *src, size_t n) {
    return copy(root, dst, (uint8_t *)(uintptr_t)src, n, true);
}
void sync_icache(uint64_t va, size_t n) {
    for (uint64_t a = va & ~15UL; a < va + n; a += 16) __asm__ volatile("dc cvau, %0" :: "r"(a));
    __asm__ volatile("dsb ish\n ic iallu\n dsb ish\n isb");
}
