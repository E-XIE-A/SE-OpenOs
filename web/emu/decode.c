/* From an instruction word to an operation of the inner loop. What is not listed here goes to
 * exec_slow in slow.c, which also knows which words are not instructions at all. */
#include "cpu.h"
#include "ops.h"

#define BITS(from, n) (w >> (from) & ((1u << (n)) - 1))
#define BIT(n)        (w >> (n) & 1)
static uint16_t zr(unsigned r) { return (uint16_t)((r == 31 ? REG_ZERO : r) * 8); }     /* register 31 reads as zero */
static uint16_t sp(unsigned r) { return (uint16_t)(r * 8); }                             /* register 31 is the stack pointer */
static uint16_t to(unsigned r) { return (uint16_t)((r == 31 ? REG_SINK : r) * 8); }     /* register 31 throws the result away */
static int64_t sext(uint64_t v, unsigned bits) { return (int64_t)(v << (64 - bits)) >> (64 - bits); }

/* The key of a decoded page: the exception level, and whether a misaligned stack pointer is an error there. */
uint32_t code_key(void) { return cpu.el | (uint32_t)(cpu.sctlr >> (cpu.el ? 3 : 4) & 1) << 1; }

static uint64_t ones(unsigned n) { return n >= 64 ? ~0ull : (1ull << n) - 1; }
bool bit_mask(unsigned n, unsigned immr, unsigned imms, bool wide, uint64_t *out) {
    unsigned pattern = n << 6 | (~imms & 0x3f);
    if (!pattern || (n && !wide)) return false;
    unsigned len = 31 - (unsigned)__builtin_clz(pattern);       /* elements of 1 << len bits */
    if (len < 1) return false;
    unsigned size = 1u << len, s = imms & (size - 1), r = immr & (size - 1);
    if (s == size - 1) return false;
    uint64_t element = ones(s + 1);
    if (r) element = (element >> r | element << (size - r)) & ones(size);
    for (; size < 64; size *= 2) element |= element << size;
    *out = wide ? element : (uint32_t)element;
    return true;
}

static bool in_page(int64_t target) { return target >= 0 && target < (int64_t)PAGE_SIZE; }

/* A comparison whose next instruction is a conditional branch within the page becomes one operation. */
static bool pair_with_branch(struct insn *o, const struct code *page, const g32 *next, uint32_t offset) {
    static const uint16_t bases[] = { B_EQ, B_NE, B_HS, B_LO, 0, 0, 0, 0, B_HI, B_LS, B_GE, B_LT, B_GT, B_LE };
    unsigned form = o->op == SUBSI64 ? 1 : o->op == SUBSI32 ? 2 : o->op == SUBS64 ? 3 : o->op == SUBS32 ? 4 : 0;
    if (!form || !next || offset + 4 >= PAGE_SIZE) return false;
    uint32_t w = *next;
    if ((w & 0xff000010u) != 0x54000000u || (w & 15) > 13 || !bases[w & 15]) return false;
    int64_t distance = sext(BITS(5, 19), 19) * 4;
    if (!in_page(offset + 4 + distance)) return false;
    decode(o + 1, w, offset + 4, page, NULL);
    o->op = (uint16_t)(bases[w & 15] + form);
    return true;
}

static void add_sub(struct insn *o, uint32_t w, bool wide, bool sub, bool flags, const struct code *page, const g32 *next, uint32_t offset) {
    o->rn = zr(BITS(5, 5));
    o->rm = zr(BITS(16, 5));
    o->rd = to(BITS(0, 5));
    unsigned kind = BITS(22, 2) + (wide ? LSL64 : LSL32), n = BITS(10, 6);
    if (!n) {
        o->op = flags ? (sub ? (wide ? SUBS64 : SUBS32) : (wide ? ADDS64 : ADDS32)) : (sub ? (wide ? SUB64 : SUB32) : (wide ? ADD64 : ADD32));
        if (flags && sub) pair_with_branch(o, page, next, offset);
        return;
    }
    o->mask = (uint16_t)kind;
    o->aux = (uint16_t)n;
    o->op = flags ? (sub ? (wide ? SUBSX64 : SUBSX32) : (wide ? ADDSX64 : ADDSX32)) : (sub ? (wide ? SUBX64 : SUBX32) : (wide ? ADDX64 : ADDX32));
    if (o->op == ADDX64 && kind == LSL64) o->op = ADDL64;
}

static void data_immediate(struct insn *o, uint32_t w, uint32_t offset, const struct code *page, const g32 *next) {
    bool wide = BIT(31);
    unsigned rd = BITS(0, 5), rn = BITS(5, 5), opc = BITS(29, 2);
    switch (BITS(23, 3)) {
    case 0: case 1: {                       /* ADR, ADRP: from the start of the page */
        int64_t distance = sext(BITS(5, 19) << 2 | BITS(29, 2), 21);
        o->op = ADR;
        o->rd = to(rd);
        o->imm = wide ? (offset & ~0xfffll) + distance * 4096 : offset + distance;
        return;
    }
    case 2: {                               /* ADD, SUB */
        int64_t v = (int64_t)BITS(10, 12) << (BIT(22) ? 12 : 0);
        o->rn = sp(rn);
        o->imm = v;
        if (BIT(29)) {
            o->rd = to(rd);
            o->op = BIT(30) ? (wide ? SUBSI64 : SUBSI32) : (wide ? ADDSI64 : ADDSI32);
            if (BIT(30)) pair_with_branch(o, page, next, offset);
            return;
        }
        o->rd = sp(rd);
        if (BIT(30)) o->imm = -v;
        o->op = wide ? ADDI64 : ADDI32;
        return;
    }
    case 4: {                               /* AND, ORR, EOR, ANDS */
        uint64_t v;
        if (!bit_mask(BIT(22), BITS(16, 6), BITS(10, 6), wide, &v)) return;
        o->rn = zr(rn);
        o->rd = opc == 3 ? to(rd) : sp(rd);
        o->imm = (int64_t)v;
        o->op = opc == 0 ? ANDI : opc == 1 ? (wide ? ORRI64 : ORRI32) : opc == 2 ? (wide ? EORI64 : EORI32) : (wide ? ANDSI64 : ANDSI32);
        if (opc == 1 && rn == 31) o->op = MOVI;
        return;
    }
    case 5: {                               /* MOVN, MOVZ, MOVK */
        unsigned shift = BITS(21, 2) * 16;
        uint64_t v = (uint64_t)BITS(5, 16) << shift;
        if (opc == 1 || (!wide && shift > 16)) return;
        o->rd = to(rd);
        if (opc == 3) { o->op = wide ? MOVK64 : MOVK32; o->off = (int32_t)BITS(5, 16); o->aux = (uint16_t)shift; return; }
        if (!opc) v = ~v;
        o->op = MOVI;
        o->imm = (int64_t)(wide ? v : (uint32_t)v);
        return;
    }
    case 6: {                               /* SBFM, BFM, UBFM */
        unsigned r = BITS(16, 6), s = BITS(10, 6), size = wide ? 64 : 32;
        if (opc == 3 || BIT(22) != BIT(31) || r >= size || s >= size) return;
        o->rn = zr(rn);
        o->rd = to(rd);
        unsigned width = s >= r ? s - r + 1 : s + 1;
        o->mask = (uint16_t)(64 - width);   /* ~0 >> mask is the field, moved to the bottom */
        o->aux = (uint16_t)(s >= r ? r : size - r);
        if (opc == 0) {
            o->mask = (uint16_t)(size - 1 - s);                         /* left, then right with the sign */
            o->aux = (uint16_t)(s >= r ? size - 1 - s + r : r - s - 1);
            o->op = wide ? SBFM64 : SBFM32;
            if (wide && r == 0 && s == 31) o->op = SXTW;
            if (wide && s == 63) { o->op = ASRI64; o->aux = (uint16_t)r; }
        } else if (opc == 1) o->op = s >= r ? (wide ? BFXIL64 : BFXIL32) : (wide ? BFI64 : BFI32);
        else {
            o->op = s >= r ? UBFX : UBFIZ;
            if (wide && s == 63) { o->op = LSRI64; o->aux = (uint16_t)r; }
            else if (wide && s + 1 == r) o->op = LSLI64;
        }
        return;
    }
    case 7: {                               /* EXTR */
        unsigned n = BITS(10, 6);
        if (opc || BIT(21) || BIT(22) != BIT(31) || (!wide && n >= 32)) return;
        o->rn = zr(rn);
        o->rm = zr(BITS(16, 5));
        o->rd = to(rd);
        o->aux = (uint16_t)n;
        o->op = wide ? EXTR64 : EXTR32;
        return;
    }
    }
}

static void data_register(struct insn *o, uint32_t w, uint32_t offset, const struct code *page, const g32 *next) {
    bool wide = BIT(31);
    unsigned opc = BITS(29, 2), amount = BITS(10, 6), third = BITS(10, 5);
    o->rn = zr(BITS(5, 5));
    o->rm = zr(BITS(16, 5));
    o->rd = to(BITS(0, 5));
    if (!BIT(28)) {
        if (!BIT(24)) {                     /* logical */
            if (!wide && amount >= 32) return;
            bool plain = !amount && !BIT(21);
            o->mask = (uint16_t)(BITS(22, 2) + (wide ? LSL64 : LSL32) + (BIT(21) ? INVERT : 0));
            o->aux = (uint16_t)amount;
            static const uint16_t simple[4][2] = {{ AND32, AND64 }, { ORR32, ORR64 }, { EOR32, EOR64 }, { ANDS32, ANDS64 }};
            static const uint16_t shifted[4][2] = {{ ANDX32, ANDX64 }, { ORRX32, ORRX64 }, { EORX32, EORX64 }, { ANDSX32, ANDSX64 }};
            o->op = (plain ? simple : shifted)[opc][wide];
            if (plain && opc == 1 && BITS(5, 5) == 31) o->op = wide ? MOV64 : MOV32;
        } else if (!BIT(21)) {              /* ADD and SUB with a shift */
            if (BITS(22, 2) == 3 || (!wide && amount >= 32)) return;
            add_sub(o, w, wide, BIT(30), BIT(29), page, next, offset);
        } else {                            /* with an extension */
            if (BITS(22, 2) || BITS(10, 3) > 4) return;
            o->rn = sp(BITS(5, 5));
            if (!BIT(29)) o->rd = sp(BITS(0, 5));
            o->mask = (uint16_t)(UXTB + BITS(13, 3));
            o->aux = (uint16_t)BITS(10, 3);
            static const uint16_t ops[4][2] = {{ ADDX32, ADDX64 }, { ADDSX32, ADDSX64 }, { SUBX32, SUBX64 }, { SUBSX32, SUBSX64 }};
            o->op = ops[opc][wide];
            if (o->op == ADDX64 && o->mask == UXTW) o->op = ADDUW64;
            if (o->op == ADDX64 && o->mask == SXTW_) o->op = ADDSW64;
        }
        return;
    }
    if (BIT(24)) {                          /* three sources */
        bool subtract = BIT(15);
        if (opc) return;
        o->aux = zr(third);
        switch (BITS(21, 3)) {
        case 0: o->op = subtract ? (wide ? MSUB64 : MSUB32) : (wide ? MADD64 : MADD32); return;
        case 1: if (wide) o->op = subtract ? SMSUBL : SMADDL; return;
        case 5: if (wide) o->op = subtract ? UMSUBL : UMADDL; return;
        case 6: if (wide && !subtract) o->op = UMULH; return;
        }
        return;
    }
    switch (BITS(21, 3)) {
    case 0:                                 /* ADC, SBC */
        if (amount || !wide) return;
        o->op = opc == 0 ? ADC64 : opc == 1 ? ADCS64 : opc == 2 ? SBC64 : SBCS64;
        return;
    case 2:                                 /* CCMP; CCMN is rare */
        if (!BIT(30) || !BIT(29) || BIT(10) || BIT(4)) return;
        o->off = (int32_t)BITS(16, 5);
        o->aux = (uint16_t)BITS(12, 4);
        o->mask = (uint16_t)BITS(0, 4);
        o->op = BIT(11) ? (wide ? CCMPI64 : CCMPI32) : (wide ? CCMP64 : CCMP32);
        return;
    case 4: {                               /* CSEL and relatives */
        static const uint16_t ops[4][2] = {{ CSEL32, CSEL64 }, { CSINC32, CSINC64 }, { CSINV32, CSINV64 }, { CSNEG32, CSNEG64 }};
        if (BIT(29) || BIT(11)) return;
        o->aux = (uint16_t)BITS(12, 4);
        o->op = ops[BIT(30) << 1 | BIT(10)][wide];
        return;
    }
    case 6:
        if (BIT(29)) return;
        if (BIT(30)) {                      /* one source */
            if (BITS(16, 5)) return;
            if (amount == 4) o->op = wide ? CLZ64 : CLZ32;
            else if (amount == 3 && wide) o->op = REV64;
            else if (amount == 2 && !wide) o->op = REV32;
            return;
        }
        switch (amount) {
        case 2: o->op = wide ? UDIV64 : UDIV32; return;
        case 3: o->op = wide ? SDIV64 : SDIV32; return;
        case 8: o->op = wide ? LSLV64 : LSLV32; return;
        case 9: o->op = wide ? LSRV64 : LSRV32; return;
        case 10: o->op = wide ? ASRV64 : ASRV32; return;
        case 11: o->op = wide ? RORV64 : RORV32; return;
        }
        return;
    }
}

static void branch(struct insn *o, uint32_t w, uint32_t offset, const struct code *page) {
    int64_t distance;
    unsigned rt = BITS(0, 5);
    if (BITS(26, 5) == 5) {                 /* B, BL */
        distance = sext(BITS(0, 26), 26) * 4;
        bool near = in_page(offset + distance);
        o->op = BIT(31) ? (near ? BL : BL_FAR) : (near ? B : B_FAR);
        if (near) { o->off = (int32_t)(distance * 4); o->aux = (uint16_t)(offset / 4 + 1); }
        else { o->imm = offset + distance; o->rm = (uint16_t)(offset / 4 + 1); }
    } else if (BITS(25, 6) == 0x1a) {       /* CBZ, CBNZ */
        distance = sext(BITS(5, 19), 19) * 4;
        if (!in_page(offset + distance)) return;
        o->rn = zr(rt);
        o->off = (int32_t)(distance * 4);
        o->op = BIT(31) ? (BIT(24) ? CBNZ64 : CBZ64) : (BIT(24) ? CBNZ32 : CBZ32);
    } else if (BITS(25, 6) == 0x1b) {       /* TBZ, TBNZ */
        distance = sext(BITS(5, 14), 14) * 4;
        if (!in_page(offset + distance)) return;
        o->rn = zr(rt);
        o->off = (int32_t)(distance * 4);
        o->aux = (uint16_t)(BIT(31) << 5 | BITS(19, 5));
        o->op = BIT(24) ? TBNZ : TBZ;
    } else if ((w & 0xff000010u) == 0x54000000u) {      /* B.cond */
        static const uint16_t ops[] = { B_EQ, B_NE, B_HS, B_LO, B_COND, B_COND, B_COND, B_COND, B_HI, B_LS, B_GE, B_LT, B_GT, B_LE, B, B };
        distance = sext(BITS(5, 19), 19) * 4;
        if (!in_page(offset + distance)) return;
        o->off = (int32_t)(distance * 4);
        o->aux = (uint16_t)BITS(0, 4);
        o->op = ops[BITS(0, 4)];
    } else if ((w & 0xff9ffc1fu) == 0xd61f0000u && BITS(21, 2) < 3) {   /* BR, BLR, RET */
        o->rn = zr(BITS(5, 5));
        o->rm = (uint16_t)(offset / 4 + 1);
        o->op = BITS(21, 2) == 1 ? BLR : BR;
    } else if ((w & 0xffffff00u) == 0xd5033f00u || (w & 0xfffff0ffu) == 0xd50330bfu || (w & 0xfffff0ffu) == 0xd503309fu || (w & 0xfffff0ffu) == 0xd50330dfu) {
        unsigned op2 = BITS(5, 3);
        if (rt != 31) return;
        if (op2 == 4 || op2 == 5) o->op = NOP;              /* DSB, DMB: memory is always in order here */
        if (op2 == 6) o->op = ISB;
    } else if (page->key & 1) {             /* at EL1 only: masking interrupts */
        if ((w & 0xfffff0ffu) == 0xd50340dfu) { o->op = DAIFSET; o->imm = (int64_t)BITS(8, 4) << 6; }
        if ((w & 0xfffff0ffu) == 0xd50340ffu) { o->op = DAIFCLR; o->imm = (int64_t)BITS(8, 4) << 6; }
        if ((w & 0xffffffe0u) == 0xd53b4220u) { o->op = MRS_DAIF; o->rd = to(rt); }
        if ((w & 0xffffffe0u) == 0xd51b4220u) { o->op = MSR_DAIF; o->rn = zr(rt); }
    }
}

/* Operation for a load or store of 1 << size bytes; what: 0 store, 1 load, 2 with the sign to 64 bits, 3 to 32 bits. */
static uint16_t transfer(unsigned size, unsigned what) {
    static const uint16_t ops[4][4] = {
        { STRB_I, LDRB_I, LDRSB64_I, LDRSB32_I }, { STRH_I, LDRH_I, LDRSH64_I, LDRSH32_I }, { STR32_I, LDR32_I, LDRSW_I, SLOW }, { STR64_I, LDR64_I, SLOW, SLOW }};
    return ops[size][what];
}
enum { FORM_I, FORM_PRE, FORM_POST, FORM_R, FORM_X };
static void load_store(struct insn *o, uint32_t w, uint32_t offset, const struct code *page) {
    unsigned size = BITS(30, 2), what = BITS(22, 2), rt = BITS(0, 5), rn = BITS(5, 5);
    if (BIT(26)) return;                    /* floating point registers */
    uint16_t check = rn == 31 && (page->key & 2) ? 15 : 0;
    if (BITS(27, 3) == 5) {                 /* pairs */
        static const uint16_t ops[4][2] = {{ STP32_I, LDP32_I }, { SLOW, LDPSW_I }, { STP64_I, LDP64_I }, { SLOW, SLOW }};
        static const uint16_t forms[4] = { FORM_I, FORM_POST, FORM_I, FORM_PRE };
        uint16_t op = ops[size][BIT(22)];
        unsigned mode = BITS(23, 2);
        if (op == SLOW || (size == 1 && !mode)) return;
        bool load = BIT(22);
        o->rn = sp(rn);
        o->mask = check;
        o->rd = load ? to(rt) : zr(rt);
        o->rm = load ? to(BITS(10, 5)) : zr(BITS(10, 5));
        o->off = (int32_t)(sext(BITS(15, 7), 7) * (size == 2 ? 8 : 4));
        o->op = (uint16_t)(op + forms[mode]);
        return;
    }
    if (BITS(27, 3) == 3 && !BIT(24)) {     /* from an address near the program counter */
        o->rd = to(rt);
        o->imm = offset + sext(BITS(5, 19), 19) * 4;
        if (size == 3) o->op = NOP;         /* PRFM */
        else o->op = size == 0 ? LDRL32 : size == 1 ? LDRL64 : LDRLSW;
        return;
    }
    if (BITS(27, 3) != 7) return;           /* exclusive and ordered ones */
    uint16_t op = transfer(size, what);
    bool prefetch = size == 3 && what == 2;
    if (op == SLOW && !prefetch) return;
    unsigned form;
    if (BIT(24)) {                          /* an unsigned distance */
        form = FORM_I;
        o->off = (int32_t)(BITS(10, 12) << size);
    } else if (!BIT(21)) {
        o->off = (int32_t)sext(BITS(12, 9), 9);
        if (BITS(10, 2) == 2) return;       /* with the rights of a program */
        form = BITS(10, 2) == 0 ? FORM_I : BITS(10, 2) == 1 ? FORM_POST : FORM_PRE;
        if (prefetch && form != FORM_I) return;
    } else {                                /* a register as distance */
        unsigned option = BITS(13, 3);
        if (BITS(10, 2) != 2 || !(option & 2)) return;
        o->rm = zr(BITS(16, 5));
        o->aux = (uint16_t)(BIT(12) ? size : 0);
        o->off = UXTB + (int32_t)option;
        form = option == 3 ? FORM_R : FORM_X;
    }
    if (prefetch) { o->op = NOP; return; }
    o->rn = sp(rn);
    o->mask = check;
    o->rd = what ? to(rt) : zr(rt);
    o->op = (uint16_t)(op + form);
}

/* The loop of memcpy: ldrb w9, [x1], #1; subs x2, x2, #1; strb w9, [x8], #1; b.ne to the start. */
static bool copy_loop(struct insn *o, uint32_t w, uint32_t offset, const g32 *next) {
    if ((w & 0xfffffc00u) != 0x38401400u || !next || offset + 16 > PAGE_SIZE) return false;
    unsigned t = w & 31, s = BITS(5, 5);
    uint32_t count = next[0], store = next[1];
    unsigned n = count & 31, d = store >> 5 & 31;
    if (count != (0xf1000400u | n << 5 | n) || (store & 0xfffffc1fu) != (0x38001400u | t) || next[2] != 0x54ffffa1u) return false;
    if (t == 31 || s == 31 || n == 31 || d == 31 || t == s || t == n || t == d || s == n || s == d || n == d) return false;
    o->op = COPY8;
    o->rd = sp(d);
    o->rn = sp(s);
    o->rm = sp(n);
    o->aux = sp(t);
    o->off = 0;
    return true;
}

void decode(struct insn *o, uint32_t w, uint32_t offset, const struct code *page, const g32 *next) {
    *o = (struct insn){ .op = SLOW };
    switch (BITS(25, 4)) {
    case 8: case 9: data_immediate(o, w, offset, page, next); break;
    case 10: case 11: branch(o, w, offset, page); break;
    case 5: case 13: data_register(o, w, offset, page, next); break;
    case 4: case 6: case 12: case 14:
        if (!copy_loop(o, w, offset, next)) load_store(o, w, offset, page);
        break;
    }
    if (o->op == SLOW) o->off = (int32_t)w;
}
