/* Memory: page tables, the two software TLBs, decoded pages, and accesses that miss the TLB.
 * Every host pointer to guest memory is made here, after a check that it lies inside the RAM. */
#include "cpu.h"

uint8_t *ram;
uint64_t ram_size;
struct tlb_entry tlb[2][TLB_SIZE];
struct code_entry code_tlb[2][CODE_TLB];
uint8_t ram_touched[EMU_MAX_RAM >> PAGE_SHIFT];
#define CODES 96u                           /* decoded pages, 64 KiB each */
static struct code codes[CODES];
static uint16_t code_of[EMU_MAX_RAM >> PAGE_SHIFT];     /* number of the decoded page plus 1 */
static uint32_t code_next;
static bool tlb_pan;                        /* the state of PAN that the EL1 entries were made with */

uint8_t *ram_at(uint64_t pa, uint64_t n) {
    uint64_t at = pa - RAM_BASE;
    return at < ram_size && n <= ram_size - at ? ram + at : NULL;
}

/* ---- decoded pages ---- */
static void code_drop(uint32_t page) {
    struct code *c = &codes[code_of[page] - 1];
    code_of[page] = 0;
    c->page = ~0u;
    for (int el = 0; el < 2; el++) for (unsigned i = 0; i < CODE_TLB; i++) if (code_tlb[el][i].code == c) code_tlb[el][i].tag = TLB_NONE;
    if (cpu.page == c) cpu_attention();     /* it may go on until the next jump, as on a real processor */
}
void code_flush(void) {
    for (unsigned i = 0; i < CODES; i++) if (codes[i].page != ~0u) code_drop(codes[i].page);
}
static struct code *code_for(uint32_t page) {
    uint32_t key = code_key();
    if (code_of[page]) {
        struct code *c = &codes[code_of[page] - 1];
        if (c->key == key) return c;
        code_drop(page);
    }
    struct code *c = &codes[code_next];
    if (c == cpu.page) { code_next = (code_next + 1) % CODES; c = &codes[code_next]; }
    code_next = (code_next + 1) % CODES;
    if (c->page != ~0u) code_drop(c->page);
    memset(c, 0, sizeof *c);                /* nothing is decoded yet */
    c->insn[PAGE_INSNS].op = 1;             /* PAGE_END */
    c->page = page;
    c->key = key;
    code_of[page] = (uint16_t)(c - codes + 1);
    /* From now on a write to this page must come here first. */
    uintptr_t host = (uintptr_t)ram + ((uintptr_t)page << PAGE_SHIFT);
    for (int el = 0; el < 2; el++) for (unsigned i = 0; i < TLB_SIZE; i++)
        if (tlb[el][i].write != TLB_NONE && (uintptr_t)tlb[el][i].write + tlb[el][i].add == host) tlb[el][i].write = TLB_NONE;
    return c;
}
void ram_changed(uint64_t pa, uint64_t n) {
    if (!n || !ram_at(pa, n)) return;
    for (uint64_t p = (pa - RAM_BASE) >> PAGE_SHIFT; p <= (pa - RAM_BASE + n - 1) >> PAGE_SHIFT; p++) {
        ram_touched[p] = 1;
        if (code_of[p]) code_drop((uint32_t)p);
    }
}

/* ---- the TLBs ---- */
static void clear(struct tlb_entry *e) { e->read = e->write = TLB_NONE; }
void tlb_flush(void) {
    for (int el = 0; el < 2; el++) {
        for (unsigned i = 0; i < TLB_SIZE; i++) clear(&tlb[el][i]);
        for (unsigned i = 0; i < CODE_TLB; i++) code_tlb[el][i].tag = TLB_NONE;
    }
}
void tlb_flush_low(void) {
    for (unsigned i = 0; i < TLB_SIZE; i++) {
        clear(&tlb[0][i]);
        if (!((tlb[1][i].read | tlb[1][i].write) >> 55 & 1)) clear(&tlb[1][i]);
    }
    for (int el = 0; el < 2; el++) for (unsigned i = 0; i < CODE_TLB; i++)
        if (!(code_tlb[el][i].tag >> 55 & 1)) code_tlb[el][i].tag = TLB_NONE;
}
void tlb_flush_page(uint64_t va) {          /* whatever has its place, so tagged pointers are covered as well */
    for (int el = 0; el < 2; el++) {
        clear(&tlb[el][va >> PAGE_SHIFT & (TLB_SIZE - 1)]);
        code_tlb[el][va >> PAGE_SHIFT & (CODE_TLB - 1)].tag = TLB_NONE;
    }
}
void tlb_check_pan(void) {
    if (!cpu.el || cpu.pan == tlb_pan) return;
    tlb_pan = cpu.pan;
    for (unsigned i = 0; i < TLB_SIZE; i++) clear(&tlb[1][i]);
}
void picture_track(uint64_t pa, uint64_t n) {
    if (!n || !ram_at(pa, n)) return;
    uintptr_t from = (uintptr_t)ram + (uintptr_t)(pa - RAM_BASE), end = from + (uintptr_t)n;
    for (int el = 0; el < 2; el++) for (unsigned i = 0; i < TLB_SIZE; i++) {
        struct tlb_entry *e = &tlb[el][i];
        uintptr_t host = (uintptr_t)e->write + e->add;
        if (e->write != TLB_NONE && host + PAGE_SIZE > from && host < end) e->write = TLB_NONE;
    }
}
void mem_reset(void) {
    memset(code_of, 0, sizeof code_of);
    memset(ram_touched, 1, sizeof ram_touched);
    memset(code_tlb, 0, sizeof code_tlb);
    memset(tlb, 0, sizeof tlb);
    for (unsigned i = 0; i < CODES; i++) codes[i].page = ~0u;
    code_next = 0;
    tlb_pan = false;
    tlb_flush();
}

/* ---- page tables ---- */
#define FS_SIZE        (FAULT | 0x00)
#define FS_TRANSLATION (FAULT | 0x04)
#define FS_ACCESS_FLAG (FAULT | 0x08)
#define FS_PERMISSION  (FAULT | 0x0c)
#define FS_EXTERNAL    (FAULT | 0x10)
#define FS_WALK        (FAULT | 0x14)
static uint64_t ones(unsigned n) { return n >= 64 ? ~0ull : (1ull << n) - 1; }

int mem_translate(uint64_t va, enum access how, unsigned el, bool pan, struct place *out) {
    static const uint8_t sizes[8] = { 32, 36, 40, 42, 44, 48, 48, 48 };
    bool high = va >> 55 & 1;
    if (cpu.tcr >> (high ? 38 : 37) & 1) va = (uint64_t)((int64_t)(va << 8) >> 8);      /* the top byte is ignored */
    *out = (struct place){ .pa = va, .device = how != ACCESS_EXEC, .memory = how == ACCESS_EXEC ? 0xff : 0, .shared = true };
    if (!(cpu.sctlr & 1)) return va >> 40 ? FS_SIZE : 0;
    unsigned small = (unsigned)(cpu.tcr >> (high ? 16 : 0) & 63);
    if (small > 39) small = 39;
    if (small < 16) small = 16;
    unsigned bits = 64 - small, level = bits <= 25 ? 3 : bits <= 36 ? 2 : bits <= 47 ? 1 : 0;
    if ((int64_t)va >> bits != (high ? -1 : 0)) return FS_TRANSLATION;
    if (cpu.tcr >> (high ? 23 : 7) & 1) return FS_TRANSLATION;
    unsigned shift = PAGE_SHIFT + 11 * (3 - level), first = bits - shift, limit = sizes[cpu.tcr >> 32 & 7];
    if (limit > 40) limit = 40;                             /* what ID_AA64MMFR0_EL1 says */
    uint64_t table = cpu.ttbr[high] & 0xfffffffffffeull & ~ones(first + 3), d;
    bool no_user = false, read_only = false, uxn = false, pxn = false;
    if (table >> limit) return FS_SIZE;
    for (;; level++, shift -= 11, first = 11) {
        const uint8_t *entry = ram_at(table + (va >> shift & ones(first)) * 8, 8);
        if (!entry) return FS_WALK | (int)level;
        d = *(const g64 *)entry;
        if (!(d & 1)) return FS_TRANSLATION | (int)level;
        if (level == 3 || !(d & 2)) break;
        table = d & 0xffffffffc000ull;
        if (table >> limit) return FS_SIZE | (int)level;
        no_user |= d >> 61 & 1;
        read_only |= d >> 62 & 1;
        uxn |= d >> 60 & 1;
        pxn |= d >> 59 & 1;
    }
    if (level == 3 ? !(d & 2) : level != 2) return FS_TRANSLATION | (int)level;     /* only 16 KiB pages and 32 MiB blocks */
    uint64_t pa = (d & 0xffffffffc000ull & ~ones(shift)) | (va & ones(shift));
    if (pa >> limit) return FS_SIZE | (int)level;
    if (!(d >> 10 & 1)) return FS_ACCESS_FLAG | (int)level;

    bool user = (d >> 6 & 1) && !no_user, write = !(d >> 7 & 1) && !read_only, wxn = cpu.sctlr >> 19 & 1, ok;
    uxn |= d >> 54 & 1;
    pxn |= d >> 53 & 1;
    if (el == 0) ok = how == ACCESS_READ ? user : how == ACCESS_WRITE ? user && write : !uxn && !(wxn && user && write);
    else ok = how == ACCESS_READ ? !(user && pan) : how == ACCESS_WRITE ? write && !(user && pan) : !pxn && !(user && write) && !(wxn && write);
    if (!ok) return FS_PERMISSION | (int)level;
    out->pa = pa;
    out->memory = (uint8_t)(cpu.mair >> (d >> 2 & 7) * 8);
    out->device = !(out->memory & 0xf0);
    out->shared = d >> 8 & 3;
    return 0;
}

/* ---- accesses that missed the TLB ---- */
bool mem_fault(uint64_t va, enum access how, int status) {
    cpu.exc.esr = ESR(EC_DATA + cpu.el, (how == ACCESS_WRITE) << 6 | (status & 0x3f));
    cpu.exc.far = va;
    cpu.exc.has_far = true;
    return false;
}
static bool find(uint64_t va, unsigned n, enum access how, unsigned el, bool aligned, struct place *p) {
    bool odd = va & (n - 1);
    if (odd && (aligned || (cpu.sctlr & 2))) return mem_fault(va, how, FS_ALIGNMENT);
    int status = mem_translate(va, how, el, cpu.pan && el, p);
    if (status) return mem_fault(va, how, status);
    if (odd && p->device) return mem_fault(va, how, FS_ALIGNMENT);
    return true;
}
bool mem_check(uint64_t va, unsigned size, enum access how, unsigned el, bool aligned, uint64_t *pa) {
    struct place p;
    if (!find(va, 1u << size, how, el, aligned, &p)) return false;
    *pa = p.pa;
    return ram_at(p.pa, 1u << size) || mem_fault(va, how, FS_EXTERNAL);    /* exclusive and atomic ones do not work on devices */
}
static void remember(uint64_t va, unsigned el, const uint8_t *host, bool write) {
    if (el != cpu.el || (cpu.sctlr & 2)) return;            /* with alignment checks nothing is direct */
    struct tlb_entry *e = &tlb[el][va >> PAGE_SHIFT & (TLB_SIZE - 1)];
    uint64_t tag = va & PAGE_TAG;
    if (e->read != tag && e->write != tag) clear(e);
    e->add = ((uintptr_t)host & ~(uintptr_t)PAGE_LOW) - (uintptr_t)tag;
    if (write) e->write = tag; else e->read = tag;
}

bool mem_load_as(uint64_t va, unsigned size, unsigned el, bool aligned) {
    unsigned n = 1u << size;
    struct place p;
    if (!find(va, n, ACCESS_READ, el, aligned, &p)) return false;
    if ((va & PAGE_LOW) + n > PAGE_SIZE) {                  /* over the end of a page */
        uint64_t v = 0;
        for (unsigned i = 0; i < n; i++) {
            if (!mem_load_as(va + i, 0, el, false)) return false;
            v |= cpu.tmp << 8 * i;
        }
        cpu.tmp = v;
        return true;
    }
    const uint8_t *host = ram_at(p.pa, n);
    if (!host) return device_read(p.pa, n, &cpu.tmp) || mem_fault(va, ACCESS_READ, FS_EXTERNAL);
    if (!p.device) remember(va, el, host, false);           /* device memory keeps its alignment check */
    cpu.tmp = size == 0 ? *host : size == 1 ? *(const g16 *)host : size == 2 ? *(const g32 *)host : *(const g64 *)host;
    return true;
}
bool mem_store_as(uint64_t va, unsigned size, uint64_t value, unsigned el, bool aligned) {
    unsigned n = 1u << size;
    struct place p;
    if (!find(va, n, ACCESS_WRITE, el, aligned, &p)) return false;
    if ((va & PAGE_LOW) + n > PAGE_SIZE) {                  /* both pages must allow it before anything is written */
        struct place second;
        if (!find((va | PAGE_LOW) + 1, 1, ACCESS_WRITE, el, false, &second)) return false;
        for (unsigned i = 0; i < n; i++) if (!mem_store_as(va + i, 0, value >> 8 * i, el, false)) return false;
        return true;
    }
    uint8_t *host = ram_at(p.pa, n);
    if (!host) {
        if (size < 3) value &= ones(8 * n);
        return device_write(p.pa, n, value) || mem_fault(va, ACCESS_WRITE, FS_EXTERNAL);
    }
    ram_changed(p.pa, n);
    if (!p.device) remember(va, el, host, true);
    if (size == 0) *host = (uint8_t)value;
    else if (size == 1) *(g16 *)host = (uint16_t)value;
    else if (size == 2) *(g32 *)host = (uint32_t)value;
    else *(g64 *)host = value;
    return true;
}
bool mem_load(uint64_t va, unsigned size) { return mem_load_as(va, size, cpu.el, false); }
bool mem_store(uint64_t va, unsigned size, uint64_t value) { return mem_store_as(va, size, value, cpu.el, false); }

struct code *mem_code(uint64_t va) {
    struct place p;
    if (cpu.tcr >> (va >> 55 & 1 ? 38 : 37) & 1) cpu.pc = va = (uint64_t)((int64_t)(va << 8) >> 8);
    cpu.exc.far = va;
    cpu.exc.has_far = true;
    if (va & 3) { cpu.exc.esr = ESR(EC_PC, 0); return NULL; }
    int status = mem_translate(va, ACCESS_EXEC, cpu.el, false, &p);
    if (!status && !ram_at(p.pa & PAGE_TAG, PAGE_SIZE)) status = FS_EXTERNAL;
    if (status) { cpu.exc.esr = ESR(EC_FETCH + cpu.el, status & 0x3f); return NULL; }
    struct code *c = code_for((uint32_t)((p.pa - RAM_BASE) >> PAGE_SHIFT));
    code_tlb[cpu.el][va >> PAGE_SHIFT & (CODE_TLB - 1)] = (struct code_entry){ va & PAGE_TAG, c };
    return c;
}
