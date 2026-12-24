/* The audit log: security events in a hash chain, in memory and on the disk.
 *
 * Every record holds the hash of itself and of the record before it, so nothing can be changed,
 * removed or put in between without breaking every later hash. The files, in /audit:
 *     log    a 128-byte header (magic, number of its first record, hash before it), then records
 *     old    the full log before that one
 *     head   magic, number and hash of the last record, number of the oldest one that must exist
 *     bad.*  files that failed the check at start-up, kept as evidence
 * Programs can never write there (perm.c). There is no secret in this: somebody who can change
 * the whole disk while the machine is off can write a new, correct chain. Writing down the
 * last hash ("audit" shows it) and looking for it later ("audit find") does reveal that.
 *
 * Floods: each process tree may cause a burst of records and then about one a second. What is
 * left out is counted, and the count becomes a record of its own. */
#include "perm.h"
#include "perm_crypto.h"
#include "blk.h"
#include "file.h"
#include "fs.h"

#define ANY_TREE   (MAX_PROCS + 1)
#define BURST      16u
#define KERNEL_BURST 64u
#define SPARE      6u                       /* the end of a burst is kept for events other than refusals */
#define REC        sizeof(struct perm_record)
static struct perm_record ring[AUDIT_RING];
static uint64_t last, on_disk;              /* numbers of the newest record, in memory and in the files */
static uint64_t first_in_ring = 1;
static uint8_t last_hash[32], ring_base[32];        /* ring_base: hash before the oldest record in memory */
static uint64_t lost, lost_total;           /* no room, because the disk was too slow */
static struct { uint64_t tree, left_out, refill; uint32_t tokens; bool used; } bucket[ANY_TREE];
static bool wanted, disk, paused, can_check;        /* wanted: something is worth writing to the disk */
static char writer_channel;

static const char *const event_names[AUDIT_EVENTS] = {
    "?", "start", "DENIED", "SIGNATURE", "program", "use", "kill", "FAULT", "LIMIT", "left out", "DAMAGE" };

/* ---- the chain ---- */
static void record_hash(const uint8_t before[32], const struct perm_record *r, uint8_t out[32]) {
    struct perm_sha256 c;
    perm_sha256_init(&c);
    perm_sha256_add(&c, "SEOS audit v1", 13);
    perm_sha256_add(&c, before, 32);
    perm_sha256_add(&c, r, offsetof(struct perm_record, hash));
    perm_sha256_end(&c, out);
}
static bool equal(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    while (n--) if (*x++ != *y++) return false;
    return true;
}
static void put(char *text, size_t *n, char c) {
    if (*n < sizeof ring[0].text - 1) text[(*n)++] = c >= 32 && c < 127 ? c : '.';
}
static void put_number(char *text, size_t *n, uint64_t v, unsigned base) {
    char digits[20];
    int i = 0;
    do digits[i++] = "0123456789abcdef"[v % base]; while (v /= base);
    while (i) put(text, n, digits[--i]);
}
/* Interrupts masked. */
static void append(enum perm_event event, uint64_t pid, const char *fmt, va_list *ap) {
    struct perm_record *r = &ring[(last + 1) % AUDIT_RING];
    if (last + 1 - first_in_ring == AUDIT_RING) { memcpy(ring_base, r->hash, 32); first_in_ring++; }
    memset(r, 0, sizeof *r);
    r->number = last + 1;
    r->ticks = ticks();
    r->event = event;
    r->pid = pid;
    size_t n = 0;
    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(r->text, &n, *fmt); continue; }
        if (*++fmt == 'l') fmt++;
        if (*fmt == 's') for (const char *s = va_arg(*ap, const char *); *s; s++) put(r->text, &n, *s);
        else if (*fmt == 'd') put_number(r->text, &n, (uint64_t)va_arg(*ap, int), 10);
        else if (*fmt == 'u' || *fmt == 'x') put_number(r->text, &n, va_arg(*ap, unsigned long), *fmt == 'x' ? 16 : 10);
        else break;
    }
    record_hash(last_hash, r, r->hash);
    memcpy(last_hash, r->hash, 32);
    last++;
    if (event != AUDIT_BOOT) wanted = true;
}
static void append_text(enum perm_event event, uint64_t pid, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    append(event, pid, fmt, &ap);
    va_end(ap);
}
static bool room(void) { return !disk || last - on_disk < AUDIT_RING - 2; }     /* never drop what the disk still needs */

/* ---- limits per process tree ---- */
static int find_bucket(uint64_t tree) {
    int spare = -1;
    for (int i = 0; i < ANY_TREE; i++) {
        if (bucket[i].used && bucket[i].tree == tree) return i;
        if (!bucket[i].used) spare = i;
    }
    if (spare < 0) return find_bucket(0);
    bucket[spare].used = true;              /* one more than there can be trees, for the kernel */
    bucket[spare].tree = tree;
    bucket[spare].left_out = 0;
    bucket[spare].refill = ticks();
    bucket[spare].tokens = tree ? BURST : KERNEL_BURST;
    return spare;
}
static void report_left_out(int i) {
    if (!bucket[i].left_out || !room()) return;
    append_text(AUDIT_LEFT_OUT, bucket[i].tree, "%lu more events of this program family", bucket[i].left_out);
    bucket[i].left_out = 0;
}
void perm_audit(enum perm_event event, uint64_t tree, uint64_t pid, const char *fmt, ...) {
    uint64_t flags = irq_save();
    int i = find_bucket(tree);
    uint32_t burst = tree ? BURST : KERNEL_BURST;
    uint64_t earned = (ticks() - bucket[i].refill) / TICK_HZ;
    bucket[i].refill += earned * TICK_HZ;
    bucket[i].tokens = earned > burst - bucket[i].tokens ? burst : bucket[i].tokens + (uint32_t)earned;
    bool minor = event == AUDIT_DENIED || event == AUDIT_QUOTA;
    if (bucket[i].tokens <= (minor && tree ? SPARE : 0)) bucket[i].left_out++;
    else if (!room()) { lost++; lost_total++; }
    else {
        bucket[i].tokens--;
        report_left_out(i);
        va_list ap;
        va_start(ap, fmt);
        append(event, pid, fmt, &ap);
        va_end(ap);
        thread_wake(&writer_channel);
    }
    irq_restore(flags);
}
void perm_audit_tree_ended(uint64_t tree) {
    uint64_t flags = irq_save();
    for (int i = 0; i < ANY_TREE; i++) {
        if (!bucket[i].used || bucket[i].tree != tree) continue;
        report_left_out(i);
        lost += bucket[i].left_out;         /* only if there was no room */
        bucket[i].used = false;
    }
    thread_wake(&writer_channel);
    irq_restore(flags);
}
uint64_t perm_audit_dropped(void) { return lost_total; }

/* ---- memory ---- */
bool perm_audit_get(uint64_t number, struct perm_record *out) {
    uint64_t flags = irq_save();
    bool ok = number >= first_in_ring && number <= last;
    if (ok) *out = ring[number % AUDIT_RING];
    irq_restore(flags);
    return ok;
}
void perm_audit_head(uint64_t *number, uint8_t hash[32]) {
    uint64_t flags = irq_save();
    *number = last;
    memcpy(hash, last_hash, 32);
    irq_restore(flags);
}
bool perm_audit_verify_memory(void) {
    uint8_t before[32], hash[32];
    uint64_t flags = irq_save();
    memcpy(before, ring_base, 32);
    bool ok = true;
    for (uint64_t n = first_in_ring; n <= last && ok; n++) {
        const struct perm_record *r = &ring[n % AUDIT_RING];
        record_hash(before, r, hash);
        ok = r->number == n && equal(hash, r->hash, 32);
        memcpy(before, hash, 32);
    }
    ok = ok && equal(before, last_hash, 32);
    irq_restore(flags);
    return ok;
}
bool perm_audit_tamper(uint64_t number, size_t offset, uint8_t flip) {
    if (number < first_in_ring || number > last || offset >= REC) return false;
    ((uint8_t *)&ring[number % AUDIT_RING])[offset] ^= flip;
    return true;
}

/* ---- the files. Everything below holds the storage lock for a whole operation. ---- */
struct head { char magic[8]; uint64_t number, oldest; uint8_t hash[32], zero[72]; };
struct top { char magic[8]; uint64_t first; uint8_t before[32], zero[80]; };
_Static_assert(sizeof(struct head) == REC && sizeof(struct top) == REC, "on-disk format");
#define LOG "/audit/log"
#define OLD "/audit/old"
#define HEAD "/audit/head"

struct found { bool files; uint64_t first, last, head, records, bad; uint8_t hash[32]; };   /* what the files say */

static bool read_exact(uint32_t ino, uint64_t at, void *to, size_t n) { return fs_read(ino, at, to, n) == (int64_t)n; }
/* One log file. state->last and ->hash say where it must continue, if state->files is set. */
static enum perm_audit_state check_file(const char *path, struct found *f, const struct head *head, bool *passed_head) {
    struct perm_record r;
    struct top t;
    uint8_t hash[32];
    uint32_t ino;
    int rc = fs_open(path, OPEN_READ, &ino);
    if (rc == E_NOENT) return AUDIT_OK;
    if (rc) return AUDIT_BROKEN;
    enum perm_audit_state state = AUDIT_BROKEN;
    int64_t size = fs_size(ino);
    if (size < (int64_t)REC || size % (int64_t)REC || !read_exact(ino, 0, &t, REC) || !equal(t.magic, "SEAUDIT1", 8)) goto out;
    if (f->files && (t.first != f->last + 1 || !equal(t.before, f->hash, 32))) { f->bad = t.first; goto out; }
    if (!f->files) {
        static const uint8_t nothing[32];
        if (!t.first || t.first > 1ul << 48 || (t.first == 1 && !equal(t.before, nothing, 32))) goto out;
        f->first = t.first;
        f->last = t.first - 1;
        memcpy(f->hash, t.before, 32);
        f->files = true;
    }
    if (f->last == head->number && equal(f->hash, head->hash, 32)) *passed_head = true;
    for (int64_t at = REC; at < size; at += REC) {
        if (!read_exact(ino, (uint64_t)at, &r, REC)) goto out;
        record_hash(f->hash, &r, hash);
        if (r.number != f->last + 1 || !equal(hash, r.hash, 32)) { f->bad = f->last + 1; goto out; }
        f->last = r.number;
        f->records++;
        memcpy(f->hash, hash, 32);
        if (f->last == head->number && equal(f->hash, head->hash, 32)) *passed_head = true;
    }
    state = AUDIT_OK;
out:
    fs_close(ino);
    return state;
}
static enum perm_audit_state check_files(struct found *f) {
    struct head head;
    uint32_t ino;
    memset(f, 0, sizeof *f);
    if (!fs_mounted()) return AUDIT_NO_DISK;
    int rc = fs_open(HEAD, OPEN_READ, &ino);
    bool have_head = !rc, passed_head = false;
    if (rc && rc != E_NOENT) return AUDIT_BROKEN;
    memset(&head, 0, sizeof head);
    if (have_head) {
        bool ok = fs_size(ino) == (int64_t)REC && read_exact(ino, 0, &head, REC) && equal(head.magic, "SEAUDITH", 8);
        fs_close(ino);
        if (!ok) return AUDIT_BROKEN;
    }
    enum perm_audit_state state = check_file(OLD, f, &head, &passed_head);
    if (state == AUDIT_OK) state = check_file(LOG, f, &head, &passed_head);
    if (state != AUDIT_OK) return state;
    if (!f->files) return !have_head ? AUDIT_NO_FILES : head.number ? AUDIT_SHORTENED : AUDIT_OK;
    if (!have_head) return AUDIT_BROKEN;    /* it is always written first */
    /* A power cut can leave the log ahead of the head, never behind it. */
    if (f->last < head.number || f->first > head.oldest) return AUDIT_SHORTENED;
    return passed_head ? AUDIT_OK : AUDIT_BROKEN;
}
static int write_file(const char *path, uint64_t flags, const void *data, size_t n) {
    uint32_t ino;
    int rc = fs_open(path, OPEN_WRITE | OPEN_CREATE | flags, &ino);
    if (rc) return rc;
    int64_t size = fs_size(ino), done = size < 0 ? size : fs_write(ino, (uint64_t)size, data, n);
    rc = fs_close(ino);
    return done < 0 ? (int)done : (size_t)done < n ? E_NOSPC : rc;
}
static int write_head(uint64_t number, const uint8_t hash[32], uint64_t oldest) {   /* replaces it in one step */
    struct head h = { .magic = { 'S', 'E', 'A', 'U', 'D', 'I', 'T', 'H' }, .number = number, .oldest = oldest };
    memcpy(h.hash, hash, 32);
    int rc = write_file(HEAD ".new", OPEN_TRUNCATE, &h, sizeof h);
    return rc ? rc : fs_rename(HEAD ".new", HEAD);
}
static int64_t records_in(const char *path) {
    struct file_stat s;
    int rc = fs_stat(path, &s);
    return rc == E_NOENT ? -1 : rc ? rc * 1000 : (int64_t)(s.size / REC) - 1;
}
static uint64_t first_of(const char *path) {
    struct top t = { .first = 0 };
    uint32_t ino;
    if (fs_open(path, OPEN_READ, &ino)) return 0;
    if (!read_exact(ino, 0, &t, REC)) t.first = 0;
    fs_close(ino);
    return t.first;
}
static uint64_t file_first;                 /* number of the first record in log, and in the oldest file */
static uint64_t file_oldest;
static uint8_t disk_hash[32];               /* hash of record on_disk */

static int write_out(void) {
    int rc = fs_mkdir("/audit");
    if (rc && rc != E_EXIST) return rc;
    while (on_disk < last) {
        int64_t count = records_in(LOG);
        if (count < -1) return E_IO;
        if (count >= (int64_t)AUDIT_FILE_RECORDS) {
            /* First the promise, then the change, so that a power cut in between is no false alarm. */
            file_oldest = file_first;
            if ((rc = write_head(on_disk, disk_hash, file_oldest)) || (rc = fs_rename(LOG, OLD))) return rc;
            count = -1;
        }
        if (count < 0) {
            struct top t = { .magic = { 'S', 'E', 'A', 'U', 'D', 'I', 'T', '1' }, .first = on_disk + 1 };
            memcpy(t.before, disk_hash, 32);
            file_first = on_disk + 1;
            if (!file_oldest) file_oldest = file_first;
            struct file_stat s;
            if (fs_stat(HEAD, &s) == E_NOENT && (rc = write_head(on_disk, disk_hash, file_oldest))) return rc;
            /* Under another name first: a power cut must not leave an empty log. */
            if ((rc = write_file(LOG ".new", OPEN_TRUNCATE, &t, sizeof t)) || (rc = fs_rename(LOG ".new", LOG))) return rc;
            count = 0;
        }
        uint32_t ino;                       /* one open and close for all: closing is what costs time */
        if ((rc = fs_open(LOG, OPEN_WRITE, &ino))) return rc;
        uint64_t number = on_disk;
        for (; !rc && number < last && count < (int64_t)AUDIT_FILE_RECORDS; count++) {
            int64_t done = fs_write(ino, (uint64_t)(count + 1) * REC, &ring[(number + 1) % AUDIT_RING], REC);
            if (done == (int64_t)REC) number++; else rc = done < 0 ? (int)done : E_NOSPC;
        }
        int closed = fs_close(ino);
        if (rc || closed) return rc ? rc : closed;
        on_disk = number;
        memcpy(disk_hash, ring[number % AUDIT_RING].hash, 32);
    }
    return write_head(on_disk, disk_hash, file_oldest);
}
int perm_audit_flush(void) {
    storage_lock(true);
    int rc = 0;
    if (disk && !paused && wanted) {
        uint64_t flags = irq_save();
        if (lost) { append_text(AUDIT_LEFT_OUT, 0, "%lu events: the disk was too slow", lost); lost = 0; }
        wanted = false;
        irq_restore(flags);
        rc = write_out();
        if (rc) {
            disk = false;
            kprintf("audit: the log cannot be written to the disk (error %d); it goes on in memory\n", rc);
        }
    }
    storage_unlock();
    return rc;
}
void perm_audit_pause(bool on) {
    storage_lock(true);
    paused = on;
    storage_unlock();
    if (!on) thread_wake(&writer_channel);
}
static void writer(void *arg) {
    (void)arg;
    for (;;) {
        uint64_t flags = irq_save();
        while (!wanted || !disk || paused) thread_block(&writer_channel);
        irq_restore(flags);
        thread_sleep(TICK_HZ / 2);          /* collect what belongs together */
        perm_audit_flush();
    }
}
enum perm_audit_state perm_audit_verify_disk(uint64_t *records, uint64_t *bad) {
    struct found f;
    storage_lock(true);
    enum perm_audit_state state = can_check ? check_files(&f) : AUDIT_NO_DISK;
    if (state == AUDIT_NO_DISK) memset(&f, 0, sizeof f);
    /* While the machine runs, the kernel itself remembers the end: an older copy of all files is noticed too. */
    if ((state == AUDIT_OK || state == AUDIT_NO_FILES) && disk && on_disk && f.last < on_disk) state = AUDIT_SHORTENED;
    if (state == AUDIT_OK && disk && f.files && (f.last != on_disk || !equal(f.hash, disk_hash, 32))) state = AUDIT_BROKEN;
    storage_unlock();
    *records = f.records;
    *bad = f.bad;
    return state;
}
static const char *const state_text[] = {
    "complete and unchanged", "no usable disk", "nothing has been written yet",
    "BROKEN: records were changed, removed or added", "SHORTENED: records are missing, or it is an older copy" };

void perm_audit_init(void) {
    struct found f;
    storage_lock(true);
    enum perm_audit_state state = check_files(&f);
    can_check = state != AUDIT_NO_DISK;
    bool damaged = state == AUDIT_BROKEN || state == AUDIT_SHORTENED;
    disk = can_check && !blk_read_only();
    if (state == AUDIT_OK && f.files) {     /* go on where the last run stopped */
        last = on_disk = f.last;
        first_in_ring = last + 1;
        memcpy(last_hash, f.hash, 32);
        memcpy(ring_base, f.hash, 32);
        memcpy(disk_hash, f.hash, 32);
        file_first = first_of(LOG);
        file_oldest = f.first;
    } else if (damaged && disk) {           /* keep the evidence and begin a new chain */
        int64_t gone = 0;
        static const char *const names[][2] = { { LOG, "/audit/bad.log" }, { OLD, "/audit/bad.old" }, { HEAD, "/audit/bad.head" } };
        for (int i = 0; i < 3; i++) {
            int rc = fs_rename(names[i][0], names[i][1]);
            if (rc && rc != E_NOENT) gone = rc;
        }
        if (gone) disk = false;
    }
    storage_unlock();
    if (damaged) kprintf("[!!] audit log: %s; the files are kept as /audit/bad.*\n", state_text[state]);
    else if (state == AUDIT_OK) kprintf("[ok] audit log: %s, %lu records\n", state_text[state], f.records);
    else kprintf("[ok] audit log: %s\n", disk ? "will be kept on the disk" : "in memory only");
    perm_audit(AUDIT_BOOT, 0, 0, "Alpha " OPENOS_VERSION ", random numbers %s", perm_random_strong() ? "strong" : "WEAK");
    if (damaged) perm_audit(AUDIT_DAMAGE, 0, 0, "audit files: %s", state == AUDIT_BROKEN ? "broken" : "shortened or replaced");
    if (thread_create("audit", writer, NULL) < 0) panic("cannot start the audit thread");
}

/* ---- console: audit, audit verify, audit find HASH ---- */
static void print_hash(const uint8_t *h, int n) { for (int i = 0; i < n; i++) kprintf("%02x", h[i]); }
static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static bool matches(const uint8_t hash[32], const char *text) {     /* the first digits of a hash */
    for (int i = 0; text[i]; i++) if (i >= 64 || hex(text[i]) != (hash[i / 2] >> (i % 2 ? 0 : 4) & 15)) return false;
    return true;
}
static uint64_t find_on_disk(const char *path, const char *text) {
    struct perm_record r;
    uint64_t at = REC, number = 0;
    uint32_t ino;
    if (fs_open(path, OPEN_READ, &ino)) return 0;
    for (; !number && read_exact(ino, at, &r, REC); at += REC) if (matches(r.hash, text)) number = r.number;
    fs_close(ino);
    return number;
}
static void find(const char *text) {
    struct perm_record r;
    uint64_t number = 0, digits = 0;
    while (hex(text[digits]) >= 0) digits++;
    if (text[digits] || digits < 8) { kprintf("Give at least the first 8 digits of the hash you wrote down.\n"); return; }
    for (uint64_t n = first_in_ring; n <= last && !number; n++) if (perm_audit_get(n, &r) && matches(r.hash, text)) number = n;
    storage_lock(true);
    if (!number && fs_mounted()) number = find_on_disk(OLD, text);
    if (!number && fs_mounted()) number = find_on_disk(LOG, text);
    storage_unlock();
    if (number) kprintf("Found: it is record %lu. 'audit verify' says whether the chain is whole.\n", number);
    else kprintf("NOT FOUND: the log was replaced, or that record is too old.\n");
}
void perm_audit_command(const char *arg) {
    struct perm_record r;
    uint8_t hash[32];
    uint64_t number, records, bad;
    if (streq(arg, "verify")) {
        perm_audit_flush();
        enum perm_audit_state state = perm_audit_verify_disk(&records, &bad);
        kprintf("Memory: %s\n", perm_audit_verify_memory() ? state_text[AUDIT_OK] : state_text[AUDIT_BROKEN]);
        kprintf("Disk:   %s", state_text[state]);
        if (state == AUDIT_OK) kprintf(", %lu records", records);
        if (bad) kprintf(" (first problem at record %lu)", bad);
        kprintf("\n");
        if (can_check && !disk) kprintf("The log on the disk has STOPPED at record %lu; newer ones are only in memory.\n", on_disk);
    } else if (arg[0] == 'f' && arg[1] == 'i' && arg[2] == 'n' && arg[3] == 'd' && arg[4] == ' ') {
        find(arg + 5);
    } else if (!*arg) {
        perm_audit_head(&number, hash);
        for (uint64_t n = number > AUDIT_RING ? number - AUDIT_RING + 1 : 1; n <= number; n++)
            if (perm_audit_get(n, &r))
                kprintf("%5lu [%4lu.%02lu] pid %3lu  %9s  %s\n", r.number, r.ticks / TICK_HZ, r.ticks % TICK_HZ, r.pid, event_names[r.event], r.text);
        kprintf("Last record %lu, hash ", number);
        print_hash(hash, 8);
        kprintf("\n");
    } else kprintf("Use: audit, audit verify, or audit find HASH\n");
}
