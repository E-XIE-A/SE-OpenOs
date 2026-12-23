/* PL011 serial port, formatted printing, small helpers and PSCI power control. */
#include "kernel.h"

#define UART(off) mmio32(UART_BASE + (off))

void uart_init(void) {
    UART(0x30) = 0;                         /* CR: disable */
    UART(0x38) = 0;                         /* IMSC: no interrupts */
    UART(0x44) = 0x7ff;                     /* ICR: clear pending */
    UART(0x24) = 13;                        /* IBRD */
    UART(0x28) = 1;                         /* FBRD */
    UART(0x2c) = (3u << 5) | (1u << 4);     /* LCR_H: 8N1, FIFO on */
    UART(0x30) = (1u << 0) | (1u << 8) | (1u << 9); /* enable, TX, RX */
}

static void putc_raw(char c) {
    while (UART(0x18) & (1u << 5)) { }      /* FR.TXFF */
    UART(0x00) = (uint8_t)c;
}
static void putc(char c) {
    if (c == '\n') putc_raw('\r');
    putc_raw(c);
    screen_putc(c);
}
int uart_getc(void) {
    int key = input_pop();                  /* typed on the screen's keyboard */
    if (key >= 0) return key;
    if (UART(0x18) & (1u << 4)) return -1;  /* FR.RXFE */
    return (int)(UART(0x00) & 0xff);
}

static void put_number(uint64_t v, unsigned base, bool neg, int width, char pad) {
    char buf[24];
    int n = 0;
    do { buf[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    if (neg) buf[n++] = '-';
    for (int i = n; i < width; i++) putc(pad);
    while (n) putc(buf[--n]);
}

/* Supports %s %c %d %u %x %lu %lx %% with an optional zero flag and width. */
static void kvprintf(const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { putc(*fmt); continue; }
        fmt++;
        char pad = ' ';
        int width = 0;
        bool is_long = false;
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == 'l') { is_long = true; fmt++; }
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            while (*s) { putc(*s++); width--; }
            while (width-- > 0) putc(' ');
            break;
        }
        case 'c': putc((char)va_arg(ap, int)); break;
        case 'd': {
            int64_t v = is_long ? va_arg(ap, long) : va_arg(ap, int);
            put_number(v < 0 ? 0 - (uint64_t)v : (uint64_t)v, 10, v < 0, width, pad);
            break;
        }
        case 'u': case 'x': {
            uint64_t v = is_long ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
            put_number(v, *fmt == 'x' ? 16 : 10, false, width, pad);
            break;
        }
        case '%': putc('%'); break;
        case '\0': return;
        default: putc('?'); break;
        }
    }
}
void kprintf(const char *fmt, ...) {
    uint64_t flags = irq_save();            /* keep each message in one piece */
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
    irq_restore(flags);
}

void console_write(const char *buf, size_t n) {
    uint64_t flags = irq_save();
    while (n--) {
        char c = *buf++;
        putc((c >= 32 && c < 127) || c == '\n' || c == '\t' ? c : '.');
    }
    irq_restore(flags);
}

void *memset(void *dst, int value, size_t n) {
    uint8_t *d = dst;
    uint64_t word = 0x0101010101010101UL * (uint8_t)value;
    for (; n && ((uintptr_t)d & 7); n--) *d++ = (uint8_t)value;
    for (; n >= 8; n -= 8, d += 8) *(uint64_t *)(void *)d = word;
    while (n--) *d++ = (uint8_t)value;
    return dst;
}
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (n--) *d++ = *s++;
    return dst;
}
bool streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

uint64_t psci_call(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    __asm__ volatile("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) :: "memory");
    return x0;
}
void power_off(void) {
    psci_call(0x84000008u, 0, 0, 0);        /* PSCI SYSTEM_OFF */
    for (;;) __asm__ volatile("wfe");
}
void panic(const char *fmt, ...) {
    static volatile int entered;
    __asm__ volatile("msr daifset, #0xf");
    if (++entered > 3) power_off();         /* printing itself faults, again and again */
    va_list ap;
    va_start(ap, fmt);
    kprintf("\nKERNEL PANIC: ");
    kvprintf(fmt, ap);
    kprintf("\nSystem halted.\n");
    va_end(ap);
    screen_panic();
    power_off();
}
