/* System registers, exceptions, and the instructions for caches, the TLB and address translation. */
#include "cpu.h"

#define BITS(from, n) (w >> (from) & ((1u << (n)) - 1))
#define SR(op0, op1, crn, crm, op2) ((op0) << 14 | (op1) << 11 | (crn) << 7 | (crm) << 3 | (op2))
#define KEY(w) ((w) >> 5 & 0xffff)          /* the same five numbers in an instruction */
struct cpu cpu;
enum outcome raise_plain(uint32_t esr);
enum outcome system_move(uint32_t w);
enum outcome system_operation(uint32_t w);
enum outcome system_immediate(uint32_t w);
enum outcome exception_return(void);

/* What this processor says about itself. Only what is really there is announced. */
#define ID_PFR0  0x0000000000ff0011ull      /* EL0 and EL1 with 64 bits, no EL2, no EL3, no floating point */
#define ID_DFR0  0x0000000000101006ull      /* the two breakpoints and watchpoints that must exist; no counters */
#define ID_ISAR0 0x0000000000210000ull      /* atomic instructions, CRC32 */
#define ID_ISAR1 0x0000000000100001ull      /* LDAPR, DC CVAP */
#define ID_MMFR0 0x00000000ff100022ull      /* 40 bits of physical address, 16 bits of ASID, 16 KiB pages only */
#define ID_MMFR1 0x0000000000210000ull      /* PAN with its AT instructions, LORegions (none) */
#define MIDR     0x00000000000f5e01ull      /* implementer 0: software */
#define CTR      0x000000008444c004ull
#define TCR_KNOWN 0x0000007fffbfffffull     /* and TBI; the rest is for extensions that are not there */

/* ---- exceptions ---- */
static uint32_t pstate(void) {
    return flags_get() | (uint32_t)cpu.pan << 22 | (uint32_t)cpu.il << 20 | cpu.daif | cpu.el << 2 | (cpu.el ? cpu.spsel : 0);
}
/* Which stack pointer is in use has just changed or is about to. */
static unsigned bank(void) { return cpu.el && cpu.spsel; }
static void enter(uint32_t offset, uint64_t back) {
    uint32_t from = pstate();
    if (cpu.el) offset += cpu.spsel ? 0x200 : 0; else offset += 0x400;
    cpu.sp_el[bank()] = cpu.x[REG_SP];
    cpu.spsr = from;
    cpu.elr = back;
    cpu.el = 1;
    cpu.spsel = 1;
    cpu.daif = PS_DAIF;
    cpu.il = false;
    if (!(cpu.sctlr >> 23 & 1)) cpu.pan = true;
    cpu.x[REG_SP] = cpu.sp_el[1];
    cpu.pc = (cpu.vbar & ~0x7ffull) + offset;
    cpu.waiting = false;
    tlb_check_pan();
}
void cpu_raise(void) {
    cpu.budget -= 1024;                     /* an exception handler that is not mapped must not hang the host */
    cpu.esr = cpu.exc.esr;
    if (cpu.exc.has_far) cpu.far = cpu.exc.far;
    enter(0, cpu.pc);
}
void cpu_interrupt(void) { enter(0x80, cpu.pc); }

enum outcome exception_return(void) {
    uint32_t to = (uint32_t)cpu.spsr, mode = to & 0x1f;
    cpu.excl = false;
    cpu.pc = cpu.elr;
    flags_set(to);
    cpu.daif = to & PS_DAIF;
    cpu.pan = to >> 22 & 1;
    cpu.il = to >> 20 & 1;
    if (mode == 0 || mode == 4 || mode == 5) {
        cpu.sp_el[bank()] = cpu.x[REG_SP];
        cpu.el = mode >> 2;
        cpu.spsel = mode & 1;
        cpu.x[REG_SP] = cpu.sp_el[bank()];
    } else cpu.il = true;                   /* there is no such mode: stay, and stop at the next instruction */
    tlb_check_pan();
    if (cpu.irq && !(cpu.daif & PS_I)) cpu_attention();
    return cpu.il ? raise_plain(ESR(EC_ILLEGAL, 0)) : JUMP;
}

void cpu_reset(void) {
    memset(&cpu, 0, sizeof cpu);
    cpu.el = 1;
    cpu.spsel = 1;
    cpu.daif = PS_DAIF;
    cpu.sctlr = 0x30c50838;
    cpu.fk = FLAGS_NZCV;
    cpu.fa = 1u << 30;
    cpu.cntfrq = 1000000000u / TICK_NS;
}

/* ---- MSR and MRS ---- */
static enum outcome trapped(uint32_t w, bool immediate) {
    uint32_t op0 = immediate ? 0 : BITS(19, 2);
    return raise_plain(ESR(EC_SYSTEM, op0 << 20 | BITS(5, 3) << 17 | BITS(16, 3) << 14 | BITS(12, 4) << 10 | BITS(0, 5) << 5 | BITS(8, 4) << 1 | BITS(21, 1)));
}
static void write_sctlr(uint64_t v) {
    uint64_t old = cpu.sctlr;
    cpu.sctlr = v & 0x000000003fffffffull & ~(1ull << 24 | 1ull << 25 | 1ull << 13 | 1ull << 27 | 1ull << 10 | 1ull << 17 | 1ull << 6);  /* always little-endian */
    if ((old ^ cpu.sctlr) & (1 | 1 << 1 | 1 << 19)) tlb_flush();
    if ((old ^ cpu.sctlr) & (1 << 3 | 1 << 4)) code_flush();
}
static uint32_t timer_status(uint32_t ctl, uint64_t cval) { return ctl | (ctl & 1 && ticks_now() >= cval ? 4 : 0); }
static uint64_t cache_size(void) {          /* made up, but plausible: 64 KiB for each kind, then 512 KiB */
    return cpu.csselr == 0 ? 0x701fe01a : cpu.csselr == 1 ? 0x201fe01a : cpu.csselr == 2 ? 0x707fe03a : 0;
}

static bool may(uint32_t w, bool allowed, enum outcome *out) {      /* registers that EL1 can keep from programs */
    if (cpu.el || allowed) return true;
    *out = trapped(w, false);
    return false;
}

/* Registers that only hold a value here, or nothing at all. */
static uint64_t *plain(uint32_t key) {
    switch (key) {
    case SR(3, 0, 1, 0, 1): return &cpu.actlr;
    case SR(3, 0, 5, 1, 0): return &cpu.afsr[0];
    case SR(3, 0, 5, 1, 1): return &cpu.afsr[1];
    case SR(3, 0, 6, 0, 0): return &cpu.far;
    case SR(3, 0, 7, 4, 0): return &cpu.par;
    case SR(3, 0, 10, 2, 0): return &cpu.mair;
    case SR(3, 0, 10, 3, 0): return &cpu.amair;
    case SR(3, 0, 12, 0, 0): return &cpu.vbar;
    case SR(3, 0, 13, 0, 1): return &cpu.contextidr;
    case SR(3, 0, 13, 0, 4): return &cpu.tpidr[1];
    case SR(3, 0, 4, 0, 1): return &cpu.elr;
    case SR(3, 0, 14, 1, 0): return &cpu.cntkctl;
    case SR(3, 2, 0, 0, 0): return &cpu.csselr;
    case SR(2, 0, 0, 2, 2): return &cpu.mdscr;
    }
    if ((key & ~0x7f) == SR(2, 0, 0, 0, 0) && (key & 7) >= 4 && (key >> 3 & 15) < 2) return &cpu.dbg[key & 3][key >> 3 & 15];
    return NULL;
}

static enum outcome read_register(uint32_t w, uint32_t key, uint64_t *v) {
    enum outcome out = DONE;
    uint64_t freeze = cpu.cntkctl;
    switch (key) {                          /* open to programs, or closed by a bit */
    case SR(3, 3, 4, 2, 0): *v = flags_get(); return DONE;
    case SR(3, 3, 4, 2, 1): if (may(w, cpu.sctlr >> 9 & 1, &out)) *v = cpu.daif; return out;
    case SR(3, 3, 13, 0, 2): *v = cpu.tpidr[0]; return DONE;
    case SR(3, 3, 13, 0, 3): *v = cpu.tpidrro; return DONE;
    case SR(3, 3, 0, 0, 1): if (may(w, cpu.sctlr >> 15 & 1, &out)) *v = CTR; return out;
    case SR(3, 3, 0, 0, 7): *v = 4 | (uint64_t)(!cpu.el && !(cpu.sctlr >> 14 & 1)) << 4; return DONE;
    case SR(3, 3, 14, 0, 0): if (may(w, freeze & 3, &out)) *v = cpu.cntfrq; return out;
    case SR(3, 3, 14, 0, 1): if (may(w, freeze & 1, &out)) *v = ticks_now(); return out;
    case SR(3, 3, 14, 0, 2): if (may(w, freeze & 2, &out)) *v = ticks_now(); return out;
    case SR(3, 3, 14, 2, 0): if (may(w, freeze >> 9 & 1, &out)) *v = (uint32_t)(cpu.cntp_cval - ticks_now()); return out;
    case SR(3, 3, 14, 2, 1): if (may(w, freeze >> 9 & 1, &out)) *v = timer_status(cpu.cntp_ctl, cpu.cntp_cval); return out;
    case SR(3, 3, 14, 2, 2): if (may(w, freeze >> 9 & 1, &out)) *v = cpu.cntp_cval; return out;
    case SR(3, 3, 14, 3, 0): if (may(w, freeze >> 8 & 1, &out)) *v = (uint32_t)(cpu.cntv_cval - ticks_now()); return out;
    case SR(3, 3, 14, 3, 1): if (may(w, freeze >> 8 & 1, &out)) *v = timer_status(cpu.cntv_ctl, cpu.cntv_cval); return out;
    case SR(3, 3, 14, 3, 2): if (may(w, freeze >> 8 & 1, &out)) *v = cpu.cntv_cval; return out;
    case SR(2, 3, 0, 1, 0): if (may(w, !(cpu.mdscr >> 12 & 1), &out)) *v = 0; return out;      /* the debug channel */
    case SR(2, 3, 0, 4, 0): case SR(2, 3, 0, 5, 0): if (may(w, !(cpu.mdscr >> 12 & 1), &out)) *v = 0; return out;
    }
    if (!cpu.el) return undefined();
    if ((key & ~0x7f) == SR(3, 0, 0, 0, 0)) {                       /* the identification registers */
        switch (key) {
        case SR(3, 0, 0, 0, 0): *v = MIDR; return DONE;
        case SR(3, 0, 0, 0, 5): *v = 1ull << 31; return DONE;
        case SR(3, 0, 0, 0, 6): *v = 0; return DONE;
        case SR(3, 0, 0, 4, 0): *v = ID_PFR0; return DONE;
        case SR(3, 0, 0, 5, 0): *v = ID_DFR0; return DONE;
        case SR(3, 0, 0, 6, 0): *v = ID_ISAR0; return DONE;
        case SR(3, 0, 0, 6, 1): *v = ID_ISAR1; return DONE;
        case SR(3, 0, 0, 7, 0): *v = ID_MMFR0; return DONE;
        case SR(3, 0, 0, 7, 1): *v = ID_MMFR1; return DONE;
        }
        if ((key >> 3 & 15) >= 1 && (key >> 3 & 15) <= 7) { *v = 0; return DONE; }
        return undefined();
    }
    const uint64_t *p = plain(key);
    if (p) { *v = *p; return DONE; }
    switch (key) {
    case SR(3, 0, 1, 0, 0): *v = cpu.sctlr; return DONE;
    case SR(3, 0, 1, 0, 2): *v = cpu.cpacr; return DONE;
    case SR(3, 0, 2, 0, 0): *v = cpu.ttbr[0]; return DONE;
    case SR(3, 0, 2, 0, 1): *v = cpu.ttbr[1]; return DONE;
    case SR(3, 0, 2, 0, 2): *v = cpu.tcr; return DONE;
    case SR(3, 0, 4, 0, 0): *v = cpu.spsr; return DONE;
    case SR(3, 0, 4, 1, 0): if (!cpu.spsel) return undefined(); *v = cpu.sp_el[0]; return DONE;
    case SR(3, 0, 4, 2, 0): *v = cpu.spsel; return DONE;
    case SR(3, 0, 4, 2, 2): *v = cpu.el << 2; return DONE;
    case SR(3, 0, 4, 2, 3): *v = (uint64_t)cpu.pan << 22; return DONE;
    case SR(3, 0, 5, 2, 0): *v = cpu.esr; return DONE;
    case SR(3, 0, 12, 0, 1): *v = 0; return DONE;                   /* RVBAR */
    case SR(3, 0, 12, 1, 0): *v = (uint64_t)cpu.irq << 7; return DONE;
    case SR(3, 1, 0, 0, 0): *v = cache_size(); return DONE;
    case SR(3, 1, 0, 0, 1): *v = 0x82000023; return DONE;
    case SR(3, 1, 0, 0, 7): *v = 0; return DONE;
    case SR(3, 0, 10, 4, 0): case SR(3, 0, 10, 4, 1): case SR(3, 0, 10, 4, 2): case SR(3, 0, 10, 4, 3): case SR(3, 0, 10, 4, 7): *v = 0; return DONE;
    case SR(2, 0, 1, 1, 4): *v = cpu.oslsr | 8; return DONE;
    case SR(2, 0, 1, 3, 4): *v = cpu.osdlr; return DONE;
    case SR(2, 0, 0, 2, 0): case SR(2, 0, 0, 0, 2): case SR(2, 0, 0, 3, 2): case SR(2, 0, 0, 6, 2): case SR(2, 0, 1, 0, 0):
    case SR(2, 0, 1, 4, 4): case SR(2, 0, 7, 8, 6): case SR(2, 0, 7, 9, 6): case SR(2, 0, 7, 14, 6): *v = 0; return DONE;   /* debug hardware that is not there */
    }
    return undefined();
}

static enum outcome write_register(uint32_t w, uint32_t key, uint64_t v) {
    enum outcome out = DONE;
    uint64_t freeze = cpu.cntkctl;
    switch (key) {
    case SR(3, 3, 4, 2, 0): flags_set((uint32_t)v); return DONE;
    case SR(3, 3, 4, 2, 1): if (may(w, cpu.sctlr >> 9 & 1, &out)) { cpu.daif = (uint32_t)v & PS_DAIF; cpu_attention(); } return out;
    case SR(3, 3, 13, 0, 2): cpu.tpidr[0] = v; return DONE;
    case SR(3, 3, 14, 2, 0): if (may(w, freeze >> 9 & 1, &out)) { cpu.cntp_cval = ticks_now() + (uint64_t)(int64_t)(int32_t)v; cpu_attention(); } return out;
    case SR(3, 3, 14, 2, 1): if (may(w, freeze >> 9 & 1, &out)) { cpu.cntp_ctl = v & 3; cpu_attention(); } return out;
    case SR(3, 3, 14, 2, 2): if (may(w, freeze >> 9 & 1, &out)) { cpu.cntp_cval = v; cpu_attention(); } return out;
    case SR(3, 3, 14, 3, 0): if (may(w, freeze >> 8 & 1, &out)) { cpu.cntv_cval = ticks_now() + (uint64_t)(int64_t)(int32_t)v; cpu_attention(); } return out;
    case SR(3, 3, 14, 3, 1): if (may(w, freeze >> 8 & 1, &out)) { cpu.cntv_ctl = v & 3; cpu_attention(); } return out;
    case SR(3, 3, 14, 3, 2): if (may(w, freeze >> 8 & 1, &out)) { cpu.cntv_cval = v; cpu_attention(); } return out;
    case SR(2, 3, 0, 4, 0): case SR(2, 3, 0, 5, 0): may(w, !(cpu.mdscr >> 12 & 1), &out); return out;
    }
    if (!cpu.el) return undefined();
    uint64_t *p = plain(key);
    if (p) { *p = p == &cpu.vbar ? v & ~0x7ffull : p == &cpu.csselr ? v & 15 : v; return DONE; }
    switch (key) {
    case SR(3, 3, 13, 0, 3): cpu.tpidrro = v; return DONE;
    case SR(3, 3, 14, 0, 0): cpu.cntfrq = v & 0xffffffffu; return DONE;     /* only what it says, not how fast it counts */
    case SR(3, 0, 1, 0, 0): write_sctlr(v); return DONE;
    case SR(3, 0, 1, 0, 2): cpu.cpacr = v & 3u << 20; return DONE;
    case SR(3, 0, 2, 0, 0): cpu.ttbr[0] = v; tlb_flush_low(); return DONE;
    case SR(3, 0, 2, 0, 1): cpu.ttbr[1] = v; tlb_flush(); return DONE;
    case SR(3, 0, 2, 0, 2): cpu.tcr = v & TCR_KNOWN; tlb_flush(); return DONE;
    case SR(3, 0, 4, 0, 0): cpu.spsr = v & 0xffffffffu; return DONE;
    case SR(3, 0, 4, 1, 0): if (!cpu.spsel) return undefined(); cpu.sp_el[0] = v; return DONE;
    case SR(3, 0, 4, 2, 0):
        cpu.sp_el[bank()] = cpu.x[REG_SP];
        cpu.spsel = v & 1;
        cpu.x[REG_SP] = cpu.sp_el[bank()];
        return DONE;
    case SR(3, 0, 4, 2, 3): cpu.pan = v >> 22 & 1; tlb_check_pan(); return DONE;
    case SR(3, 0, 5, 2, 0): cpu.esr = v & 0xffffffffu; return DONE;
    case SR(3, 0, 10, 4, 0): case SR(3, 0, 10, 4, 1): case SR(3, 0, 10, 4, 2): case SR(3, 0, 10, 4, 3): return DONE;
    case SR(2, 0, 1, 0, 4): cpu.oslsr = (v & 1) << 1; return DONE;
    case SR(2, 0, 1, 3, 4): cpu.osdlr = v & 1; return DONE;
    case SR(2, 0, 0, 2, 0): case SR(2, 0, 0, 0, 2): case SR(2, 0, 0, 3, 2): case SR(2, 0, 0, 6, 2): case SR(2, 0, 1, 4, 4):
    case SR(2, 0, 7, 8, 6): case SR(2, 0, 7, 9, 6): return DONE;
    }
    return undefined();
}

enum outcome system_move(uint32_t w) {
    uint32_t key = KEY(w) & 0xffff;
    unsigned rt = BITS(0, 5);
    if (!(w >> 21 & 1)) return write_register(w, key, cpu.x[rt == 31 ? REG_ZERO : rt]);
    uint64_t v = 0;
    enum outcome out = read_register(w, key, &v);
    if (out == DONE) cpu.x[rt == 31 ? REG_SINK : rt] = v;
    return out;
}
enum outcome system_immediate(uint32_t w) {     /* MSR with a number */
    unsigned v = BITS(8, 4);
    switch (BITS(16, 3) << 3 | BITS(5, 3)) {
    case 0 << 3 | 4:                        /* PAN */
        if (!cpu.el) return undefined();
        cpu.pan = v & 1;
        tlb_check_pan();
        return DONE;
    case 0 << 3 | 5: return cpu.el ? write_register(w, SR(3, 0, 4, 2, 0), v & 1) : undefined();
    case 3 << 3 | 6: case 3 << 3 | 7:       /* DAIFSet, DAIFClr */
        if (!cpu.el && !(cpu.sctlr >> 9 & 1)) return trapped(w, true);
        if (BITS(5, 3) == 6) cpu.daif |= v << 6; else cpu.daif &= ~(v << 6);
        cpu_attention();
        return DONE;
    }
    return undefined();
}

/* ---- SYS: caches, TLB, address translation ---- */
static enum outcome translate_for_par(uint64_t va, enum access how, unsigned el, bool pan) {
    struct place p;
    int status = mem_translate(va, how, el, pan, &p);
    if (status) cpu.par = 1 | (uint64_t)(status & 0x3f) << 1 | 1ull << 11;
    else cpu.par = (uint64_t)p.memory << 56 | (p.pa & 0xfffffffff000ull) | 1ull << 11 | (p.device ? 2ull : p.shared ? 3ull : 0) << 7;
    return DONE;
}
enum outcome system_operation(uint32_t w) {
    uint32_t key = KEY(w) & 0xffff;
    uint64_t v = cpu.x[BITS(0, 5) == 31 ? REG_ZERO : BITS(0, 5)];
    if ((key >> 11 & 7) == 3) {             /* those that programs may be allowed to use */
        if (key == SR(1, 3, 7, 4, 1)) {     /* DC ZVA: 64 bytes of zeros */
            if (!cpu.el && !(cpu.sctlr >> 14 & 1)) return trapped(w, false);
            uint64_t pa;
            v &= ~63ull;
            if (!mem_check(v, 3, ACCESS_WRITE, cpu.el, false, &pa)) return RAISE;
            for (unsigned i = 0; i < 64; i += 8) if (!mem_store(v + i, 3, 0)) return RAISE;
            return DONE;
        }
        if (key != SR(1, 3, 7, 5, 1) && key != SR(1, 3, 7, 10, 1) && key != SR(1, 3, 7, 11, 1) && key != SR(1, 3, 7, 12, 1) && key != SR(1, 3, 7, 14, 1)) return undefined();
        if (!cpu.el && !(cpu.sctlr >> 26 & 1)) return trapped(w, false);
        return DONE;                        /* there are no caches, and written code is noticed by itself */
    }
    if (!cpu.el) return undefined();
    switch (key) {
    case SR(1, 0, 7, 1, 0): case SR(1, 0, 7, 5, 0):                 /* IC IALLU */
    case SR(1, 0, 7, 6, 1): case SR(1, 0, 7, 6, 2): case SR(1, 0, 7, 10, 2): case SR(1, 0, 7, 14, 2): return DONE;
    case SR(1, 0, 7, 8, 0): return translate_for_par(v, ACCESS_READ, 1, false);
    case SR(1, 0, 7, 8, 1): return translate_for_par(v, ACCESS_WRITE, 1, false);
    case SR(1, 0, 7, 8, 2): return translate_for_par(v, ACCESS_READ, 0, false);
    case SR(1, 0, 7, 8, 3): return translate_for_par(v, ACCESS_WRITE, 0, false);
    case SR(1, 0, 7, 9, 0): return translate_for_par(v, ACCESS_READ, 1, cpu.pan);
    case SR(1, 0, 7, 9, 1): return translate_for_par(v, ACCESS_WRITE, 1, cpu.pan);
    }
    if ((key & ~7u) == SR(1, 0, 8, 3, 0) || (key & ~7u) == SR(1, 0, 8, 7, 0)) switch (key & 7) {     /* TLBI; one core, so "inner shareable" adds nothing */
    case 0: case 2: tlb_flush(); return DONE;
    case 1: case 3: case 5: case 7: tlb_flush_page((uint64_t)((int64_t)(v << 20) >> 8)); return DONE;
    }
    return undefined();
}
