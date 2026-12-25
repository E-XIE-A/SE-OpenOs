/* Runs every slot of words.S on random and extreme values and prints one checksum for each group.
 * The same program runs in QEMU and in our emulator; both must print the same. */
#include <stdint.h>
#include <stddef.h>

struct state { uint64_t x[18], sp, nzcv, esr, far, elr, spsr; };
struct group { const uint32_t *slot; uint64_t count, memory; const char *name; };
extern const struct group groups[];
extern void run(const uint32_t *slot, struct state *s), mmu_on(uint64_t root);
extern uint64_t probe(uint64_t address, int how, struct state *s), as_user(uint64_t entry, uint64_t x0, struct state *s);
extern uint32_t user_code[];
#define SLOT 12
#define ROUNDS 14
#define DATA ((uint8_t *)0x42000000)        /* its own 32 MiB block, open to programs */
#define TRY  0x44000000ul                   /* pages with all kinds of rights */

static void putc(char c) { *(volatile uint32_t *)0x09000000 = (uint8_t)c; }
static void puts(const char *s) { while (*s) putc(*s++); }
static void hex(uint64_t v) { for (int i = 60; i >= 0; i -= 4) putc("0123456789abcdef"[v >> i & 15]); }
static void number(uint64_t v) { if (v >= 10) number(v / 10); putc((char)('0' + v % 10)); }

static uint64_t seed = 88172645463325252ul;
static uint64_t next(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static uint64_t hash;
static void add(uint64_t v) { hash = (hash ^ v) * 0x9e3779b97f4a7c15ul; hash ^= hash >> 29; }

static uint64_t value(void) {
    static const uint64_t edges[] = { 0, 1, 2, 3, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7ffffffful, 0x80000000ul, 0xfffffffful, 0x100000000ul,
        0x7ffffffffffffffful, 0x8000000000000000ul, ~0ul, ~1ul, 0x5555555555555555ul, 0xaaaaaaaaaaaaaaaaul, 31, 32, 33, 63, 64, 65, 0xffffffff80000000ul, 0x0123456789abcdeful };
    uint64_t r = next();
    switch (r & 7) {
    case 0: case 1: case 2: return edges[(r >> 8) % (sizeof edges / sizeof *edges)];
    case 3: return r >> 32;
    case 4: return ~(r >> 40);
    default: return next();
    }
}
static void test(const struct group *g, int show) {
    struct state s;
    hash = 1;
    for (uint64_t n = 0; n < g->count; n++) {
        const uint32_t *slot = g->slot + n * SLOT;
        for (int round = 0; round < ROUNDS; round++) {
            for (int i = 0; i < 18; i++) s.x[i] = value();
            s.sp = value() & ~15ul;
            s.nzcv = next() & 0xf0000000;
            s.esr = s.far = 0;
            s.x[17] = 0;
            if (g->memory) {
                for (int i = 10; i < 14; i++) {
                    uint64_t r = next();        /* aligned, or not; sometimes next to the end of a page */
                    s.x[i] = (uint64_t)DATA + 0x10000 + (r & 1 ? r >> 8 & 0x3ff0 : r & 2 ? r >> 8 & 0x3fff : 0x4000 - (r >> 8 & 0x1f));
                }
                s.sp = (uint64_t)DATA + 0x10000 + (next() & 0x3ff0);
                for (int i = 14; i < 16; i++) { uint64_t r = next(); s.x[i] = r & 1 ? (uint64_t)((int64_t)(r >> 8 & 0xff) - 128) : (r >> 8 & 0xff) | (r & 2 ? r >> 32 << 32 : 0); }
            }
            run(slot, &s);
            for (int i = 0; i < 18; i++) add(s.x[i]);
            add(s.sp); add(s.nzcv); add(s.esr); add(s.esr >> 26 ? s.far : 0);
            if (show) {
                hex(slot[0]); putc(' '); hex(s.esr); putc(' '); hex(s.esr ? s.far : 0); putc(' '); hex(s.nzcv);
                for (int i = 0; i < 18; i++) { putc(' '); hex(s.x[i]); }
                putc(' '); hex(s.sp); putc('\n');
            }
        }
        if (g->memory && n % 8 == 7) for (uint64_t *p = (uint64_t *)(DATA + 0xc000); p < (uint64_t *)(DATA + 0x20000); p++) add(*p);
    }
    puts(g->name); puts(": "); number(g->count); puts(" slots, checksum "); hex(hash); putc('\n');
}

/* ---- page tables: every combination of rights, seen from EL1 and EL0, with and without PAN and WXN ---- */
static uint64_t root[2048] __attribute__((aligned(16384))), pages[2048] __attribute__((aligned(16384)));
#define sysreg(r) ({ uint64_t v_; __asm__ volatile("mrs %0, " #r : "=r"(v_)); v_; })
#define set_sysreg(r, v) __asm__ volatile("msr " #r ", %0\n isb" :: "r"((uint64_t)(v)))
static void flush(void) { __asm__ volatile("dsb ishst\n tlbi vmalle1\n dsb ish\n isb"); }

static void rights(void) {
    struct state s = { 0 };
    hash = 1;
    uint32_t *code = (uint32_t *)(DATA + 0x100000);
    for (unsigned way = 0; way < 4; way++) {                    /* 1: WXN, 2: limits in the table entry */
        set_sysreg(sctlr_el1, (sysreg(sctlr_el1) & ~(1ul << 19)) | (uint64_t)(way & 1) << 19);
        for (unsigned limit = 0; limit < (way & 2 ? 16 : 1); limit++) {
            root[TRY >> 25] = (uint64_t)pages | 3 | (uint64_t)limit << 59;
            for (unsigned r = 0; r < 64; r++) {                 /* AP, PXN, UXN, AF, valid or the other way of not being so */
                uint64_t entry = (uint64_t)code | 3 << 8 | 1 << 2 | 3;
                entry |= (uint64_t)(r & 3) << 6 | (uint64_t)(r >> 2 & 3) << 53 | (r & 16 ? 0 : 1 << 10);
                if (r & 32) entry &= r & 1 ? ~1ul : ~2ul;
                pages[r] = entry;
            }
            flush();
            for (unsigned r = 0; r < 64; r++) for (int pan = 0; pan < 2; pan++) {
                uint64_t va = TRY + r * 16384 + 8 * r;
                if (pan) __asm__ volatile("msr pan, #1"); else __asm__ volatile("msr pan, #0");
                for (int how = 0; how < 5; how++) {
                    if (how == 2) { code[2 * r] = 0xd61f02a0; __asm__ volatile("dsb sy\n ic iallu\n dsb sy\n isb"); }
                    probe(va, how, &s);
                    add(s.esr); add(s.esr ? s.far : 0);
                }
            }
            __asm__ volatile("msr pan, #0");
        }
        root[TRY >> 25] = (uint64_t)pages | 3;
    }
    set_sysreg(sctlr_el1, sysreg(sctlr_el1) & ~(1ul << 19));
    puts("rights: checksum "); hex(hash); putc('\n');

    hash = 1;                                                   /* addresses that lead nowhere, seen by AT as well */
    static const uint64_t odd[] = { 0, 0x46000000, 0x1000000000, 0xfffffff000000000, 0xffffffefffffffff, 0x44800000, 0x7fffffffffffffff, 0x0000800000000000, 0xfffffff044000008 };
    for (unsigned i = 0; i < sizeof odd / sizeof *odd; i++) {
        for (int how = 0; how < 5; how++) { probe(odd[i], how, &s); add(s.esr); add(s.far); }
        __asm__ volatile("at s1e1r, %0\n isb" :: "r"(odd[i])); add(sysreg(par_el1) & 0x7f);
        __asm__ volatile("at s1e0w, %0\n isb" :: "r"(odd[i])); add(sysreg(par_el1) & 0x7f);
    }
    for (unsigned r = 0; r < 64; r++) {
        uint64_t va = TRY + r * 16384;
        __asm__ volatile("at s1e1r, %0\n isb" :: "r"(va)); add(sysreg(par_el1) & 1 ? sysreg(par_el1) & 0x7f : sysreg(par_el1) & 0xfffffffff000);
        __asm__ volatile("at s1e1w, %0\n isb" :: "r"(va)); add(sysreg(par_el1) & 1 ? sysreg(par_el1) & 0x7f : sysreg(par_el1) & 0xfffffffff000);
        __asm__ volatile("at s1e0r, %0\n isb" :: "r"(va)); add(sysreg(par_el1) & 1 ? sysreg(par_el1) & 0x7f : sysreg(par_el1) & 0xfffffffff000);
        __asm__ volatile("at s1e0w, %0\n isb" :: "r"(va)); add(sysreg(par_el1) & 1 ? sysreg(par_el1) & 0x7f : sysreg(par_el1) & 0xfffffffff000);
    }
    puts("nowhere: checksum "); hex(hash); putc('\n');
}

/* ---- what a program may do ---- */
static void programs(void) {
    static const uint32_t words[] = {
        0xd4000001, 0xd4001fe1, 0xd4000002, 0xd4000003, 0xd4200000, 0xd43fffe0, 0xd4400000, 0x00000000, 0x0000ffff, 0xffffffff, 0xd69f03e0,
        0xd5380000, 0xd5381000, 0xd5181000, 0xd5182000, 0xd538d080, 0xd5384240, 0xd5384100, 0xd53b4220, 0xd51b4220, 0xd50342df, 0xd50342ff, 0xd50040bf, 0xd500419f,
        0xd53be040, 0xd53be020, 0xd53be000, 0xd53be320, 0xd51be320, 0xd53be220, 0xd5330100, 0xd5330400,
        0xd503207f, 0xd503205f, 0xd50b7e20, 0xd50b7b20, 0xd50b7a20, 0xd50b7520, 0xd5087620, 0xd508751f, 0xd508871f, 0xd5087800,
        0x1e602000, 0x3dc00000, 0x4e040c00, 0xd51b4400, 0xd53b4420, 0xb9400000, 0xb9000000 };
    struct state s = { 0 };
    hash = 1;
    user_code[1] = 0xd4000001;
    pages[100] = (uint64_t)user_code | 1 << 10 | 3 << 8 | 1 << 2 | 3 << 6 | 1ul << 53 | 3;      /* for programs, read-only */
    flush();
    set_sysreg(cpacr_el1, 0);
    set_sysreg(cntkctl_el1, 0);
    for (int open = 0; open < 2; open++) {                      /* and with everything allowed that can be allowed */
        uint64_t doors = 1ul << 9 | 1ul << 14 | 1ul << 15 | 1ul << 16 | 1ul << 18 | 1ul << 26, was = sysreg(sctlr_el1);
        set_sysreg(sctlr_el1, open ? was | doors : was & ~doors);
        set_sysreg(cntkctl_el1, open ? 0x303 : 0);
        for (unsigned i = 0; i < sizeof words / sizeof *words; i++) {
            if (open && (words[i] == 0xd503207f || words[i] == 0xd503205f)) continue;           /* it would sleep */
            user_code[0] = words[i];
            __asm__ volatile("dsb sy\n ic iallu\n dsb sy\n isb");
            s.esr = s.far = 0;
            as_user(TRY + 100 * 16384, 8, &s);
            add(s.esr); add(s.elr); add(s.spsr);
        }
        set_sysreg(sctlr_el1, was);
    }
    puts("programs: checksum "); hex(hash); putc('\n');
}

/* ---- registers of the system: what stays of a value ---- */
#define KEEPS(r, v) (set_sysreg(r, v), add(sysreg(r)))
static void registers(void) {
    hash = 1;
    for (int i = 0; i < 40; i++) {
        uint64_t v = i < 2 ? (uint64_t)-i : next();
        uint64_t spsr = sysreg(spsr_el1), vbar = sysreg(vbar_el1), sp0 = sysreg(sp_el0);
        KEEPS(tpidr_el0, v); KEEPS(tpidrro_el0, v); KEEPS(tpidr_el1, v); KEEPS(far_el1, v); KEEPS(elr_el1, v); KEEPS(sp_el0, v);
        KEEPS(mair_el1, (v & ~0xfffffful) | 0x44ff00); KEEPS(cntv_cval_el0, v); KEEPS(cntp_cval_el0, v); KEEPS(nzcv, v);
        KEEPS(cpacr_el1, v & 3 << 20);
        set_sysreg(cpacr_el1, 0);
        set_sysreg(sp_el0, sp0); set_sysreg(vbar_el1, vbar); set_sysreg(spsr_el1, spsr);
    }
    add(sysreg(currentel)); add(sysreg(spsel)); add(sysreg(daif)); add(sysreg(pan)); add(sysreg(cntfrq_el0));
    puts("registers: checksum "); hex(hash); putc('\n');
}

int main(void) {
    int show = -1;                          /* a number typed at the start: show everything of that group */
    for (int i = 0; i < 1000; i++) if (!(*(volatile uint32_t *)0x09000018 & 0x10)) {
        uint32_t c = *(volatile uint32_t *)0x09000000;
        if (c >= '0' && c <= '9') show = (show < 0 ? 0 : show) * 10 + (int)c - '0';
    }
    root[4] = 0x08000000 | 1 << 10 | 3ul << 53 | 1;
    root[32] = 0x40000000 | 1 << 10 | 3 << 8 | 1 << 2 | 1;                                      /* this program: EL1 only */
    root[33] = 0x42000000 | 1 << 10 | 3 << 8 | 1 << 2 | 1 << 6 | 3ul << 53 | 1;                 /* data: EL0 as well */
    mmu_on((uint64_t)root);
    for (uint64_t *p = (uint64_t *)DATA; p < (uint64_t *)(DATA + 0x30000); p++) *p = next();
    for (int i = 0; groups[i].slot; i++) if (show < 0 || show == i) test(&groups[i], show == i);
    if (show < 0) { rights(); programs(); registers(); }
    puts("end\n");
    return 0;
}
