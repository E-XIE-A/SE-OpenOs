/* SE OpenOS generic AArch64 QEMU-virt kernel. NOT an iPhone kernel: never flash it. */
#include "kernel.h"
#include "file.h"
#include "screen.h"
#include "perm.h"
#include "net.h"

static struct boot_info info;

static void overflow_thread(void *arg) { (void)arg; crash_overflow(); }

/* Never returns, so it can set the stack guard that every other function checks. */
__attribute__((no_stack_protector)) void kernel_main(void) {
    uart_init();
    trap_init();
    bool known = fdt_read(P2V(RAM_BASE), &info);
    const char *args = clock_option(screen_option(known ? info.bootargs : ""));       /* first of all, because the console has lines as long as the screen is wide */
    kprintf("\nSE OpenOS generic AArch64 kernel\nBuild: alpha-" OPENOS_VERSION "\n");
    kprintf("This is a generic QEMU kernel, not iPhone firmware.\n");
    if (!known) panic("no valid device tree at 0x%lx", RAM_BASE);
    if (info.ram_base != RAM_BASE) panic("unexpected RAM base 0x%lx", info.ram_base);

    pmm_init(info.ram_base, info.ram_size, V2P((uintptr_t)__kernel_end));
    kprintf("[ok] memory: %lu MiB, %lu pages free\n", info.ram_size >> 20, pmm_free_count());
    vmm_init(info.ram_base, pmm_total() * PAGE_SIZE);
    kprintf("[ok] virtual memory: 16 KiB pages, code read-only, data no-execute\n");
    sched_init();
    perm_random_init((const void *)P2V(RAM_BASE), __builtin_bswap32(*(const uint32_t *)P2V(RAM_BASE + 4)));   /* fdt_read checked the size */
    __stack_chk_guard = perm_random64() << 8;   /* a zero byte first stops string copies */
    proc_init();
    input_init();
    timer_init();
    irq_enable();
    kprintf("[ok] scheduler and %u Hz timer\n", TICK_HZ);

    kprintf("[ok] processes: up to %d, %lu KiB each\n", MAX_PROCS, PROC_PAGE_LIMIT * PAGE_SIZE / 1024);

    klog("boot: SE OpenOS Alpha " OPENOS_VERSION);
    klog("boot: memory %lu MiB, %lu pages free", info.ram_size >> 20, pmm_free_count());
    klog("boot: scheduler, timer, console input and processes started");
    storage_init();
    perm_audit_init();
    net_init();
    const char *mode = args;
    screen_init(!mode[0]);

    if (streq(mode, "test=all")) {
        int failures = selftest_run();
        perm_audit_flush();
        kprintf("RESULT: %s\n", failures ? "FAIL" : "PASS");
        power_off();
    } else if (streq(mode, "test=fault")) {
        *(volatile uint64_t *)0xdead0000UL = 1;
    } else if (streq(mode, "test=undefined")) {
        __asm__ volatile("udf #0");
    } else if (streq(mode, "test=overflow")) {
        crash_overflow();
    } else if (streq(mode, "test=thread-overflow")) {
        thread_join(thread_create("deep", overflow_thread, NULL));
    } else if (streq(mode, "test=panic")) {
        panic("requested by the test runner");
    } else if (streq(mode, "test=panic-broken")) {
        kprintf("Removing the serial port, then stopping.\n");
        vmm_unmap(UART_BASE);               /* every attempt to report anything now faults again */
        panic("nobody can read this");
    } else if (storage_boot_test(mode) || perm_boot_test(mode) || lab_boot_test(mode)) {
        power_off();
    } else if (mode[0]) {
        panic("unknown boot argument '%s'", mode);
    }
    console_run();
}
