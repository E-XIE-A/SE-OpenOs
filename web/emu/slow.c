/* Instructions that the inner loop does not do itself: rare ones, those with side effects, and all
 * words that are not instructions, which raise the undefined-instruction exception. */
#include "cpu.h"

#define BITS(from, n) (w >> (from) & ((1u << (n)) - 1))
#define BIT(n)        (w >> (n) & 1)
static uint64_t get(unsigned r) { return cpu.x[r == 31 ? REG_ZERO : r]; }
static void set(unsigned r, uint64_t v) { cpu.x[r == 31 ? REG_SINK : r] = v; }
static void set_as(unsigned r, uint64_t v, bool wide) { set(r, wide ? v : (uint32_t)v); }
static int64_t sext(uint64_t v, unsigned bits) { return (int64_t)(v << (64 - bits)) >> (64 - bits); }

enum outcome raise_plain(uint32_t esr) {
    cpu.exc.esr = esr;
    cpu.exc.has_far = false;
    return RAISE;
}
enum outcome undefined(void) { return raise_plain(ESR(EC_UNDEFINED, 0)); }

uint64_t mul_high(uint64_t a, uint64_t b) {
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t low = al * bl, m1 = ah * bl, m2 = al * bh;
    uint64_t middle = (low >> 32) + (uint32_t)m1 + (uint32_t)m2;
    return ah * bh + (m1 >> 32) + (m2 >> 32) + (middle >> 32);
}

/* ---- registers only ---- */
static uint64_t reverse_bits(uint64_t v) {
    v = (v >> 1 & 0x5555555555555555ull) | (v & 0x5555555555555555ull) << 1;
    v = (v >> 2 & 0x3333333333333333ull) | (v & 0x3333333333333333ull) << 2;
    v = (v >> 4 & 0x0f0f0f0f0f0f0f0full) | (v & 0x0f0f0f0f0f0f0f0full) << 4;
    return __builtin_bswap64(v);
}
static uint32_t crc(uint32_t v, uint64_t data, unsigned bytes, uint32_t polynomial) {
    for (unsigned i = 0; i < bytes; i++) {
        v ^= (uint8_t)(data >> 8 * i);
        for (int k = 0; k < 8; k++) v = v >> 1 ^ (v & 1 ? polynomial : 0);
    }
    return v;
}
static uint64_t add(uint64_t a, uint64_t b, unsigned carry, bool wide, bool flags) {
    if (!wide) {
        uint64_t sum = (uint64_t)(uint32_t)a + (uint32_t)b + carry;
        uint32_t r = (uint32_t)sum;
        if (flags) flags_set((r >> 31) << 31 | (uint32_t)!r << 30 | (uint32_t)(sum >> 32) << 29 | ((~((uint32_t)a ^ (uint32_t)b) & ((uint32_t)a ^ r)) >> 31) << 28);
        return r;
    }
    uint64_t r = a + b + carry;
    bool c = carry ? r <= a : r < a;
    if (flags) flags_set((uint32_t)(r >> 63) << 31 | (uint32_t)!r << 30 | (uint32_t)c << 29 | (uint32_t)((~(a ^ b) & (a ^ r)) >> 63) << 28);
    return r;
}
static enum outcome data_register(uint32_t w) {
    bool wide = BIT(31);
    unsigned rd = BITS(0, 5), rn = BITS(5, 5), rm = BITS(16, 5), amount = BITS(10, 6);
    if (!BIT(28)) return undefined();       /* decode.c knows all the valid ones */
    if (BIT(24)) {                          /* SMULH is the only one left */
        if ((w & 0xffe08000u) != 0x9b400000u) return undefined();
        uint64_t a = get(rn), b = get(rm), h = mul_high(a, b);
        if (a >> 63) h -= b;
        if (b >> 63) h -= a;
        set(rd, h);
        return DONE;
    }
    switch (BITS(21, 3)) {
    case 0: {                               /* ADC, SBC with 32 bits */
        if (amount) return undefined();
        uint64_t a = get(rn), b = get(rm);
        set_as(rd, add(a, BIT(30) ? ~b : b, flags_get() >> 29 & 1, wide, BIT(29)), wide);
        return DONE;
    }
    case 2: {                               /* CCMN and CCMP */
        if (!BIT(29) || BIT(10) || BIT(4)) return undefined();
        uint64_t a = get(rn), b = BIT(11) ? rm : get(rm);
        if (!condition(BITS(12, 4))) flags_set(BITS(0, 4) << 28);
        else if (BIT(30)) add(a, ~b, 1, wide, true);
        else add(a, b, 0, wide, true);
        return DONE;
    }
    case 6:
        if (BIT(29)) return undefined();
        if (BIT(30)) {
            uint64_t v = get(rn);
            if (BITS(16, 5)) return undefined();
            switch (amount) {
            case 0: v = reverse_bits(v); if (!wide) v >>= 32; break;
            case 1: v = (v >> 8 & 0x00ff00ff00ff00ffull) | (v & 0x00ff00ff00ff00ffull) << 8; break;
            case 2: v = (uint64_t)__builtin_bswap32((uint32_t)v) | (uint64_t)__builtin_bswap32((uint32_t)(v >> 32)) << 32; break;
            case 5:                         /* CLS: how many bits after the first are the same */
                if (!wide) v = (uint64_t)sext(v, 32);
                v ^= v << 1;
                v |= 1;                     /* the last bit has none after it */
                v = (uint64_t)__builtin_clzll(v);
                if (!wide) v -= 32;
                break;
            default: return undefined();
            }
            set_as(rd, v, wide);
            return DONE;
        }
        if (BITS(13, 3) == 2) {             /* CRC32 */
            unsigned size = BITS(10, 2);
            if ((size == 3) != wide) return undefined();
            set(rd, crc((uint32_t)get(rn), get(rm), 1u << size, BIT(12) ? 0x82f63b78u : 0xedb88320u));
            return DONE;
        }
    }
    return undefined();
}

/* ---- loads and stores: exclusive, ordered, atomic, and with the rights of a program ---- */
static uint64_t width(uint64_t v, unsigned size) { return size == 3 ? v : v & ((1ull << (8u << size)) - 1); }
/* The stack pointer must be a multiple of 16 when it is used as an address. */
static bool base(unsigned rn, uint64_t *va) {
    *va = cpu.x[rn];
    if (rn != 31 || !(*va & 15) || !(cpu.sctlr >> (cpu.el ? 3 : 4) & 1)) return true;
    raise_plain(ESR(EC_SP, 0));
    return false;
}
static enum outcome atomic(uint32_t w) {
    unsigned size = BITS(30, 2), op = BITS(12, 3), rs = BITS(16, 5), rt = BITS(0, 5);
    uint64_t va, pa, old, v = width(get(rs), size), r;
    if (!base(BITS(5, 5), &va)) return RAISE;
    if (BIT(15) && op == 4 && BITS(22, 2) == 2 && rs == 31) {       /* LDAPR */
        if (!mem_load_as(va, size, cpu.el, true)) return RAISE;
        set(rt, cpu.tmp);
        return DONE;
    }
    if (BIT(15) && op) return undefined();
    if (!mem_load_as(va, size, cpu.el, true) || !mem_check(va, size, ACCESS_WRITE, cpu.el, true, &pa)) return RAISE;
    old = cpu.tmp;
    int64_t a = sext(old, 8u << size), b = sext(v, 8u << size);
    if (BIT(15)) r = v;                     /* SWP */
    else switch (op) {
    case 0: r = old + v; break;
    case 1: r = old & ~v; break;
    case 2: r = old ^ v; break;
    case 3: r = old | v; break;
    case 4: r = a > b ? old : v; break;
    case 5: r = a < b ? old : v; break;
    case 6: r = old > v ? old : v; break;
    default: r = old < v ? old : v; break;
    }
    if (!mem_store_as(va, size, width(r, size), cpu.el, true)) return RAISE;
    set(rt, old);
    return DONE;
}
static enum outcome exclusive(uint32_t w) {
    unsigned size = BITS(30, 2), rs = BITS(16, 5), rt2 = BITS(10, 5), rt = BITS(0, 5);
    bool load = BIT(22);
    uint64_t va, pa;
    if (!base(BITS(5, 5), &va)) return RAISE;
    if (BIT(23)) {
        if (!BIT(21)) {                     /* LDAR, STLR, LDLAR, STLLR */
            if (load) {
                if (!mem_load_as(va, size, cpu.el, true)) return RAISE;
                set(rt, cpu.tmp);
                return DONE;
            }
            return mem_store_as(va, size, width(get(rt), size), cpu.el, true) ? DONE : RAISE;
        }
        if (rt2 != 31) return undefined();  /* CAS */
        if (!mem_load_as(va, size, cpu.el, true) || !mem_check(va, size, ACCESS_WRITE, cpu.el, true, &pa)) return RAISE;
        uint64_t old = cpu.tmp;
        if (old == width(get(rs), size) && !mem_store_as(va, size, width(get(rt), size), cpu.el, true)) return RAISE;
        set(rs, old);
        return DONE;
    }
    if (BIT(21) && size < 2) {              /* CASP: two registers of 32 or 64 bits */
        if (rt2 != 31 || (rs & 1) || (rt & 1)) return undefined();
        size += 2;
        unsigned n = 1u << size;
        if (va & (2 * n - 1)) { mem_fault(va, ACCESS_READ, FS_ALIGNMENT); return RAISE; }
        if (!mem_load_as(va, size, cpu.el, true)) return RAISE;
        uint64_t old = cpu.tmp;
        if (!mem_load_as(va + n, size, cpu.el, true) || !mem_check(va, size, ACCESS_WRITE, cpu.el, true, &pa)) return RAISE;
        uint64_t old2 = cpu.tmp;
        if (old == width(get(rs), size) && old2 == width(get(rs + 1), size)) {
            mem_store_as(va, size, width(get(rt), size), cpu.el, true);
            mem_store_as(va + n, size, width(get(rt + 1), size), cpu.el, true);
        }
        set(rs, old);
        set(rs + 1, old2);
        return DONE;
    }
    bool pair = BIT(21);
    unsigned n = 1u << size, all = pair ? 2 * n : n;
    if (load) {                             /* LDXR, LDXP */
        if (va & (all - 1)) { mem_fault(va, ACCESS_READ, FS_ALIGNMENT); return RAISE; }
        if (!mem_check(va, size, ACCESS_READ, cpu.el, true, &pa) || !mem_load_as(va, size, cpu.el, true)) return RAISE;
        uint64_t v = cpu.tmp;
        if (pair) {
            if (!mem_load_as(va + n, size, cpu.el, true)) return RAISE;
            set(rt2, cpu.tmp);
        }
        set(rt, v);
        cpu.excl = true;
        cpu.excl_pa = pa;
        cpu.excl_size = all;
        return DONE;
    }
    if (va & (all - 1)) { mem_fault(va, ACCESS_WRITE, FS_ALIGNMENT); return RAISE; }        /* STXR, STXP */
    if (!mem_check(va, size, ACCESS_WRITE, cpu.el, true, &pa)) return RAISE;
    bool mine = cpu.excl && cpu.excl_pa == pa && cpu.excl_size == all;
    cpu.excl = false;
    if (mine) {
        uint64_t v = width(get(rt), size), v2 = pair ? width(get(rt2), size) : 0;
        mem_store_as(va, size, v, cpu.el, true);
        if (pair) mem_store_as(va + n, size, v2, cpu.el, true);
    }
    set(rs, !mine);
    return DONE;
}
static enum outcome load_store(uint32_t w) {
    unsigned size = BITS(30, 2), what = BITS(22, 2), rt = BITS(0, 5);
    if (BITS(24, 6) == 0x08) return exclusive(w);
    if (BITS(24, 6) != 0x38) return undefined();
    if (BIT(21)) return BITS(10, 2) ? undefined() : atomic(w);
    if (BITS(10, 2) != 2) return undefined();
    if (what >= 2 && size + what > 4) return undefined();           /* LDTR, STTR: with the rights of a program */
    uint64_t va;
    if (!base(BITS(5, 5), &va)) return RAISE;
    va += (uint64_t)sext(BITS(12, 9), 9);
    if (!what) return mem_store_as(va, size, width(get(rt), size), 0, false) ? DONE : RAISE;
    if (!mem_load_as(va, size, 0, false)) return RAISE;
    uint64_t v = what == 1 ? cpu.tmp : (uint64_t)sext(cpu.tmp, 8u << size);
    set_as(rt, v, what != 3);
    return DONE;
}

/* ---- branches to another page, exceptions and the rest ---- */
enum outcome system_move(uint32_t w);       /* sysreg.c */
enum outcome system_operation(uint32_t w);
enum outcome system_immediate(uint32_t w);
enum outcome exception_return(void);

static enum outcome jump_if(bool yes, int64_t distance) {
    if (!yes) return DONE;
    cpu.pc += (uint64_t)distance;
    return JUMP;
}
static enum outcome wait_for(bool event) {
    if (cpu.irq) return DONE;               /* it would wake up at once */
    if (!cpu.el && !(cpu.sctlr >> (event ? 18 : 16) & 1)) return raise_plain(ESR(EC_WFX, 1u << 24 | 0xeu << 20 | event));
    cpu.pc += 4;
    if (event) { cpu_attention(); return JUMP; }        /* may end at any time: let the host have a look */
    cpu.waiting = true;
    return WAIT;
}
static enum outcome branch(uint32_t w) {
    unsigned rt = BITS(0, 5);
    if (BITS(25, 6) == 0x1a) return jump_if((BIT(31) ? !get(rt) : !(uint32_t)get(rt)) != BIT(24), sext(BITS(5, 19), 19) * 4);
    if (BITS(25, 6) == 0x1b) return jump_if((get(rt) >> (BIT(31) << 5 | BITS(19, 5)) & 1) == BIT(24), sext(BITS(5, 14), 14) * 4);
    if (BITS(24, 8) == 0x54) return BIT(4) ? undefined() : jump_if(condition(BITS(0, 4)), sext(BITS(5, 19), 19) * 4);
    if (BITS(24, 8) == 0xd4) {
        uint32_t number = BITS(5, 16), kind = BITS(21, 3) << 5 | rt;
        switch (kind) {
        case 1: cpu.pc += 4; return raise_plain(ESR(EC_SVC, number));
        case 2:                             /* QEMU's board answers power requests here */
            if (!cpu.el) return undefined();
            cpu.x[0] = psci((uint32_t)cpu.x[0], cpu.x[1]);
            cpu.pc += 4;
            if (!cpu.off) return JUMP;
            return WAIT;
        case 1 << 5: return raise_plain(ESR(EC_BRK, number));
        }
        return undefined();                 /* SMC without a secure world, HLT and DCPS without a debugger */
    }
    if (w == 0xd69f03e0u) return cpu.el ? exception_return() : undefined();
    if (BITS(22, 10) != 0x354) return undefined();
    if (BITS(12, 9) == 0x032 && rt == 31) { /* hints: those without a meaning here do nothing */
        if (BITS(5, 7) == 2 || BITS(5, 7) == 3) return wait_for(BITS(5, 7) == 2);
        return DONE;
    }
    if (BITS(12, 9) == 0x033) {             /* barriers */
        if (rt == 31 && BITS(5, 3) == 2) { cpu.excl = false; return DONE; }
        return rt == 31 && BITS(5, 3) >= 4 && BITS(5, 3) <= 6 ? DONE : undefined();
    }
    if (BITS(19, 3) == 0 && BITS(12, 4) == 4 && rt == 31) return system_immediate(w);
    if (BITS(19, 2) == 1) return BIT(21) ? undefined() : system_operation(w);
    if (BIT(20)) return system_move(w);
    return undefined();
}

enum outcome exec_slow(uint32_t w) {
    switch (BITS(25, 4)) {
    case 10: case 11: return branch(w);
    case 5: case 13: return data_register(w);
    case 7: case 15: break;                 /* floating point */
    case 4: case 6: case 12: case 14: if (!BIT(26)) return load_store(w); break;
    default: return undefined();
    }
    unsigned open = (unsigned)(cpu.cpacr >> 20) & 3;
    if (open == 3 || (open == 1 && cpu.el)) return undefined();     /* there is no floating point unit to switch on */
    return raise_plain(ESR(EC_FP, 1u << 24 | 0xeu << 20));
}
