/* GICv2 interrupt controller and the ARM virtual timer (interrupt 27). */
#include "kernel.h"

#define TIMER_IRQ 27u
static volatile uint64_t tick_count, irq_count;
static uint64_t interval, next_deadline;

void timer_init(void) {
    mmio32(GICD_BASE) = 0;
    mmio32(GICD_BASE + 0x400 + (TIMER_IRQ & ~3u)) = 0x80808080u;    /* priority */
    mmio32(GICD_BASE + 0x100) = 1u << TIMER_IRQ;                    /* enable */
    mmio32(GICC_BASE + 0x004) = 0xff;                               /* accept all priorities */
    mmio32(GICC_BASE) = 1;
    mmio32(GICD_BASE) = 1;

    interval = read_sysreg(cntfrq_el0) / TICK_HZ;
    if (!interval) panic("timer frequency is zero");
    next_deadline = read_sysreg(cntvct_el0) + interval;
    write_sysreg(cntv_cval_el0, next_deadline);
    write_sysreg(cntv_ctl_el0, 1);
    isb();
}

void irq_handler(struct trapframe *frame) {
    (void)frame;
    uint32_t ack = mmio32(GICC_BASE + 0x00c), id = ack & 0x3ff;
    if (id >= 1020) return;                                         /* spurious */
    if (id != TIMER_IRQ) panic("unexpected interrupt %u", id);
    irq_count++;
    /* Absolute deadlines: a late interrupt never makes the clock drift. */
    do { tick_count++; next_deadline += interval; } while (read_sysreg(cntvct_el0) >= next_deadline);
    write_sysreg(cntv_cval_el0, next_deadline);
    isb();
    mmio32(GICC_BASE + 0x010) = ack;                                /* done, before any switch */
    sched_tick();
}
void timer_pause(void) {
    if (mmio32(GICD_BASE + 0x300) >> TIMER_IRQ & 1) mmio32(GICC_BASE + 0x010) = TIMER_IRQ;   /* stopped inside the handler */
    write_sysreg(cntv_cval_el0, read_sysreg(cntvct_el0) + read_sysreg(cntfrq_el0) / 50);
    isb();
    __asm__ volatile("wfi");                /* a masked interrupt still ends this */
}
uint64_t ticks(void) { return tick_count; }
uint64_t timer_irqs(void) { return irq_count; }
