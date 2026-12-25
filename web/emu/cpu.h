/* Shared by the parts of the emulator. Hosts use emu.h only. */
#ifndef EMU_CPU_H
#define EMU_CPU_H
#include "emu.h"

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define COLD        __attribute__((noinline, cold))

#define PAGE_SHIFT  14u                     /* the only page size: 16 KiB */
#define PAGE_SIZE   (1u << PAGE_SHIFT)
#define PAGE_LOW    (PAGE_SIZE - 1u)
#define PAGE_TAG    (~(uint64_t)PAGE_LOW)
#define RAM_BASE    0x40000000u
#define TICK_NS     16u                     /* 62.5 MHz, like QEMU */

/* Guest memory is little-endian and may be unaligned. */
typedef uint8_t  g8  __attribute__((may_alias));
typedef uint16_t g16 __attribute__((may_alias, aligned(1)));
typedef uint32_t g32 __attribute__((may_alias, aligned(1)));
typedef uint64_t g64 __attribute__((may_alias, aligned(1)));

/* ---- a decoded instruction ---- */
/* Registers are byte offsets into cpu.x, so that no shift is needed when it runs. */
struct insn {
    uint16_t op, rd, rn, rm;
    union {
        int64_t imm;
        struct { int32_t off; uint16_t mask, aux; };   /* loads and stores: mask finds a misaligned stack pointer */
    };
};
#define PAGE_INSNS (PAGE_SIZE / 4)
struct code {                               /* one decoded page */
    struct insn insn[PAGE_INSNS + 1];       /* the last one leaves the page */
    uint32_t page;                          /* number of the RAM page, or ~0 */
    uint32_t key;                           /* what the decoding depended on: exception level, stack check */
};

/* ---- the processor ---- */
enum { REG_SP = 31, REG_ZERO = 32, REG_SINK = 33 };
enum { FLAGS_NZCV, FLAGS_SUB, FLAGS_ADD, FLAGS_LOGIC }; /* how fa and fb give the condition flags */
#define PS_D (1u << 9)
#define PS_A (1u << 8)
#define PS_I (1u << 7)
#define PS_F (1u << 6)
#define PS_DAIF (PS_D | PS_A | PS_I | PS_F)

struct tlb_entry {                          /* virtual page to host memory; a tag with low bits set never matches */
    uint64_t read, write;
    uintptr_t add;
    uint64_t unused;
};
#define TLB_SIZE 256u
#define TLB_NONE 1u
struct code_entry { uint64_t tag; struct code *code; };
#define CODE_TLB 64u

struct cpu {
    uint64_t x[34];                         /* 31: the stack pointer in use, 32: always 0, 33: results nobody wants */
    uint64_t fa, fb;                        /* the last operands that set the flags; 32-bit ones moved up by 32 */
    uint32_t fk;                            /* FLAGS_...; for FLAGS_NZCV, fa holds them in bits 31 to 28 */
    int32_t budget;                         /* bytes of decoded instructions until the next look at time and interrupts */
    uint32_t el, spsel, daif;               /* daif: PS_ bits */
    bool pan, il, waiting, off, reset;
    bool irq;                               /* the interrupt controller wants attention */
    uint64_t pc;                            /* valid outside the inner loop */
    uint64_t page_va;                       /* of the page being executed */
    struct code *page;
    uint64_t tmp;                           /* what mem_load read */
    struct { uint32_t esr; uint64_t far; bool has_far; } exc;   /* the exception to raise */
    uint64_t sp_el[2];                      /* the stack pointers not in use */
    /* registers */
    uint64_t sctlr, actlr, cpacr, ttbr[2], tcr, mair, amair, spsr, elr, esr, far, afsr[2], par, vbar, contextidr;
    uint64_t tpidr[2], tpidrro, cntkctl, cntfrq, csselr, mdscr, oslsr, osdlr;
    uint64_t cntv_cval, cntp_cval;
    uint32_t cntv_ctl, cntp_ctl;
    uint64_t dbg[4][16];
    /* the exclusive monitor */
    bool excl; uint32_t excl_size; uint64_t excl_pa;
    uint64_t taken;                         /* instructions, counted when the budget is filled up */
    int32_t filled;
};
extern struct cpu cpu;
extern struct tlb_entry tlb[2][TLB_SIZE];
extern struct code_entry code_tlb[2][CODE_TLB];

/* ---- interp.c ---- */
void cpu_loop(void);                        /* runs from cpu.pc until the budget is used up or cpu.waiting */
/* ---- decode.c ---- */
void decode(struct insn *out, uint32_t word, uint32_t offset, const struct code *page, const g32 *next);
uint32_t code_key(void);

/* ---- mmu.c ---- */
extern uint8_t *ram;
extern uint64_t ram_size;
enum access { ACCESS_READ, ACCESS_WRITE, ACCESS_EXEC };
#define FAULT 0x100                         /* set in every fault status, because 0 is one of them */
/* These return false after filling in cpu.exc. size is 0 to 3 for 1 to 8 bytes. */
bool mem_load(uint64_t va, unsigned size);
bool mem_store(uint64_t va, unsigned size, uint64_t value);
bool mem_load_as(uint64_t va, unsigned size, unsigned el, bool aligned);
bool mem_store_as(uint64_t va, unsigned size, uint64_t value, unsigned el, bool aligned);
bool mem_check(uint64_t va, unsigned size, enum access how, unsigned el, bool aligned, uint64_t *pa);  /* no access yet */
#define FS_ALIGNMENT (FAULT | 0x21)
bool mem_fault(uint64_t va, enum access how, int status);   /* fills in cpu.exc and returns false */
struct code *mem_code(uint64_t va);         /* the decoded page at cpu.pc's page, or NULL */
struct place { uint64_t pa; bool device; uint8_t memory; bool shared; };    /* memory: the byte from MAIR */
int mem_translate(uint64_t va, enum access how, unsigned el, bool pan, struct place *out);     /* 0 or a fault status */
void mem_reset(void);
void tlb_flush(void);
void tlb_flush_page(uint64_t va);
void tlb_flush_low(void);                   /* everything of the lower half */
void tlb_check_pan(void);                   /* call when cpu.pan or cpu.el has changed */
void picture_track(uint64_t pa, uint64_t n);    /* stop direct writes to these pages, to see the next one */
void code_flush(void);                      /* decoded instructions depend on something that changed */
void ram_changed(uint64_t pa, uint64_t n);  /* a device wrote there */
uint8_t *ram_at(uint64_t pa, uint64_t n);   /* host address of guest memory, or NULL if any of it is not RAM */
extern uint8_t ram_touched[EMU_MAX_RAM >> PAGE_SHIFT];   /* written since the picture was last taken */

/* ---- sysreg.c ---- */
enum outcome { DONE, RAISE, JUMP, WAIT };   /* RAISE: cpu.exc is filled in. JUMP: cpu.pc has changed. WAIT: stop the loop */
enum outcome exec_slow(uint32_t word);      /* everything the inner loop leaves out; cpu.pc is valid */
void cpu_reset(void);
void cpu_raise(void);                       /* enter the exception in cpu.exc, returning to cpu.pc */
void cpu_interrupt(void);
uint32_t flags_get(void);                   /* NZCV in bits 31 to 28 */
static inline void flags_set(uint32_t nzcv) { cpu.fk = FLAGS_NZCV; cpu.fa = nzcv & 0xf0000000u; }
bool condition(unsigned cond);
enum outcome undefined(void);
uint64_t mul_high(uint64_t a, uint64_t b);
bool bit_mask(unsigned n, unsigned immr, unsigned imms, bool wide, uint64_t *out);  /* the immediates of AND, ORR and EOR */
#define EC_UNDEFINED  0x00u
#define EC_WFX        0x01u
#define EC_FP         0x07u
#define EC_ILLEGAL    0x0eu
#define EC_SVC        0x15u
#define EC_SYSTEM     0x18u
#define EC_FETCH      0x20u                 /* +1 from the same level */
#define EC_PC         0x22u
#define EC_DATA       0x24u
#define EC_SP         0x26u
#define EC_BRK        0x3cu
#define ESR(ec, iss)  ((uint32_t)(ec) << 26 | 1u << 25 | (uint32_t)(iss))

/* ---- board.c ---- */
uint64_t ticks_now(void);                   /* the counter of the generic timer */
void timers_update(void);                   /* sets the interrupt lines of the timers */
uint64_t timers_next(void);                 /* counter value of the next event, or ~0 */
bool device_read(uint64_t pa, unsigned size, uint64_t *value);      /* false: nothing is there */
bool device_write(uint64_t pa, unsigned size, uint64_t value);
uint64_t psci(uint32_t function, uint64_t a1);
/* ---- gic.c ---- */
#define IRQ_TIMER_V 27u
#define IRQ_TIMER_P 30u
#define IRQ_UART    33u
#define IRQ_RTC     34u
#define IRQ_VIRTIO  48u
void gic_reset(void);
void gic_line(unsigned id, bool high);
uint32_t gicd_read(uint32_t offset, unsigned size);
void gicd_write(uint32_t offset, unsigned size, uint32_t value);
uint32_t gicc_read(uint32_t offset);
void gicc_write(uint32_t offset, uint32_t value);
/* ---- uart.c, rtc and fw_cfg in board.c ---- */
void uart_reset(void);
uint32_t uart_read(uint32_t offset);
void uart_write(uint32_t offset, uint32_t value);
void fwcfg_reset(bool screen);
uint64_t fwcfg_read(uint32_t offset, unsigned size);
void fwcfg_write(uint32_t offset, unsigned size, uint64_t value);
/* ---- virtio.c ---- */
void virtio_reset_all(const struct emu_config *config);
uint32_t virtio_read(uint32_t offset, unsigned size);
void virtio_write(uint32_t offset, unsigned size, uint32_t value);
/* ---- fdt.c ---- */
size_t fdt_build(uint8_t *out, size_t room, const struct emu_config *config);   /* 0: does not fit */

/* End the inner loop at the next jump: there may be an interrupt, or the code has changed. */
static inline void cpu_attention(void) { if (cpu.budget >= 0) { cpu.filled -= cpu.budget + 1; cpu.budget = -1; } }

void *memcpy(void *restrict to, const void *restrict from, size_t n);
void *memmove(void *to, const void *from, size_t n);
void *memset(void *to, int value, size_t n);
#endif
