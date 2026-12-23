/* Program entry: main(arg, leftovers). leftovers is nonzero if the kernel left
 * anything in a register, which would be an information leak. */
.section .text.start, "ax"
.global _start
_start:
.irp n, 2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    orr  x1, x1, x\n
.endr
    mrs  x2, tpidr_el0
    orr  x1, x1, x2
    mrs  x2, tpidrro_el0
    orr  x1, x1, x2
    mov  x19, x0
    mov  x20, x1
    bl   perm_guard_init
    mov  x0, x19
    mov  x1, x20
    bl   main
    mov  x8, #0
    svc  #0

/* uint64_t reg_check(uint64_t seed, uint64_t loops): corrupted registers after a
 * spin (preemption) and a yield system call. */
.text
.global reg_check
reg_check:
    stp  x29, x30, [sp, #-112]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    stp  x0, x1, [sp, #96]
    msr  tpidr_el0, x0
.irp n, 2,3,4,5,6,7,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    add  x\n, x0, #\n
.endr
1:  subs x1, x1, #1
    b.ne 1b
    mov  x8, #3
    svc  #0
    mov  x1, #0
    ldr  x0, [sp, #96]
.irp n, 2,3,4,5,6,7,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    sub  x\n, x\n, #\n
    cmp  x\n, x0
    cinc x1, x1, ne
.endr
    mrs  x2, tpidr_el0
    cmp  x2, x0
    cinc x1, x1, ne
    mov  x0, x1
    ldp  x19, x20, [sp, #16]
    ldp  x21, x22, [sp, #32]
    ldp  x23, x24, [sp, #48]
    ldp  x25, x26, [sp, #64]
    ldp  x27, x28, [sp, #80]
    ldp  x29, x30, [sp], #112
    ret
