/* The inner loop: runs decoded instructions until the budget is used up, or something happens that
 * the loop leaves to the rest (an interrupt to look at, waiting, switching off). */
#include "cpu.h"
#include "ops.h"

#define X(offset) (*(uint64_t *)(void *)((char *)cpu.x + (offset)))
#define RD X(i->rd)
#define RN X(i->rn)
#define RM X(i->rm)
#define W(v) ((uint64_t)(uint32_t)(v))
#define HERE (cpu.page_va + (uint64_t)(((uintptr_t)i - (uintptr_t)cpu.page->insn) / sizeof *i * 4))
#define NEXT { i++; continue; }
#define SPEND (cpu.budget -= (int32_t)((uintptr_t)i - (uintptr_t)start) + (int32_t)sizeof *i)
/* Jump within the page. distance is in bytes of decoded instructions. */
#define HOP(distance) { SPEND; i = (const struct insn *)(const void *)((const char *)i + (distance)); start = i; \
    if (UNLIKELY(cpu.budget < 0)) goto stop; continue; }
#define FLAGS(kind, a_, b_) (cpu.fk = (kind), cpu.fa = (a_), cpu.fb = (b_))

/* The second operand of ADDX and its relatives. */
static __attribute__((noinline)) uint64_t operand(const struct insn *i) {
    uint64_t v = RM;
    unsigned n = i->aux;
    switch (i->mask & 15) {
    case LSL64: case LSL32: v <<= n; break;
    case LSR64: v >>= n; break;
    case ASR64: v = (uint64_t)((int64_t)v >> n); break;
    case ROR64: v = v >> n | v << (-n & 63); break;
    case LSR32: v = (uint32_t)v >> n; break;
    case ASR32: v = (uint64_t)((int32_t)v >> n); break;
    case ROR32: v = (uint32_t)v >> n | (uint32_t)v << (-n & 31); break;
    case UXTB: v = (uint64_t)(uint8_t)v << n; break;
    case UXTH: v = (uint64_t)(uint16_t)v << n; break;
    case UXTW: v = (uint64_t)(uint32_t)v << n; break;
    case SXTB: v = (uint64_t)(int64_t)(int8_t)v << n; break;
    case SXTH: v = (uint64_t)(int64_t)(int16_t)v << n; break;
    case SXTW_: v = (uint64_t)(int64_t)(int32_t)v << n; break;
    default: v <<= n; break;                /* UXTX, SXTX */
    }
    return i->mask & INVERT ? ~v : v;
}
static uint64_t distance(const struct insn *i) {        /* of a load or store: only the forms with 32 bits or SXTX come here */
    uint64_t v = RM;
    return (i->off == UXTW ? W(v) : i->off == SXTW_ ? (uint64_t)(int64_t)(int32_t)v : v) << i->aux;
}

uint32_t flags_get(void) {
    uint64_t a = cpu.fa, b = cpu.fb, r;
    bool c, v;
    switch (cpu.fk) {
    case FLAGS_SUB: r = a - b; c = a >= b; v = ((a ^ b) & (a ^ r)) >> 63; break;
    case FLAGS_ADD: r = a + b; c = r < a; v = (~(a ^ b) & (a ^ r)) >> 63; break;
    case FLAGS_LOGIC: r = a; c = v = false; break;
    default: return (uint32_t)a;
    }
    return (uint32_t)(r >> 63) << 31 | (uint32_t)!r << 30 | (uint32_t)c << 29 | (uint32_t)v << 28;
}
bool condition(unsigned cond) {
    uint64_t a = cpu.fa, b = cpu.fb;
    if (cpu.fk == FLAGS_SUB) switch (cond) {
#define TEST(name, number, test) case number: return test;
        CONDITIONS(TEST)
    }
    uint32_t f = flags_get();
    bool n = f >> 31, z = f >> 30 & 1, c = f >> 29 & 1, v = f >> 28 & 1, yes = true;
    switch (cond >> 1) {
    case 0: yes = z; break;
    case 1: yes = c; break;
    case 2: yes = n; break;
    case 3: yes = v; break;
    case 4: yes = c && !z; break;
    case 5: yes = n == v; break;
    case 6: yes = n == v && !z; break;
    }
    return cond & 1 && cond != 15 ? !yes : yes;
}

/* Where memory accesses go: straight to the host's memory when the page is known, else to mmu.c. */
#define ENTRY(va) ((struct tlb_entry *)(void *)((char *)pages + ((va) >> (PAGE_SHIFT - 5) & (TLB_SIZE - 1) << 5)))
_Static_assert(sizeof(struct tlb_entry) == 32, "the shift above");
#define LOAD(type, size, va, extend, out) { \
    struct tlb_entry *e = ENTRY(va); \
    if (LIKELY(e->read == (((va) + sizeof(type) - 1) & PAGE_TAG))) out = extend *(const type *)((uintptr_t)(va) + e->add); \
    else { if (!mem_load(va, size)) goto fault; out = extend (type)cpu.tmp; } }
#define STORE(type, size, va, value) { \
    struct tlb_entry *e = ENTRY(va); \
    if (LIKELY(e->write == (((va) + sizeof(type) - 1) & PAGE_TAG))) *(type *)((uintptr_t)(va) + e->add) = (type)(value); \
    else if (!mem_store(va, size, value)) goto fault; }
#define CHECK_STACK if (UNLIKELY(RN & i->mask)) goto stack;

#define LOAD_FORMS(name, type, size, extend) \
    case name##_I: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off, v; LOAD(type, size, va, extend, v) RD = v; NEXT } \
    case name##_PRE: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off, v; LOAD(type, size, va, extend, v) RN = va; RD = v; NEXT } \
    case name##_POST: { CHECK_STACK uint64_t va = RN, v; LOAD(type, size, va, extend, v) RN = va + (uint64_t)(int64_t)i->off; RD = v; NEXT } \
    case name##_R: { CHECK_STACK uint64_t va = RN + (RM << i->aux), v; LOAD(type, size, va, extend, v) RD = v; NEXT } \
    case name##_X: { CHECK_STACK uint64_t va = RN + distance(i), v; LOAD(type, size, va, extend, v) RD = v; NEXT }
#define STORE_FORMS(name, type, size, unused) \
    case name##_I: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off; STORE(type, size, va, RD) NEXT } \
    case name##_PRE: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off; STORE(type, size, va, RD) RN = va; NEXT } \
    case name##_POST: { CHECK_STACK uint64_t va = RN; STORE(type, size, va, RD) RN = va + (uint64_t)(int64_t)i->off; NEXT } \
    case name##_R: { CHECK_STACK uint64_t va = RN + (RM << i->aux); STORE(type, size, va, RD) NEXT } \
    case name##_X: { CHECK_STACK uint64_t va = RN + distance(i); STORE(type, size, va, RD) NEXT }

/* Two at once. Neither register changes unless both accesses work. */
#define LOAD_TWO(type, size, extend) \
    struct tlb_entry *e = ENTRY(va); \
    uint64_t v, u; \
    if (LIKELY(e->read == ((va + 2 * sizeof(type) - 1) & PAGE_TAG))) { \
        const type *p = (const type *)((uintptr_t)va + e->add); \
        v = extend p[0]; u = extend p[1]; \
    } else { \
        if (!mem_load(va, size)) goto fault; \
        v = extend (type)cpu.tmp; \
        if (!mem_load(va + sizeof(type), size)) goto fault; \
        u = extend (type)cpu.tmp; \
    }
#define STORE_TWO(type, size) \
    struct tlb_entry *e = ENTRY(va); \
    if (LIKELY(e->write == ((va + 2 * sizeof(type) - 1) & PAGE_TAG))) { \
        type *p = (type *)((uintptr_t)va + e->add); \
        p[0] = (type)RD; p[1] = (type)RM; \
    } else if (!mem_store(va, size, RD) || !mem_store(va + sizeof(type), size, RM)) goto fault;
#define PAIR_FORMS(name, type, size, extend) \
    case name##_I: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off; LOAD_TWO(type, size, extend) RD = v; RM = u; NEXT } \
    case name##_PRE: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off; LOAD_TWO(type, size, extend) RN = va; RD = v; RM = u; NEXT } \
    case name##_POST: { CHECK_STACK uint64_t va = RN; LOAD_TWO(type, size, extend) RN = va + (uint64_t)(int64_t)i->off; RD = v; RM = u; NEXT }
#define PAIR_STORE_FORMS(name, type, size, unused) \
    case name##_I: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off; STORE_TWO(type, size) NEXT } \
    case name##_PRE: { CHECK_STACK uint64_t va = RN + (uint64_t)(int64_t)i->off; STORE_TWO(type, size) RN = va; NEXT } \
    case name##_POST: { CHECK_STACK uint64_t va = RN; STORE_TWO(type, size) RN = va + (uint64_t)(int64_t)i->off; NEXT }

/* Conditional branches, alone and right after a comparison. Kinds 1 and 3 of flags are subtractions, or
 * look like one with 0 as long as the carry does not matter. */
#define BRANCH_FORMS(name, number, test) \
    case B_##name: { \
        uint64_t a = cpu.fa, b = cpu.fb; \
        bool yes = cpu.fk == FLAGS_SUB ? test : condition(number); \
        if (yes) HOP(i->off) NEXT } \
    case CMPI64_##name: { uint64_t a = RN, b = (uint64_t)i->imm; COMPARED(a - b, test) } \
    case CMPI32_##name: { uint64_t a = RN << 32, b = (uint64_t)i->imm << 32; COMPARED((a - b) >> 32, test) } \
    case CMP64_##name: { uint64_t a = RN, b = RM; COMPARED(a - b, test) } \
    case CMP32_##name: { uint64_t a = RN << 32, b = RM << 32; COMPARED((a - b) >> 32, test) }
#define COMPARED(result, test) RD = result; FLAGS(FLAGS_SUB, a, b); i++; if (test) HOP(i->off) NEXT

#define CARRY (flags_get() >> 29 & 1)
static uint64_t add_carry(uint64_t a, uint64_t b, unsigned c) {     /* and the flags */
    uint64_t r = a + b + c;
    bool carry = c ? r <= a : r < a, over = (~(a ^ b) & (a ^ r)) >> 63;
    flags_set((uint32_t)(r >> 63) << 31 | (uint32_t)!r << 30 | (uint32_t)carry << 29 | (uint32_t)over << 28);
    return r;
}
void cpu_loop(void) {
    struct tlb_entry *pages = tlb[cpu.el];
    const struct insn *i, *start;
    uint64_t to = cpu.pc;

jump:                                       /* to an address, perhaps in another page */
    if (UNLIKELY(cpu.budget < 0)) { cpu.pc = to; return; }
    {
        const struct code_entry *c = &code_tlb[cpu.el][to >> PAGE_SHIFT & (CODE_TLB - 1)];
        struct code *page = c->code;
        if (UNLIKELY(c->tag != (to & (PAGE_TAG | 3)))) {
            cpu.pc = to;
            if (!(page = mem_code(to))) goto raise;
            to = cpu.pc;                    /* without the tag bits of a pointer */
        }
        cpu.page = page;
        cpu.page_va = to & PAGE_TAG;
        i = start = &page->insn[(to & PAGE_LOW) >> 2];
    }

    for (;;) switch (i->op) {
    case UNDECODED: {
        uint32_t at = (uint32_t)((uintptr_t)i - (uintptr_t)cpu.page->insn) / sizeof *i;
        const g32 *words = (const g32 *)(ram + ((uint64_t)cpu.page->page << PAGE_SHIFT)) + at;
        decode(&cpu.page->insn[at], words[0], at * 4, cpu.page, at + 1 < PAGE_INSNS ? words + 1 : NULL);
        continue;
    }
    case PAGE_END:
        cpu.budget -= (int32_t)((uintptr_t)i - (uintptr_t)start);
        to = cpu.page_va + PAGE_SIZE;
        goto jump;
    case SLOW:
        cpu.pc = HERE;
        SPEND;
        switch (exec_slow((uint32_t)i->off)) {
        case DONE: i++; start = i; if (UNLIKELY(cpu.budget < 0)) goto stop; continue;
        case RAISE: goto raise;
        case JUMP: pages = tlb[cpu.el]; to = cpu.pc; goto jump;
        case WAIT: return;
        }
        continue;
    case NOP: NEXT

    case MOVI: RD = (uint64_t)i->imm; NEXT
    case ADR: RD = cpu.page_va + (uint64_t)i->imm; NEXT
    case MOVK64: RD = (RD & ~(0xffffull << i->aux)) | (uint64_t)(uint32_t)i->off << i->aux; NEXT
    case MOVK32: RD = W((RD & ~(0xffffull << i->aux)) | (uint64_t)(uint32_t)i->off << i->aux); NEXT

    case ADDI64: RD = RN + (uint64_t)i->imm; NEXT
    case ADDI32: RD = W(RN + (uint64_t)i->imm); NEXT
    case ADDSI64: { uint64_t a = RN, b = (uint64_t)i->imm; FLAGS(FLAGS_ADD, a, b); RD = a + b; NEXT }
    case ADDSI32: { uint64_t a = RN << 32, b = (uint64_t)i->imm << 32; FLAGS(FLAGS_ADD, a, b); RD = (a + b) >> 32; NEXT }
    case SUBSI64: { uint64_t a = RN, b = (uint64_t)i->imm; FLAGS(FLAGS_SUB, a, b); RD = a - b; NEXT }
    case SUBSI32: { uint64_t a = RN << 32, b = (uint64_t)i->imm << 32; FLAGS(FLAGS_SUB, a, b); RD = (a - b) >> 32; NEXT }
    case ADD64: RD = RN + RM; NEXT
    case ADD32: RD = W(RN + RM); NEXT
    case SUB64: RD = RN - RM; NEXT
    case SUB32: RD = W(RN - RM); NEXT
    case ADDS64: { uint64_t a = RN, b = RM; FLAGS(FLAGS_ADD, a, b); RD = a + b; NEXT }
    case ADDS32: { uint64_t a = RN << 32, b = RM << 32; FLAGS(FLAGS_ADD, a, b); RD = (a + b) >> 32; NEXT }
    case SUBS64: { uint64_t a = RN, b = RM; FLAGS(FLAGS_SUB, a, b); RD = a - b; NEXT }
    case SUBS32: { uint64_t a = RN << 32, b = RM << 32; FLAGS(FLAGS_SUB, a, b); RD = (a - b) >> 32; NEXT }
    case ADDL64: RD = RN + (RM << i->aux); NEXT
    case ADDUW64: RD = RN + (W(RM) << i->aux); NEXT
    case ADDSW64: RD = RN + ((uint64_t)(int64_t)(int32_t)RM << i->aux); NEXT
    case ADDX64: RD = RN + operand(i); NEXT
    case ADDX32: RD = W(RN + operand(i)); NEXT
    case SUBX64: RD = RN - operand(i); NEXT
    case SUBX32: RD = W(RN - operand(i)); NEXT
    case ADDSX64: { uint64_t a = RN, b = operand(i); FLAGS(FLAGS_ADD, a, b); RD = a + b; NEXT }
    case ADDSX32: { uint64_t a = RN << 32, b = operand(i) << 32; FLAGS(FLAGS_ADD, a, b); RD = (a + b) >> 32; NEXT }
    case SUBSX64: { uint64_t a = RN, b = operand(i); FLAGS(FLAGS_SUB, a, b); RD = a - b; NEXT }
    case SUBSX32: { uint64_t a = RN << 32, b = operand(i) << 32; FLAGS(FLAGS_SUB, a, b); RD = (a - b) >> 32; NEXT }

    case ANDI: RD = RN & (uint64_t)i->imm; NEXT
    case ORRI64: RD = RN | (uint64_t)i->imm; NEXT
    case ORRI32: RD = W(RN | (uint64_t)i->imm); NEXT
    case EORI64: RD = RN ^ (uint64_t)i->imm; NEXT
    case EORI32: RD = W(RN ^ (uint64_t)i->imm); NEXT
    case ANDSI64: { uint64_t r = RN & (uint64_t)i->imm; FLAGS(FLAGS_LOGIC, r, 0); RD = r; NEXT }
    case ANDSI32: { uint64_t r = RN & (uint64_t)i->imm; FLAGS(FLAGS_LOGIC, r << 32, 0); RD = r; NEXT }
    case MOV64: RD = RM; NEXT
    case MOV32: RD = W(RM); NEXT
    case AND64: RD = RN & RM; NEXT
    case ORR64: RD = RN | RM; NEXT
    case EOR64: RD = RN ^ RM; NEXT
    case AND32: RD = W(RN & RM); NEXT
    case ORR32: RD = W(RN | RM); NEXT
    case EOR32: RD = W(RN ^ RM); NEXT
    case ANDS64: { uint64_t r = RN & RM; FLAGS(FLAGS_LOGIC, r, 0); RD = r; NEXT }
    case ANDS32: { uint64_t r = W(RN & RM); FLAGS(FLAGS_LOGIC, r << 32, 0); RD = r; NEXT }
    case ANDX64: RD = RN & operand(i); NEXT
    case ANDX32: RD = W(RN & operand(i)); NEXT
    case ORRX64: RD = RN | operand(i); NEXT
    case ORRX32: RD = W(RN | operand(i)); NEXT
    case EORX64: RD = RN ^ operand(i); NEXT
    case EORX32: RD = W(RN ^ operand(i)); NEXT
    case ANDSX64: { uint64_t r = RN & operand(i); FLAGS(FLAGS_LOGIC, r, 0); RD = r; NEXT }
    case ANDSX32: { uint64_t r = W(RN & operand(i)); FLAGS(FLAGS_LOGIC, r << 32, 0); RD = r; NEXT }

    case LSLI64: RD = RN << i->aux; NEXT
    case LSRI64: RD = RN >> i->aux; NEXT
    case ASRI64: RD = (uint64_t)((int64_t)RN >> i->aux); NEXT
    case UBFX: RD = RN >> i->aux & ~0ull >> i->mask; NEXT
    case UBFIZ: RD = (RN & ~0ull >> i->mask) << i->aux; NEXT
    case SXTW: RD = (uint64_t)(int64_t)(int32_t)RN; NEXT
    case SBFM64: RD = (uint64_t)((int64_t)(RN << i->mask) >> i->aux); NEXT
    case SBFM32: RD = W((int32_t)((uint32_t)RN << i->mask) >> i->aux); NEXT
    case BFI64: { uint64_t m = ~0ull >> i->mask; RD = (RD & ~(m << i->aux)) | (RN & m) << i->aux; NEXT }
    case BFI32: { uint64_t m = ~0ull >> i->mask; RD = W((RD & ~(m << i->aux)) | (RN & m) << i->aux); NEXT }
    case BFXIL64: { uint64_t m = ~0ull >> i->mask; RD = (RD & ~m) | (RN >> i->aux & m); NEXT }
    case BFXIL32: { uint64_t m = ~0ull >> i->mask; RD = W((RD & ~m) | (RN >> i->aux & m)); NEXT }
    case EXTR64: RD = RM >> i->aux | RN << 1 << (63 - i->aux); NEXT
    case EXTR32: RD = W((W(RM) | RN << 32) >> i->aux); NEXT
    case LSLV64: RD = RN << (RM & 63); NEXT
    case LSRV64: RD = RN >> (RM & 63); NEXT
    case ASRV64: RD = (uint64_t)((int64_t)RN >> (RM & 63)); NEXT
    case RORV64: { uint64_t v = RN; unsigned n = RM & 63; RD = v >> n | v << (-n & 63); NEXT }
    case LSLV32: RD = W((uint32_t)RN << (RM & 31)); NEXT
    case LSRV32: RD = W((uint32_t)RN >> (RM & 31)); NEXT
    case ASRV32: RD = W((int32_t)RN >> (RM & 31)); NEXT
    case RORV32: { uint32_t v = (uint32_t)RN; unsigned n = RM & 31; RD = W(v >> n | v << (-n & 31)); NEXT }

    case MADD64: RD = X(i->aux) + RN * RM; NEXT
    case MADD32: RD = W(X(i->aux) + RN * RM); NEXT
    case MSUB64: RD = X(i->aux) - RN * RM; NEXT
    case MSUB32: RD = W(X(i->aux) - RN * RM); NEXT
    case SMADDL: RD = X(i->aux) + (uint64_t)((int64_t)(int32_t)RN * (int32_t)RM); NEXT
    case UMADDL: RD = X(i->aux) + W(RN) * W(RM); NEXT
    case SMSUBL: RD = X(i->aux) - (uint64_t)((int64_t)(int32_t)RN * (int32_t)RM); NEXT
    case UMSUBL: RD = X(i->aux) - W(RN) * W(RM); NEXT
    case UMULH: RD = mul_high(RN, RM); NEXT
    case UDIV64: { uint64_t b = RM; RD = b ? RN / b : 0; NEXT }
    case UDIV32: { uint32_t b = (uint32_t)RM; RD = b ? (uint32_t)RN / b : 0; NEXT }
    case SDIV64: { int64_t a = (int64_t)RN, b = (int64_t)RM; RD = !b ? 0 : b == -1 ? 0 - (uint64_t)a : (uint64_t)(a / b); NEXT }
    case SDIV32: { int32_t a = (int32_t)RN, b = (int32_t)RM; RD = !b ? 0 : b == -1 ? 0u - (uint32_t)a : (uint32_t)(a / b); NEXT }
    case ADC64: { uint64_t r = RN + RM + CARRY; RD = r; NEXT }
    case ADCS64: { uint64_t r = add_carry(RN, RM, CARRY); RD = r; NEXT }
    case SBC64: { uint64_t r = RN + ~RM + CARRY; RD = r; NEXT }
    case SBCS64: { uint64_t r = add_carry(RN, ~RM, CARRY); RD = r; NEXT }
    case REV64: RD = __builtin_bswap64(RN); NEXT
    case REV32: RD = __builtin_bswap32((uint32_t)RN); NEXT
    case CLZ64: { uint64_t v = RN; RD = v ? (uint64_t)__builtin_clzll(v) : 64; NEXT }
    case CLZ32: { uint32_t v = (uint32_t)RN; RD = v ? (uint64_t)__builtin_clz(v) : 32; NEXT }

    case CSEL64: { bool yes = condition(i->aux); RD = yes ? RN : RM; NEXT }
    case CSINC64: { bool yes = condition(i->aux); RD = yes ? RN : RM + 1; NEXT }
    case CSINV64: { bool yes = condition(i->aux); RD = yes ? RN : ~RM; NEXT }
    case CSNEG64: { bool yes = condition(i->aux); RD = yes ? RN : 0 - RM; NEXT }
    case CSEL32: { bool yes = condition(i->aux); RD = W(yes ? RN : RM); NEXT }
    case CSINC32: { bool yes = condition(i->aux); RD = W(yes ? RN : RM + 1); NEXT }
    case CSINV32: { bool yes = condition(i->aux); RD = W(yes ? RN : ~RM); NEXT }
    case CSNEG32: { bool yes = condition(i->aux); RD = W(yes ? RN : 0 - RM); NEXT }
    case CCMP64: if (condition(i->aux)) FLAGS(FLAGS_SUB, RN, RM); else flags_set((uint32_t)i->mask << 28); NEXT
    case CCMPI64: if (condition(i->aux)) FLAGS(FLAGS_SUB, RN, (uint32_t)i->off); else flags_set((uint32_t)i->mask << 28); NEXT
    case CCMP32: if (condition(i->aux)) FLAGS(FLAGS_SUB, RN << 32, RM << 32); else flags_set((uint32_t)i->mask << 28); NEXT
    case CCMPI32: if (condition(i->aux)) FLAGS(FLAGS_SUB, RN << 32, (uint64_t)(uint32_t)i->off << 32); else flags_set((uint32_t)i->mask << 28); NEXT

    case B: HOP(i->off)
    case BL: cpu.x[30] = cpu.page_va + i->aux * 4u; HOP(i->off)
    case B_FAR: SPEND; to = cpu.page_va + (uint64_t)i->imm; goto jump;
    case BL_FAR: SPEND; cpu.x[30] = cpu.page_va + i->rm * 4u; to = cpu.page_va + (uint64_t)i->imm; goto jump;
    case BR: SPEND; to = RN; goto jump;
    case BLR: SPEND; to = RN; cpu.x[30] = cpu.page_va + i->rm * 4u; goto jump;
    case B_COND: if (condition(i->aux)) HOP(i->off) NEXT
    case CBZ64: if (!RN) HOP(i->off) NEXT
    case CBNZ64: if (RN) HOP(i->off) NEXT
    case CBZ32: if (!(uint32_t)RN) HOP(i->off) NEXT
    case CBNZ32: if ((uint32_t)RN) HOP(i->off) NEXT
    case TBZ: if (!(RN >> i->aux & 1)) HOP(i->off) NEXT
    case TBNZ: if (RN >> i->aux & 1) HOP(i->off) NEXT
    CONDITIONS(BRANCH_FORMS)

    case LDRL64: { uint64_t va = cpu.page_va + (uint64_t)i->imm, v; LOAD(g64, 3, va, (uint64_t), v) RD = v; NEXT }
    case LDRL32: { uint64_t va = cpu.page_va + (uint64_t)i->imm, v; LOAD(g32, 2, va, (uint64_t), v) RD = v; NEXT }
    case LDRLSW: { uint64_t va = cpu.page_va + (uint64_t)i->imm, v; LOAD(g32, 2, va, (uint64_t)(int64_t)(int32_t), v) RD = v; NEXT }
    LOADS(LOAD_FORMS)
    STORES(STORE_FORMS)
    PAIRS(PAIR_FORMS)
    PAIR_STORES(PAIR_STORE_FORMS)

    case DAIFSET: cpu.daif |= (uint32_t)i->imm; NEXT
    case MRS_DAIF: RD = cpu.daif; NEXT
    case DAIFCLR: cpu.daif &= ~(uint32_t)i->imm; goto unmasked;
    case MSR_DAIF: cpu.daif = (uint32_t)RN & PS_DAIF;
    unmasked:
        if (UNLIKELY(cpu.irq && !(cpu.daif & PS_I))) { SPEND; i++; goto stop; }
        NEXT
    case ISB: SPEND; to = HERE + 4; goto jump;     /* the page may have been written: look it up again */

    case COPY8: {                           /* as much of the loop as both pages and the count allow */
        uint64_t from = RN, into = RD, n = RM, v;
        struct tlb_entry *a = ENTRY(from), *b = ENTRY(into);
        cpu.budget -= (int32_t)((uintptr_t)i - (uintptr_t)start);
        start = i;
        if (a->read == (from & PAGE_TAG) && b->write == (into & PAGE_TAG)) {
            uint32_t most = PAGE_SIZE - (uint32_t)(from & PAGE_LOW), other = PAGE_SIZE - (uint32_t)(into & PAGE_LOW);
            if (other < most) most = other;
            if (n && n < most) most = (uint32_t)n;
            const g8 *p = (const g8 *)((uintptr_t)from + a->add);
            g8 *q = (g8 *)((uintptr_t)into + b->add);
            if ((uintptr_t)q - (uintptr_t)p >= most) memmove(q, p, most);
            else for (uint32_t k = 0; k < most; k++) q[k] = p[k];       /* it reads what it has just written */
            X(i->aux) = q[most - 1];
            RN = from + most;
            RD = into + most;
            RM = n - most;
            FLAGS(FLAGS_SUB, n - most + 1, 1);
            cpu.budget -= (int32_t)(most * 4 * sizeof *i);
            if (n == most) start = i += 4;
            if (UNLIKELY(cpu.budget < 0)) goto stop;
            continue;
        }
        LOAD(g8, 0, from, (uint64_t), v)    /* the first of its instructions, in the usual way */
        RN = from + 1;
        X(i->aux) = v;
        NEXT
    }
    default: __builtin_unreachable();
    }

stack:
    cpu.exc.esr = ESR(EC_SP, 0);
    cpu.exc.has_far = false;
fault:                                      /* cpu.exc says why */
    cpu.pc = HERE;
    SPEND;
raise:
    cpu_raise();
    pages = tlb[cpu.el];
    to = cpu.pc;
    goto jump;
stop:
    cpu.pc = HERE;
}
