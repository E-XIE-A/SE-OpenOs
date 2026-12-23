/* Console input. Drivers push characters; one line editor turns them into lines for the
 * foreground job (proc.c decides which job that is), or for the kernel console. */
#include "handle.h"

#define CTRL_C 3
#define CTRL_D 4
#define CTRL_BACKSLASH 28
#define LINE_SIZE 256u
static char queue[256], line[LINE_SIZE];
static size_t queue_start;
static volatile size_t queue_count;
static size_t length, taken;                /* of the line being typed or handed out */
static bool complete;
static char channel;
volatile bool input_stop;

static void drop_line(void) { length = taken = 0; complete = false; }
/* Safe to call from an interrupt handler. Extra characters are dropped when the queue is full. */
void input_push(char c) {
    uint64_t flags = irq_save();
    if ((c == CTRL_C || c == CTRL_BACKSLASH) && proc_foreground_active()) {
        queue_count = 0;
        drop_line();
        kprintf("^%c\n", c + 64);
        if (!proc_interrupt(c == CTRL_BACKSLASH)) {     /* a shell gets an empty line instead */
            line[0] = '\n';
            length = 1;
            complete = true;
        }
    } else if (c == CTRL_C) {
        input_stop = true;
    } else if (queue_count < sizeof queue) {
        queue[(queue_start + queue_count++) % sizeof queue] = c;
    }
    thread_wake(&channel);
    irq_restore(flags);
}
void input_foreground_changed(void) {       /* interrupts masked */
    if (taken) drop_line();                 /* the rest of a half-read line is not for the next program */
    thread_wake(&channel);
}

/* Bytes of a finished line, 0 for end of file, E_AGAIN when more typing is needed. */
static int64_t take(char *buf, size_t n, size_t limit) {
    while (!complete && queue_count) {
        char c = queue[queue_start];
        queue_start = (queue_start + 1) % sizeof queue;
        queue_count--;
        if (c == '\r' || c == '\n') { line[length++] = '\n'; complete = true; kprintf("\n"); }
        else if (c == CTRL_D) complete = true;  /* nothing typed: 0 bytes, which is end of file */
        else if (c == 8 || c == 127) { if (length) { length--; kprintf("\b \b"); } }
        else if (c >= 32 && c < 127 && length < limit) { line[length++] = c; kprintf("%c", c); }
    }
    if (!complete) return E_AGAIN;
    if (n > length - taken) n = length - taken;
    memcpy(buf, line + taken, n);
    taken += n;
    if (taken == length) drop_line();
    return (int64_t)n;
}
static int64_t read(char *buf, size_t n, size_t limit) {
    int64_t rc = E_AGAIN;
    uint64_t flags = irq_save();
    for (;;) {
        if (process_killed()) break;
        if (proc_is_foreground() && (rc = take(buf, n, limit)) != E_AGAIN) break;
        thread_block(&channel);             /* background readers wait here and take nothing */
    }
    irq_restore(flags);
    return rc;
}
int64_t console_in(void *obj, char *buf, size_t n) { (void)obj; return read(buf, n, LINE_SIZE - 1); }

void input_line(char *buf, size_t size) {   /* kernel console: one line without its end */
    int64_t n;
    do n = read(buf, size, size - 1); while (n <= 0);
    if (buf[n - 1] == '\n') n--;
    else {                                  /* cut to fit: the rest must not become the next command */
        uint64_t flags = irq_save();
        if (taken) drop_line();
        irq_restore(flags);
    }
    if ((size_t)n == size) n--;
    buf[n] = '\0';
}
/* Pasted text can arrive faster than a program reads it. When the queue is full, the rest waits in QEMU
 * for up to 200 ms. If still nobody reads, it is dropped, because a Ctrl+C may be waiting behind it. */
void input_poll(int (*next)(void)) {
    static bool nobody_reads;
    for (int c; (c = next()) >= 0;) {
        if (queue_count < sizeof queue) nobody_reads = false;
        for (int i = 0; i < 20 && !nobody_reads && queue_count == sizeof queue; i++) thread_sleep(1);
        nobody_reads = queue_count == sizeof queue;
        input_push((char)c);
    }
}
static void serial_poller(void *arg) {
    (void)arg;
    for (;; thread_sleep(1)) input_poll(uart_getc);
}
void input_init(void) {
    if (thread_create("input", serial_poller, NULL) < 0) panic("cannot start the input thread");
}
