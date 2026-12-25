/* SE OpenOS generic AArch64 kernel for QEMU "virt". NOT iPhone firmware. */
#ifndef SE_OPENOS_KERNEL_H
#define SE_OPENOS_KERNEL_H
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "syscall.h"

/* The kernel lives in the upper half: virtual = physical + KERNEL_BASE.
 * The lower half belongs to whichever process is running. */
#define KERNEL_BASE   0xfffffff000000000UL
#define P2V(pa)       ((uint64_t)(pa) + KERNEL_BASE)
#define V2P(va)       ((uint64_t)(va) - KERNEL_BASE)

/* QEMU virt physical addresses. None of these are iPhone addresses. */
#define RAM_BASE      0x40000000UL
#define UART_BASE     P2V(0x09000000UL)
#define RTC_BASE      P2V(0x09010000UL)
#define GICD_BASE     P2V(0x08000000UL)
#define GICC_BASE     P2V(0x08010000UL)

/* User address space */
#define USER_IMAGE_BASE  0x000400000UL
#define USER_IMAGE_END   0x100000000UL
#define USER_HEAP_BASE   0x400000000UL
#define USER_HEAP_END    0x800000000UL
#define USER_STACK_LOW   0xe00000000UL       /* the stack is at a random place between these two */
#define USER_STACK_TOP   0xff0000000UL
#define USER_STACK_PAGES 4u

#define PAGE_SHIFT    14u                 /* 16 KiB, matching Apple A-series platforms */
#define PAGE_SIZE     (1UL << PAGE_SHIFT)
#define PAGE_MASK     (PAGE_SIZE - 1UL)
#define TICK_HZ       100u

#define mmio32(a)     (*(volatile uint32_t *)(uintptr_t)(a))
#define read_sysreg(r) ({ uint64_t v_; __asm__ volatile("mrs %0, " #r : "=r"(v_)); v_; })
#define write_sysreg(r, v) __asm__ volatile("msr " #r ", %0" :: "r"((uint64_t)(v)))
#define isb()         __asm__ volatile("isb" ::: "memory")

static inline uint64_t irq_save(void) {
    uint64_t flags = read_sysreg(daif);
    __asm__ volatile("msr daifset, #2" ::: "memory");
    return flags;
}
static inline void irq_restore(uint64_t flags) {
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}
static inline void irq_enable(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }

/* Linker symbols */
extern char __kernel_start[], __text_end[], __rodata_start[], __rodata_end[];
extern char __data_start[], __kernel_end[];
extern char __boot_guard[], __stack_bottom[], __stack_top[], __fault_guard[], __fault_stack_top[];

/* lib.c */
void uart_init(void);
int uart_getc(void);                       /* -1 when nothing is waiting */
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void *memset(void *dst, int value, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
bool streq(const char *a, const char *b);
void console_write(const char *buf, size_t n);   /* unprintable bytes become '.' */
uint64_t psci_call(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3);
void power_off(void) __attribute__((noreturn));

/* fdt.c */
struct boot_info { uint64_t ram_base, ram_size; char bootargs[128]; };
bool fdt_read(uint64_t dtb, struct boot_info *out);

/* pmm.c: physical pages */
enum pmm_status { PMM_OK, PMM_BAD_ADDRESS, PMM_RESERVED, PMM_DOUBLE_FREE };
void pmm_init(uint64_t base, uint64_t size, uint64_t reserved_end);
uint64_t pmm_alloc(void);                  /* zeroed page, or 0 when out of memory */
uint64_t pmm_alloc_contig(size_t pages);
enum pmm_status pmm_free(uint64_t pa);
size_t pmm_total(void);
size_t pmm_free_count(void);
extern int64_t pmm_fail_after;             /* test hook: allocations left before failing; -1 = off */

/* vmm.c: page tables */
enum vm_kind { VM_CODE, VM_RODATA, VM_DATA, VM_DEVICE };
void vmm_init(uint64_t ram_base, uint64_t ram_size);
void vmm_map(uint64_t va, enum vm_kind kind);       /* kernel page at its linear address */
void vmm_unmap(uint64_t va);
bool vmm_mapped(uint64_t va);
/* User address spaces. Roots are physical addresses. */
uint64_t uvm_create(void);                          /* 0 when out of memory */
int uvm_map(uint64_t root, uint64_t va, uint64_t pa, enum vm_kind kind, size_t *tables);
uint64_t uvm_unmap(uint64_t root, uint64_t va);     /* physical page, or 0 */
bool uvm_lookup(uint64_t root, uint64_t va, bool write, uint64_t *pa);
uint64_t uvm_entry(uint64_t root, uint64_t va);      /* raw page entry, for tests */
void uvm_destroy(uint64_t root, uint64_t asid);
bool uvm_copy_in(uint64_t root, void *dst, uint64_t src, size_t n);
bool uvm_copy_out(uint64_t root, uint64_t dst, const void *src, size_t n);
void uvm_activate(uint64_t ttbr0);
uint64_t uvm_none(void);                            /* TTBR0 value with nothing mapped */
void sync_icache(uint64_t va, size_t n);

/* trap.c */
struct trapframe { uint64_t x[31], sp, elr, spsr, esr, far, kind, pad; } __attribute__((aligned(16)));   /* becomes SP */
_Static_assert(sizeof(struct trapframe) == 304, "must match FRAME_SIZE in entry.S");
void trap_init(void);
void panic(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
/* Attempt an access that may fault. Returns false if it faulted; probe_esr says why. */
bool probe_store(uint64_t addr);
bool probe_load(uint64_t addr);
bool probe_exec(uint64_t addr);
extern volatile uint64_t probe_esr, probe_far;
void enter_user(struct trapframe *frame) __attribute__((noreturn));

/* timer.c */
void timer_init(void);
void irq_handler(struct trapframe *frame);
void irq_attach(uint32_t id, void (*handler)(void));    /* for a device; the handler must quiet it */
uint64_t ticks(void);
uint64_t timer_irqs(void);
void timer_pause(void);                    /* wait about 20 ms with interrupts masked; panic only */

/* sched.c */
#define MAX_THREADS 32
struct process;
struct thread_info { int id; const char *name, *state; uint64_t switches, cpu_us; };
void sched_init(void);
int thread_create(const char *name, void (*entry)(void *), void *arg);  /* id, or -1 */
int thread_create_for(struct process *p, uint64_t ttbr0, const char *name, void (*entry)(void *), void *arg);
void thread_yield(void);
void thread_sleep(uint64_t n);
void thread_exit(void) __attribute__((noreturn));
void thread_join(int id);
void thread_block(const void *channel);    /* call with interrupts masked; recheck the condition and the kill flag before and after */
void thread_block_for(const void *channel, uint64_t n);     /* the same, for at most n ticks */
void thread_block_until(const void *channel, uint64_t tick);   /* the same, but at the latest until that tick; 0 = no limit */
void thread_wake(const void *channel);
void thread_interrupt(int id);             /* end a sleep or block early, and refuse all later sleeps */
void thread_drop_user(void);               /* stop using the current user address space */
void sched_tick(void);
bool sched_info(int id, struct thread_info *out);
const char *sched_guard_owner(uint64_t addr);
const char *sched_current_name(void);
struct process *current_process(void);

/* elf.c: checks a program file completely before anything is mapped */
#define ELF_MAX_SEGMENTS 4
struct elf_segment { uint64_t va, offset, filesz, memsz; bool write, exec; };
struct elf_image { uint64_t entry; int count; struct elf_segment seg[ELF_MAX_SEGMENTS]; };
bool elf_parse(const uint8_t *file, size_t size, struct elf_image *out);

/* proc.c */
#define MAX_PROCS       16
#define PROC_PAGE_LIMIT 256u               /* 4 MiB each, including page tables and kernel stack */
void proc_init(void);
int proc_spawn(const char *name, const char *arg, uint64_t parent);     /* pid or error */
int proc_spawn_detached(const char *name, const char *arg);             /* nobody waits for it */
int proc_wait(uint64_t pid, uint64_t parent);                           /* status or error */
bool proc_finished(uint64_t pid);
int proc_kill(uint64_t pid, uint64_t parent);                           /* parent 0 = the kernel: any pid */
int proc_count(void);
extern uint64_t proc_next_pid;             /* changed only by tests */
void proc_list(void);
void proc_programs(void);
struct proc_row { uint64_t pid, pages, family; int tid; char name[16]; };
bool proc_row(int slot, struct proc_row *out);          /* false for an unused slot */
int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
int copy_user_string(char *dst, uint64_t src, size_t max);     /* from the current process; 0 or error */

#define PROC_TREE_LIMIT 12                  /* everything descended from one kernel-started process */
#define PROC_RESERVED   2                   /* slots only the kernel console can use */
#define PIPES_PER_PROCESS 8                 /* live pipes created by one process, one page each */
int proc_spawn_io(const char *name, const char *arg, uint64_t parent, uint64_t in, uint64_t out);   /* handles of the caller, ~0 = inherit */
bool process_killed(void);                  /* the current process must stop waiting and return */
int process_pipes(uint64_t pid, int by);    /* count a pipe for pid: 0 or E_LIMIT */
/* Jobs: which processes own the console input. Job 0 is the kernel console. */
int proc_foreground(uint64_t pid);          /* from the kernel console: a pid it started, or 0 to take the input back */
bool proc_foreground_active(void);
bool proc_is_foreground(void);              /* may the current thread read the console? */
int proc_interrupt_below(uint64_t pid, uint64_t parent);    /* stop everything a child has started, not the child; how many */
bool proc_interrupt(bool everything);       /* stop the foreground job (or all of them); false if a shell is in front */

/* input.c */
void input_init(void);
void input_push(char c);                    /* any driver, any context */
extern volatile bool input_stop;            /* Ctrl+C was typed at the kernel console; its commands clear it first */
void input_foreground_changed(void);
void input_line(char *buf, size_t size);
void input_poll(int (*next)(void));         /* everything a device has now; next() gives -1 when it has no more */

/* log.c */
void klog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint64_t log_read(uint64_t from, struct log_entry *out);
void log_show(void);
int64_t sys_log_read(uint64_t root, uint64_t from, uint64_t out);
uint64_t process_root(struct process *p);
/* desktop.c, term.c: the rest is in screen.h */
void screen_init(bool home);
void screen_putc(char c);
void screen_panic(void);
int input_pop(void);

/* selftest.c / console.c */
void selftest_check(bool ok, const char *name);
void selftest_ipc(void);                    /* selftest_ipc.c */
int selftest_run(void);                    /* number of failures */
bool lab_boot_test(const char *mode);       /* lab.c: test=lab-... for the virtual laboratory */
void crash_overflow(void);
void console_run(void) __attribute__((noreturn));
#endif
