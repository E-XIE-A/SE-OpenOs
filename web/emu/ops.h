/* The operations of the inner loop. Suffix 64 or 32: width of the operands. */
#ifndef EMU_OPS_H
#define EMU_OPS_H

/* One line for each kind of load and store: name, type in memory, size, how it becomes 64 bits. */
#define LOADS(X) X(LDR64, g64, 3, (uint64_t)) X(LDR32, g32, 2, (uint64_t)) X(LDRH, g16, 1, (uint64_t)) X(LDRB, g8, 0, (uint64_t)) \
    X(LDRSW, g32, 2, (uint64_t)(int64_t)(int32_t)) X(LDRSH64, g16, 1, (uint64_t)(int64_t)(int16_t)) X(LDRSB64, g8, 0, (uint64_t)(int64_t)(int8_t)) \
    X(LDRSH32, g16, 1, (uint64_t)(uint32_t)(int32_t)(int16_t)) X(LDRSB32, g8, 0, (uint64_t)(uint32_t)(int32_t)(int8_t))
#define STORES(X) X(STR64, g64, 3, ) X(STR32, g32, 2, ) X(STRH, g16, 1, ) X(STRB, g8, 0, )
#define PAIRS(X) X(LDP64, g64, 3, (uint64_t)) X(LDP32, g32, 2, (uint64_t)) X(LDPSW, g32, 2, (uint64_t)(int64_t)(int32_t))
#define PAIR_STORES(X) X(STP64, g64, 3, ) X(STP32, g32, 2, )

/* Conditions that a comparison followed by a branch needs: name, number, test of the two operands. */
#define SIGNED(v) ((int64_t)(v))
#define CONDITIONS(X) X(EQ, 0, a == b) X(NE, 1, a != b) X(HS, 2, a >= b) X(LO, 3, a < b) X(HI, 8, a > b) X(LS, 9, a <= b) \
    X(GE, 10, SIGNED(a) >= SIGNED(b)) X(LT, 11, SIGNED(a) < SIGNED(b)) X(GT, 12, SIGNED(a) > SIGNED(b)) X(LE, 13, SIGNED(a) <= SIGNED(b))

#define ADDRESSED(name, ...) name##_I, name##_PRE, name##_POST, name##_R, name##_X,
#define PAIRED(name, ...) name##_I, name##_PRE, name##_POST,
#define BRANCHED(name, ...) B_##name, CMPI64_##name, CMPI32_##name, CMP64_##name, CMP32_##name,

enum op {
    UNDECODED, PAGE_END, SLOW, NOP,
    MOVI, ADR, MOVK64, MOVK32,
    ADDI64, ADDI32, ADDSI64, ADDSI32, SUBSI64, SUBSI32,
    ADD64, ADD32, SUB64, SUB32, ADDS64, ADDS32, SUBS64, SUBS32,
    ADDL64, ADDUW64, ADDSW64,                               /* the second operand is shifted, or 32 bits wide and shifted */
    ADDX64, ADDX32, SUBX64, SUBX32, ADDSX64, ADDSX32, SUBSX64, SUBSX32,     /* any shift or extension */
    ANDI, ORRI64, ORRI32, EORI64, EORI32, ANDSI64, ANDSI32,
    MOV64, MOV32, AND64, ORR64, EOR64, AND32, ORR32, EOR32, ANDS64, ANDS32,
    ANDX64, ANDX32, ORRX64, ORRX32, EORX64, EORX32, ANDSX64, ANDSX32,
    LSLI64, LSRI64, ASRI64, UBFX, UBFIZ, SXTW, SBFM64, SBFM32, BFI64, BFI32, BFXIL64, BFXIL32, EXTR64, EXTR32,
    LSLV64, LSRV64, ASRV64, RORV64, LSLV32, LSRV32, ASRV32, RORV32,
    MADD64, MADD32, MSUB64, MSUB32, SMADDL, UMADDL, SMSUBL, UMSUBL, UMULH, UDIV64, UDIV32, SDIV64, SDIV32,
    ADC64, ADCS64, SBC64, SBCS64, REV64, REV32, CLZ64, CLZ32,
    CSEL64, CSINC64, CSINV64, CSNEG64, CSEL32, CSINC32, CSINV32, CSNEG32,
    CCMP64, CCMPI64, CCMP32, CCMPI32,
    B, B_FAR, BL, BL_FAR, BR, BLR, B_COND,
    CBZ64, CBNZ64, CBZ32, CBNZ32, TBZ, TBNZ,
    LDRL64, LDRL32, LDRLSW,
    DAIFSET, DAIFCLR, MRS_DAIF, MSR_DAIF, ISB,
    COPY8,                                                  /* a loop that copies bytes one at a time */
    CONDITIONS(BRANCHED)
    LOADS(ADDRESSED) STORES(ADDRESSED) PAIRS(PAIRED) PAIR_STORES(PAIRED)
    OP_COUNT
};
/* How ADDX and its relatives change the second operand: insn.mask holds one of these, insn.aux the distance. */
enum { LSL64 = 0, LSR64, ASR64, ROR64, LSL32, LSR32, ASR32, ROR32, UXTB, UXTH, UXTW, UXTX, SXTB, SXTH, SXTW_, SXTX, INVERT = 16 };
#endif
