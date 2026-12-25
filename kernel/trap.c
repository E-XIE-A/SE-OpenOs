/* Exception reporting. Unexpected faults are described in full, then the kernel stops. */
#include "screen.h"

extern char exception_vectors[];
extern uint64_t raw_store(uint64_t), raw_load(uint64_t), raw_exec(uint64_t);
volatile uint64_t probe_esr, probe_far;
static volatile bool probe_active, reporting;

void trap_init(void) {
    write_sysreg(vbar_el1, (uintptr_t)exception_vectors);
    isb();
}

static bool probe(uint64_t (*fn)(uint64_t), uint64_t addr) {
    uint64_t flags = irq_save();
    probe_esr = probe_far = 0;
    probe_active = true;
    uint64_t faulted = fn(addr);
    probe_active = false;
    irq_restore(flags);
    return !faulted;
}
bool probe_store(uint64_t a) { return probe(raw_store, a); }
bool probe_load(uint64_t a) { return probe(raw_load, a); }
bool probe_exec(uint64_t a) { return probe(raw_exec, a); }

static const char *class_name(uint64_t ec) {
    switch (ec) {
    case 0x00: return "undefined instruction";
    case 0x07: return "floating point use (not supported yet)";
    case 0x01: case 0x18: return "privileged instruction";
    case 0x0e: return "illegal execution state";
    case 0x15: return "system call";
    case 0x20: case 0x21: return "instruction fetch fault";
    case 0x22: return "misaligned program counter";
    case 0x24: case 0x25: return "memory access fault";
    case 0x26: return "misaligned stack pointer";
    case 0x3c: return "breakpoint";
    default: return "unrecognised exception";
    }
}
static const char *status_name(uint64_t fsc) {
    switch (fsc >> 2 & 0xf) {
    case 0: return "address size fault";
    case 1: return "address is not mapped";
    case 2: return "access flag fault";
    case 3: return "permission denied";
    case 4: return "external abort";
    case 8: return "misaligned address";
    default: return "other";
    }
}

static bool is_access(uint64_t ec) { return ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25; }
void describe_fault(const struct trapframe *f) {
    uint64_t ec = f->esr >> 26 & 0x3f;
    kprintf("%s", class_name(ec));
    if (is_access(ec)) {
        const char *op = ec <= 0x21 ? "execute" : (f->esr >> 6 & 1) ? "write" : "read";
        kprintf(", %s at 0x%016lx: %s", op, f->far, status_name(f->esr & 0x3f));
    }
    kprintf(" (PC 0x%lx)\n", f->elr);
}

static void backtrace(const struct trapframe *f) {
    kprintf("Call trace: 0x%lx", f->elr);
    uint64_t fp = f->x[29];
    for (int i = 0; i < 8 && fp && !(fp & 7) && vmm_mapped(fp) && vmm_mapped(fp + 8); i++) {
        uint64_t *rec = (uint64_t *)(uintptr_t)fp;
        if (!rec[1]) break;
        kprintf(" 0x%lx", rec[1]);
        if (rec[0] <= fp) break;            /* frames must move up the stack */
        fp = rec[0];
    }
    kprintf("\n");
}

void fault_handler(struct trapframe *f) {
    static const char *const sources[] = {"sync", "irq", "fiq", "serror"};
    uint64_t ec = f->esr >> 26 & 0x3f;
    if (probe_active && f->kind == 4) {
        probe_active = false;
        probe_esr = f->esr;
        probe_far = f->far;
        f->x[0] = 1;
        f->elr = f->x[30];
        return;
    }
    if (reporting) panic("second fault while reporting a fault (ELR 0x%lx FAR 0x%lx)", f->elr, f->far);
    reporting = true;

    kprintf("\n=== KERNEL FAULT ===\n");
    panic_from = console_term()->line - 1;
    kprintf("Cause:   ");
    describe_fault(f);
    kprintf("Vector:  %lu (%s)\n", f->kind, sources[f->kind & 3]);
    const char *owner = is_access(ec) ? sched_guard_owner(f->far) : NULL;
    if (owner) kprintf("Reason:  STACK OVERFLOW in thread '%s'\n", owner);
    kprintf("Thread:  %s\n", sched_current_name());
    const int in_line = console_term()->cols >= 72 ? 3 : console_term()->cols >= 46 ? 2 : 1;     /* registers, so that none is cut in two */
    kprintf("ELR 0x%016lx%sSP  0x%016lx%sSPSR 0x%lx  ESR 0x%lx\n", f->elr, in_line > 1 ? "  " : "\n", f->sp, in_line > 2 ? "  " : "\n", f->spsr, f->esr);
    for (int i = 0; i < 31; i++)
        kprintf("x%02d 0x%016lx%s", i, f->x[i], i % in_line == in_line - 1 || i == 30 ? "\n" : "  ");
    backtrace(f);
    panic("unrecoverable fault");
}
