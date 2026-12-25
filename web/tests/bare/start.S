/* Entry, page tables, exception vectors and the few lines that run one slot. EL1 only. */
.section .text.boot, "ax"
.global _start
_start:
    ldr  x0, =stack_top
    mov  sp, x0
    ldr  x0, =vectors
    msr  vbar_el1, x0
    bl   main
1:  mov  x0, #0x84000000
    add  x0, x0, #8
    hvc  #0
    b    1b

/* void mmu_on(uint64_t root) */
.global mmu_on
mmu_on:
    ldr  x1, =0x44ff00            /* 0: device, 1: normal, 2: normal without cache */
    msr  mair_el1, x1
    ldr  x1, =(28 | 1 << 8 | 1 << 10 | 3 << 12 | 2 << 14 | 28 << 16 | 1 << 24 | 1 << 26 | 3 << 28 | 1 << 30 | 2 << 32)
    msr  tcr_el1, x1
    msr  ttbr0_el1, x0
    msr  ttbr1_el1, x0
    isb
    tlbi vmalle1
    dsb  sy
    isb
    mrs  x1, sctlr_el1
    ldr  x2, =(1 | 1 << 2 | 1 << 12 | 1 << 14 | 1 << 23)
    orr  x1, x1, x2
    bic  x1, x1, #(1 << 19)
    bic  x1, x1, #2
    msr  sctlr_el1, x1
    isb
    ret

/* void run(const uint32_t *slot, struct state *s): x19 state, x21 way back, x18-x30 are never touched by a slot */
.global run
run:
    stp  x29, x30, [sp, #-96]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    mov  x19, x1
    mov  x20, x0
    adr  x21, back
    ldp  x2, x3, [x19, #144]
    msr  sp_el0, x2
    msr  nzcv, x3
    ldp  x0, x1, [x19, #0]
    ldp  x2, x3, [x19, #16]
    ldp  x4, x5, [x19, #32]
    ldp  x6, x7, [x19, #48]
    ldp  x8, x9, [x19, #64]
    ldp  x10, x11, [x19, #80]
    ldp  x12, x13, [x19, #96]
    ldp  x14, x15, [x19, #112]
    ldp  x16, x17, [x19, #128]
    msr  spsel, #0
    br   x20
back:
    msr  spsel, #1
    stp  x0, x1, [x19, #0]
    stp  x2, x3, [x19, #16]
    stp  x4, x5, [x19, #32]
    stp  x6, x7, [x19, #48]
    stp  x8, x9, [x19, #64]
    stp  x10, x11, [x19, #80]
    stp  x12, x13, [x19, #96]
    stp  x14, x15, [x19, #112]
    stp  x16, x17, [x19, #128]
    mrs  x3, nzcv
    mrs  x2, sp_el0
    stp  x2, x3, [x19, #144]
    ldp  x19, x20, [sp, #16]
    ldp  x21, x22, [sp, #32]
    ldp  x23, x24, [sp, #48]
    ldp  x25, x26, [sp, #64]
    ldp  x27, x28, [sp, #80]
    ldp  x29, x30, [sp], #96
    ret

/* uint64_t probe(uint64_t address, int how, struct state *): 0 load, 1 store, 2 jump, 3 and 4 as a program. */
.global probe
probe:
    stp  x19, x21, [sp, #-32]!
    str  x30, [sp, #16]
    mov  x19, x2
    adr  x21, 5f
    stp  xzr, xzr, [x19, #160]
    cbz  x1, 1f
    cmp  x1, #1
    b.eq 2f
    cmp  x1, #2
    b.eq 3f
    cmp  x1, #3
    b.eq 4f
    sttr xzr, [x0]
    b    5f
1:  ldr  x0, [x0]
    b    5f
2:  str  xzr, [x0]
    b    5f
3:  br   x0
4:  ldtr x0, [x0]
5:  ldr  x30, [sp, #16]
    ldp  x19, x21, [sp], #32
    ret

/* uint64_t as_user(uint64_t entry, uint64_t x0, struct state *): runs until the first exception. */
.global as_user
as_user:
    stp  x19, x21, [sp, #-32]!
    str  x30, [sp, #16]
    mov  x19, x2
    adr  x21, 1f
    msr  elr_el1, x0
    mov  x3, #0x3c0
    msr  spsr_el1, x3
    mov  x0, x1
    eret
1:  ldr  x30, [sp, #16]
    ldp  x19, x21, [sp], #32
    ret

.macro REPORT mode
    .balign 0x80
    stp  x0, x1, [sp, #-16]!
    mrs  x0, esr_el1
    mrs  x1, far_el1
    stp  x0, x1, [x19, #160]
    mrs  x0, elr_el1
    mrs  x1, spsr_el1
    stp  x0, x1, [x19, #176]
    msr  elr_el1, x21
.if \mode
    and  x1, x1, #0xf0000000
    orr  x1, x1, #0x3c0
    orr  x1, x1, #0x5
    msr  spsr_el1, x1
.endif
    b    leave
.endm
.balign 0x800
vectors:
    REPORT 0                        /* from a slot, on sp_el0 */
    .balign 0x200
    REPORT 0                        /* from bare.c itself */
    .balign 0x200
    REPORT 1                        /* from a program */
    .balign 0x800
leave:
    ldp  x0, x1, [sp], #16
    eret

.section .user, "ax"
.balign 16384
.global user_code
user_code:
    .word 0
    .balign 16384
