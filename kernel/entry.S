/*
 * SE OpenOS generic AArch64/QEMU-virt entry point and exception vectors.
 * This is not an Apple A13 boot entry and is not iPhone firmware.
 */
#define FRAME_SIZE 304

.equ KERNEL_BASE, 0xfffffff000000000
.equ PTE_AF, 1 << 10
.equ PTE_SH, 3 << 8

.section .text.boot, "ax"
.global _start
.type _start, %function
/* Runs at physical addresses with the MMU off until .Lhigh. */
_start:
    /* Only the core whose whole affinity value is 0 may touch shared memory. */
    mrs  x0, mpidr_el1
    ldr  x1, =0xff00ffffff
    and  x0, x0, x1
    cbnz x0, .Lpark
    msr  daifset, #0xf

    mrs  x0, CurrentEL
    cmp  x0, #4
    adr  x1, .Lbad_el
    b.ne early_fail
    mrs  x0, id_aa64mmfr0_el1
    ubfx x0, x0, #20, #4
    adr  x1, .Lbad_granule
    cbz  x0, early_fail

    adrp x0, __bss_start
    add  x0, x0, :lo12:__bss_start
    adrp x1, __bss_end
    add  x1, x1, :lo12:__bss_end
.Lclear_bss:
    cmp  x0, x1
    b.hs .Lbss_done
    str  xzr, [x0], #8
    b    .Lclear_bss
.Lbss_done:

    /* One temporary table serves both halves: 32 MiB blocks for devices and the
     * start of RAM. vmm_init replaces it with protected 16 KiB pages. */
    adrp x2, boot_root
    ldr  x0, =(0x08000000 | PTE_AF | (3 << 53) | 1)
    str  x0, [x2, #(4 * 8)]
    ldr  x0, =(0x40000000 | PTE_AF | PTE_SH | (1 << 2) | 1)
    str  x0, [x2, #(32 * 8)]
    /* These writes bypassed the caches. Drop any stale lines before the caches go on. */
    dsb  sy
    adrp x0, __bss_start
    adrp x1, __bss_end
1:  dc   ivac, x0
    add  x0, x0, #16
    cmp  x0, x1
    b.lo 1b
    mov  x0, #0xff00                /* MAIR 0: device, 1: normal write-back */
    msr  mair_el1, x0
    /* 36-bit halves, 16 KiB pages, write-back walks, 36-bit physical, ASID from TTBR0 */
    ldr  x0, =(28 | 1 << 8 | 1 << 10 | 3 << 12 | 2 << 14 | 28 << 16 | 1 << 24 | 1 << 26 | 3 << 28 | 1 << 30 | 1 << 32)
    msr  tcr_el1, x0
    msr  ttbr0_el1, x2
    msr  ttbr1_el1, x2
    msr  cpacr_el1, xzr             /* no floating point anywhere */
    msr  cntkctl_el1, xzr           /* user code cannot read the timer */
    mov  x0, #(1 << 12)
    msr  mdscr_el1, x0              /* no debug channel for user code, no debug events */
    mrs  x0, id_aa64dfr0_el1        /* no performance counters for user code, if there are any */
    ubfx x0, x0, #8, #4
    sub  x0, x0, #1
    cmp  x0, #14
    b.hs 1f
    msr  pmuserenr_el0, xzr
1:  msr  tpidr_el0, xzr
    msr  tpidrro_el0, xzr
    dsb  sy
    isb
    tlbi vmalle1
    ic   iallu
    dsb  nsh
    isb
    mrs  x0, sctlr_el1
    ldr  x1, =(1 | 1 << 2 | 1 << 3 | 1 << 4 | 1 << 12)          /* MMU, caches, SP checks */
    orr  x0, x0, x1
    /* Off for user code: DAIF, cache ops, WFI/WFE. SPAN off: PAN returns on every trap.
     * Alignment checks, WXN and big-endian data have no fixed reset value: off here. */
    ldr  x1, =(1 << 1 | 1 << 19 | 1 << 24 | 1 << 25)
    bic  x0, x0, x1
    ldr  x1, =(1 << 9 | 1 << 14 | 1 << 15 | 1 << 16 | 1 << 18 | 1 << 19 | 1 << 23 | 1 << 26)
    bic  x0, x0, x1
    msr  sctlr_el1, x0
    isb
    ldr  x0, =.Lhigh
    br   x0
.Lhigh:
    ldr  x0, =__stack_top
    mov  sp, x0
    mov  x29, xzr
    mov  x30, xzr
    bl   kernel_main
.Lpark:
    wfi                             /* wfe is a busy loop in QEMU: a parked core used a whole host core */
    b    .Lpark
.size _start, . - _start

/* x1 = message. Print it with the MMU off, then power off through PSCI. */
early_fail:
    mov  x2, #0x09000000
1:  ldrb w0, [x1], #1
    cbz  w0, 2f
    str  w0, [x2]
    b    1b
2:  movz w0, #0x8400, lsl #16
    movk w0, #8
    mrs  x1, CurrentEL
    cmp  x1, #4
    b.eq 3f
    smc  #0
    b    .Lpark
3:  hvc  #0
    b    .Lpark
.Lbad_el: .asciz "\r\nKERNEL PANIC: expected to start at EL1\r\n"
.Lbad_granule: .asciz "\r\nKERNEL PANIC: CPU has no 16K page support; use cortex-a76\r\n"
.balign 4

/* void switch_kernel_root(uint64_t new_root, uint64_t empty_root)
 * Break-before-make for the whole upper half, run from the low identity map. */
.global switch_kernel_root
switch_kernel_root:
    adr  x2, 1f
    ldr  x3, =KERNEL_BASE
    sub  x2, x2, x3
    br   x2
1:  msr  ttbr1_el1, x1
    isb
    tlbi vmalle1
    dsb  nsh
    isb
    msr  ttbr1_el1, x0
    isb
    ret
.ltorg

.section .bss
.balign 16384
.global boot_root
boot_root: .skip 16384
.balign 16
fault_scratch: .skip 16

.text
.macro SAVE_GPRS
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
.endm
.macro LOAD_X2_X30
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
.endm

/*
 * Kernel faults switch to a dedicated stack, so a kernel stack overflow can still
 * be reported. TPIDR_EL1 and fault_scratch hold the two registers needed to do it.
 */
.macro FAULT_VECTOR kind
    .balign 0x80
    msr  tpidr_el1, x0
    adrp x0, fault_scratch
    add  x0, x0, :lo12:fault_scratch
    str  x1, [x0]
    mov  x1, sp
    str  x1, [x0, #8]
    adrp x0, __fault_stack_top
    add  x0, x0, :lo12:__fault_stack_top
    mov  sp, x0
    mov  x0, #\kind
    b    fault_common
.endm

.text
.balign 0x800
.global exception_vectors
exception_vectors:
    FAULT_VECTOR 0
    FAULT_VECTOR 1
    FAULT_VECTOR 2
    FAULT_VECTOR 3
    FAULT_VECTOR 4
    .balign 0x80
    b    irq_entry
    FAULT_VECTOR 6
    FAULT_VECTOR 7
    .balign 0x80
    b    el0_sync
    .balign 0x80
    b    el0_irq
    FAULT_VECTOR 10
    FAULT_VECTOR 11
    FAULT_VECTOR 12
    FAULT_VECTOR 13
    FAULT_VECTOR 14
    FAULT_VECTOR 15
    .balign 0x80

fault_common:
    sub  sp, sp, #FRAME_SIZE
    str  x0, [sp, #288]
    adrp x0, fault_scratch
    ldr  x1, [x0, :lo12:fault_scratch]
    mrs  x0, tpidr_el1
    SAVE_GPRS
    adrp x0, fault_scratch
    add  x0, x0, :lo12:fault_scratch
    ldr  x0, [x0, #8]
    mrs  x1, elr_el1
    stp  x0, x1, [sp, #248]
    mrs  x0, spsr_el1
    mrs  x1, esr_el1
    stp  x0, x1, [sp, #264]
    mrs  x0, far_el1
    str  x0, [sp, #280]
    mov  x0, sp
    bl   fault_handler
    /* Reached only for faults a probe asked for. */
    ldr  x1, [sp, #256]
    msr  elr_el1, x1
    ldr  x0, [sp, #264]
    msr  spsr_el1, x0
    LOAD_X2_X30
    ldp  x0, x1, [sp, #0]
    msr  tpidr_el1, x0
    ldr  x0, [sp, #248]
    mov  sp, x0
    mrs  x0, tpidr_el1
    eret

irq_entry:
    sub  sp, sp, #FRAME_SIZE
    SAVE_GPRS
    add  x0, sp, #FRAME_SIZE
    mrs  x1, elr_el1
    stp  x0, x1, [sp, #248]
    mrs  x0, spsr_el1
    str  x0, [sp, #264]
    mov  x0, sp
    bl   irq_handler
    ldr  x1, [sp, #256]
    msr  elr_el1, x1
    ldr  x0, [sp, #264]
    msr  spsr_el1, x0
    LOAD_X2_X30
    ldp  x0, x1, [sp, #0]
    add  sp, sp, #FRAME_SIZE
    eret

/* Traps from user mode. SP_EL1 is the process's own kernel stack. */
.macro EL0_ENTRY
    sub  sp, sp, #FRAME_SIZE
    SAVE_GPRS
    mrs  x0, sp_el0
    mrs  x1, elr_el1
    stp  x0, x1, [sp, #248]
    mrs  x0, spsr_el1
    mrs  x1, esr_el1
    stp  x0, x1, [sp, #264]
    mrs  x0, far_el1
    str  x0, [sp, #280]
    mov  x29, xzr
    mov  x0, sp
.endm
el0_sync:
    EL0_ENTRY
    bl   user_trap
    b    el0_return
el0_irq:
    EL0_ENTRY
    bl   irq_handler
el0_return:
    msr  daifset, #2
    bl   user_return_check
    ldp  x0, x1, [sp, #248]
    msr  sp_el0, x0
    msr  elr_el1, x1
    ldr  x0, [sp, #264]
    msr  spsr_el1, x0
    LOAD_X2_X30
    ldp  x0, x1, [sp, #0]
    add  sp, sp, #FRAME_SIZE
    eret
.global enter_user
enter_user:
    mov  sp, x0
    b    el0_return

/* void context_switch(uint64_t *save_sp, uint64_t load_sp) */
.global context_switch
context_switch:
    stp  x29, x30, [sp, #-96]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    mov  x9, sp
    str  x9, [x0]
    mov  sp, x1
    ldp  x19, x20, [sp, #16]
    ldp  x21, x22, [sp, #32]
    ldp  x23, x24, [sp, #48]
    ldp  x25, x26, [sp, #64]
    ldp  x27, x28, [sp, #80]
    ldp  x29, x30, [sp], #96
    ret

/* First code a new thread runs: x19 = entry, x20 = argument. */
.global thread_trampoline
thread_trampoline:
    msr  daifclr, #2
    mov  x0, x20
    mov  x29, xzr
    blr  x19
    bl   thread_exit

/* Leaf probes. On a fault the handler returns to x30 with x0 = 1. */
.global raw_store
raw_store:
    str  xzr, [x0]
    mov  x0, #0
    ret
.global raw_load
raw_load:
    ldr  x1, [x0]
    mov  x0, #0
    ret
.global raw_exec
raw_exec:
    br   x0
.global probe_target
probe_target:
    mov  x0, #0
    ret

/* uint64_t reg_spin(uint64_t seed, uint64_t loops): number of corrupted registers. */
.global reg_spin
reg_spin:
    stp  x29, x30, [sp, #-112]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    str  x0, [sp, #96]
.irp n, 2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    add  x\n, x0, #\n
.endr
1:  subs x1, x1, #1
    b.ne 1b
    mov  x1, #0
    ldr  x0, [sp, #96]
.irp n, 2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    sub  x\n, x\n, #\n
    cmp  x\n, x0
    cinc x1, x1, ne
.endr
    mov  x0, x1
    ldp  x19, x20, [sp, #16]
    ldp  x21, x22, [sp, #32]
    ldp  x23, x24, [sp, #48]
    ldp  x25, x26, [sp, #64]
    ldp  x27, x28, [sp, #80]
    ldp  x29, x30, [sp], #112
    ret

/* uint64_t reg_yield(uint64_t seed): registers corrupted across a voluntary switch. */
.global reg_yield
reg_yield:
    stp  x29, x30, [sp, #-112]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    str  x0, [sp, #96]
.irp n, 19,20,21,22,23,24,25,26,27,28
    add  x\n, x0, #\n
.endr
    bl   thread_yield
    ldr  x0, [sp, #96]
    mov  x1, #0
.irp n, 19,20,21,22,23,24,25,26,27,28
    sub  x\n, x\n, #\n
    cmp  x\n, x0
    cinc x1, x1, ne
.endr
    mov  x0, x1
    ldp  x19, x20, [sp, #16]
    ldp  x21, x22, [sp, #32]
    ldp  x23, x24, [sp, #48]
    ldp  x25, x26, [sp, #64]
    ldp  x27, x28, [sp, #80]
    ldp  x29, x30, [sp], #112
    ret
