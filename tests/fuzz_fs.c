/* Host tests for kernel/fs.c (Linux), run by tests/test_storage.py. By hand, from the project root:
 *   python3 tools/sefs.py mkfs /tmp/base.img 1
 *   gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=all -include string.h -Ikernel tests/fuzz_fs.c -o /tmp/fuzz
 *   /tmp/fuzz cut /tmp/base.img /tmp/images     power cut at every sector, and with writes reordered
 *   /tmp/fuzz error /tmp/base.img /tmp/images   every disk request fails in turn
 *   /tmp/fuzz damage /tmp/base.img 20000 1      corrupted disks (count, seed)
 * A number after the images file keeps only every Nth. It receives the disk after each cut, and
 * again after the mount that repairs it, for "sefs.py check". "-" keeps none.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "../kernel/fs.c"

#define DIE(...) do { printf(__VA_ARGS__); puts(""); fflush(stdout); abort(); } while (0)
bool streq(const char *a, const char *b) { return !strcmp(a, b); }
void kprintf(const char *fmt, ...) { (void)fmt; }

/* ---- the disk ---- */
static uint8_t *disk, *base;
static uint64_t disk_sectors;
static long requests, fail_at = -1, fail_count;
static bool logging;
struct record { uint32_t sector, epoch; uint8_t data[SECTOR]; };
static struct record *trace;
static uint32_t traced, epoch;

static bool fails(void) { long n = requests++; return fail_at >= 0 && n >= fail_at && n < fail_at + fail_count; }
static void in_range(uint64_t sector, uint32_t n) {
    if (!n || n > BLK_MAX_SECTORS || sector >= disk_sectors || n > disk_sectors - sector) DIE("request outside the disk: %lu", sector);
}
bool blk_read_only(void) { return false; }
uint64_t blk_sectors(void) { return disk_sectors; }
int blk_read(uint64_t sector, void *buf, uint32_t n) {
    in_range(sector, n);
    if (fails()) return E_IO;
    memcpy(buf, disk + sector * SECTOR, n * SECTOR);
    return 0;
}
int blk_write(uint64_t sector, const void *buf, uint32_t n) {
    in_range(sector, n);
    /* Only commits write whole blocks there; anything else is file contents landing on metadata. */
    if (sector < SECTORS || (sector < (uint64_t)sb.data * SECTORS && n != SECTORS && sector != SECTORS)) DIE("write over metadata");
    if (fails()) return E_IO;
    memcpy(disk + sector * SECTOR, buf, n * SECTOR);
    if (logging)
        for (uint32_t i = 0; i < n; i++, traced++) {
            if (!(traced & 1023)) trace = realloc(trace, (traced + 1024) * sizeof *trace);
            trace[traced].sector = sector + i;
            trace[traced].epoch = epoch;
            memcpy(trace[traced].data, (uint8_t *)buf + i * SECTOR, SECTOR);
        }
    return 0;
}
int blk_flush(void) { if (fails()) return E_IO; epoch++; return 0; }

/* ---- what the file system contains, as one checksum ---- */
static uint32_t describe(const char *path, uint32_t sum) {
    struct dirent d;
    int rc;
    for (uint64_t i = 0; (rc = fs_list(path, i, &d)) == 1; i++) {
        char child[600];
        snprintf(child, sizeof child, "%s/%s", path[1] ? path : "", d.name);
        uint32_t one = crc32(crc32(0, child, strlen(child)), &d.type, 4);
        if (d.type == FILE_DIRECTORY) one = describe(child, one);
        else {
            static uint8_t data[65536];
            uint32_t ino;
            int64_t n;
            if (fs_open(child, OPEN_READ, &ino)) DIE("cannot open %s", child);
            for (uint64_t at = 0; (n = fs_read(ino, at, data, sizeof data)); at += n) {
                if (n < 0) DIE("cannot read %s", child);
                one = crc32(one, data, n);
            }
            one = crc32(one, &d.size, 8);
            fs_close(ino);
        }
        sum += one * 2654435761u;               /* the order of entries does not matter */
    }
    if (rc) DIE("cannot list %s: %d", path, rc);
    return sum;
}

/* ---- the workload: each step is one change that must happen completely or not at all ---- */
static uint32_t held;
static int put(const char *path, uint64_t at, size_t n, int seed) {
    static uint8_t data[200000];
    uint32_t ino;
    for (size_t i = 0; i < n; i++) data[i] = (i * 13 + (i >> 8) + seed) | 1;    /* never zero */
    int rc = fs_open(path, OPEN_WRITE, &ino);
    if (rc) return rc;
    int64_t wrote = 0;
    for (size_t done = 0; done < n && wrote >= 0; done += wrote)
        wrote = fs_write(ino, at + done, data + done, n - done < 512 ? n - done : 512);
    rc = fs_close(ino);
    return wrote < 0 ? wrote : rc;
}
static int make(const char *path) {
    uint32_t ino;
    int rc = fs_open(path, OPEN_WRITE | OPEN_CREATE, &ino);
    return rc ? rc : fs_close(ino);
}
static int empty(const char *path) {
    uint32_t ino;
    int rc = fs_open(path, OPEN_WRITE | OPEN_TRUNCATE, &ino);
    return rc ? rc : fs_close(ino);
}
/* Reads more than all buffers hold while a change is waiting to be committed. */
static int put_slowly(const char *path, const char *big) {
    static uint8_t data[200000];
    uint32_t a, b;
    int rc = fs_open(path, OPEN_WRITE, &a), last;
    if (rc) return rc;
    if (!(rc = fs_open(big, OPEN_READ, &b))) {
        int64_t n = fs_write(a, 120000, "waiting", 7);      /* the pointer block then goes unused for a while */
        for (uint64_t at = 0; n > 0 && at < 195000; at += n) n = fs_read(b, at, data, 512);
        rc = n < 0 ? n : 0;
        fs_close(b);
    }
    last = fs_close(a);
    return rc ? rc : last;
}
#define MANY 66
static int step(int i) {
    char name[40];
    if (i < 0) return 1;
    switch (i) {
    case 0: return make("/f");
    case 1: return put("/f", 0, 700, 1);
    case 2: return fs_mkdir("/d");
    case 3: return make("/d/x");
    case 4: return put("/d/x", 0, 130000, 2);               /* uses a pointer block */
    case 5: return put("/f", 700, 9000, 3);                 /* grows from the middle of a block */
    case 6: return fs_mkdir("/d/e");
    case 7: return fs_rename("/d/x", "/d/e/y");
    case 8: return make("/new");
    case 9: return put("/new", 0, 5000, 4);
    case 10: return fs_rename("/new", "/f");                /* replaces */
    case 11: return fs_open("/d/e/y", OPEN_READ, &held);
    case 12: return fs_remove("/d/e/y");                    /* while open */
    case 13: return fs_close(held);
    case 14: return fs_remove("/d/e");
    case 15: return make("/reuse");
    case 16: return put("/reuse", 0, 150000, 5);            /* lands on blocks that were metadata */
    case 17: return empty("/reuse");
    case 18: return put("/reuse", 20000, 100, 6);           /* starts with a gap */
    case 19: return fs_rename("/d", "/dir");
    }
    i -= 20;
    if (i < MANY) { snprintf(name, sizeof name, "/dir/%d", i); return make(name); }  /* a second directory block */
    i -= MANY;
    if (i < MANY) { snprintf(name, sizeof name, "/dir/%d", i); return fs_remove(name); }
    i -= MANY;
    switch (i) {
    case 0: return fs_remove("/dir");
    case 1: return make("/z");
    case 2: return put("/z", 0, 195000, 7);
    case 3: return make("/w");
    case 4: return put_slowly("/w", "/z");
    }
    return 1;                                               /* the end */
}
#define STEPS (25 + 2 * MANY)
static uint32_t state[STEPS + 1], position[STEPS + 1];     /* after each step: contents, sectors written */

static void start(void) { memcpy(disk, base, disk_sectors * SECTOR); }
static void record_all(void) {
    start();
    if (fs_mount()) DIE("the image does not mount");
    state[0] = describe("/", 0);
    logging = true;
    for (int i = 0; i < STEPS; i++) {
        int rc = step(i);
        if (rc) DIE("step %d gave %d", i, rc);
        position[i + 1] = traced;
        logging = false;
        state[i + 1] = describe("/", 0);
        logging = true;
    }
    logging = false;
    if (step(STEPS) != 1) DIE("STEPS is wrong");
}
static int keep_every = 1;
static void keep(FILE *out) { if (out && fwrite(disk, SECTOR, disk_sectors, out) != disk_sectors) DIE("cannot save the image"); }
static void check_after(FILE *out, int before, int after, const char *what, long where) {
    static int calls;
    if (calls++ % keep_every) out = NULL;
    keep(out);
    if (fs_mount()) DIE("%s %ld: does not mount", what, where);
    keep(out);
    uint32_t now = describe("/", 0);
    for (int i = before; i <= after; i++) if (state[i] == now) return;
    DIE("%s %ld: contents are not what step %d to %d left", what, where, before, after);
}
static int step_at(uint32_t n) { int i = 0; while (i < STEPS && position[i + 1] <= n) i++; return i; }     /* steps finished */
static void cut(FILE *out) {
    record_all();
    /* Writes arrive in order; the last one may be partly done. */
    uint8_t *building = malloc(disk_sectors * SECTOR);
    memcpy(building, base, disk_sectors * SECTOR);
    for (uint32_t n = 0; n <= traced; n++) {
        memcpy(disk, building, disk_sectors * SECTOR);
        int done = step_at(n);
        check_after(out, done, done < STEPS ? done + 1 : done, "cut after sector", n);
        if (n < traced) memcpy(building + trace[n].sector * SECTOR, trace[n].data, SECTOR);
    }
    printf("cut: %u sectors, power cut after each one\n", traced);
    /* The disk may also hold back or reorder writes until a flush. */
    int tries = 0;
    srand(1);
    memcpy(building, base, disk_sectors * SECTOR);
    for (uint32_t a = 0, b; a < traced; a = b) {
        for (b = a; b < traced && trace[b].epoch == trace[a].epoch;) b++;
        for (int k = 0; k < 12; k++, tries++) {
            memcpy(disk, building, disk_sectors * SECTOR);
            int keep = k ? rand() % 101 : 0;
            uint32_t issued = a + rand() % (b - a + 1);     /* cut somewhere in this stretch */
            if (k < 6) issued = b;
            for (uint32_t i = a; i < issued; i++)
                if (rand() % 100 < keep) memcpy(disk + trace[i].sector * SECTOR, trace[i].data, SECTOR);
            int done = step_at(issued);
            check_after(out, done, issued == position[done] || done == STEPS ? done : done + 1, "reordered cut", issued);
        }
        for (uint32_t i = a; i < b; i++) memcpy(building + trace[i].sector * SECTOR, trace[i].data, SECTOR);
    }
    printf("cut: %d cuts with lost and reordered writes\n", tries);
    free(building);
}
static void error(FILE *out) {
    record_all();
    long n = 0;
    for (;; n++) {
        for (int forever = 0; forever < 2; forever++) {
            start();
            requests = 0;
            fail_at = -1;
            if (fs_mount()) DIE("mount");
            requests = 0;
            fail_at = n;
            fail_count = forever ? 1 << 30 : 1;
            int i = 0, rc = 0;
            while (i < STEPS && !(rc = step(i))) i++;
            bool reached = requests > n;
            fail_at = -1;
            if (!reached) { printf("error: %ld requests, each failed once and for good\n", n); return; }
            if (i < STEPS && rc != E_IO) DIE("request %ld failed: step %d gave %d", n, i, rc);
            check_after(out, i ? i - 1 : 0, i < STEPS ? i + 1 : i, "failed request", n);
        }
    }
}

/* ---- damaged disks ---- */
static uint32_t random32(void) { return (uint32_t)rand() << 16 ^ rand(); }
static uint32_t nasty(void) {
    struct sefs_super *s = (void *)base;
    uint32_t v[] = {0, 1, 2, ~0u, 1u << 31, s->blocks, s->blocks - 1, s->data, s->data - 1, s->inodes, s->bitmap, 1050, 1051, 31, 32, 4096,
                    s->data + rand() % 40, rand() % 40, random32()};
    return v[rand() % (sizeof v / sizeof *v)];
}
/* Without this, checksums would stop nearly all damage at the door. */
static void fix_checksums(void) {
    struct sefs_super *s = (void *)disk, *good = (void *)base;
    s->crc = crc32(0, s, sizeof *s - 4);
    for (uint32_t i = 0; i < good->inode_blocks * INODES_PER_BLOCK; i++) {
        struct sefs_inode *n = (struct sefs_inode *)(disk + good->inodes * SEFS_BLOCK) + i;
        if (!all_zero(n, sizeof *n)) n->crc = inode_crc(n);
    }
    for (uint32_t b = good->data; b < good->data + 60; b++) {
        struct sefs_entry *e = (void *)(disk + b * SEFS_BLOCK);
        for (uint32_t k = 0; k < ENTRIES_PER_BLOCK; k++) if (e[k].inode && e[k].inode < 200) e[k].crc = entry_crc(&e[k]);
    }
    struct sefs_journal *j = (void *)(disk + SEFS_BLOCK), h = *j;
    if (h.count <= JOURNAL_MAX) { h.crc = 0; j->crc = crc32(crc32(0, &h, sizeof h), disk + 2 * SEFS_BLOCK, h.count * SEFS_BLOCK); }
}
static void damage(void) {
    struct sefs_super *good = (void *)base;
    if (rand() % 4 == 0) {                                  /* a journal that will be replayed */
        struct sefs_journal *j = (void *)(disk + SEFS_BLOCK);
        j->magic = JOURNAL_MAGIC;
        j->count = rand() % 8 ? 1 + rand() % 3 : nasty();
        for (int i = 0; i < 4; i++) {
            j->block[i] = rand() % 4 ? good->bitmap + rand() % 12 : nasty();
            uint32_t from = rand() % 2 && j->block[i] < good->blocks ? j->block[i] : rand() % good->blocks;
            memmove(disk + (2 + i) * SEFS_BLOCK, disk + from * SEFS_BLOCK, SEFS_BLOCK);
        }
    }
    for (int e = 1 + rand() % 8; e; e--) {
        uint32_t at;
        switch (rand() % 6) {
        case 0: at = rand() % 48; break;
        case 1: at = good->bitmap * SEFS_BLOCK + rand() % (good->blocks / 8 + 8); break;
        case 2: case 3: at = good->inodes * SEFS_BLOCK + 128 + rand() % (128 * 24); break;
        case 4: at = (good->data + rand() % 60) * SEFS_BLOCK + rand() % 700; break;
        default: at = rand() % (disk_sectors * SECTOR); break;
        }
        if (rand() % 3) *(uint32_t *)(disk + (at & ~3u)) = nasty(); else disk[at] = rand();
    }
    if (rand() % 5) fix_checksums();
}
static const char *random_path(void) {
    static const char *const p[] = {"/", "/f", "/d", "/d/e", "/d/e/deep", "/big", "/d/e/new", "/n1", "/n2", "/d/n3", "/n1/n4", "/full/3", "/full/90", "/full"};
    return p[rand() % (sizeof p / sizeof *p)];
}
/* One wrong block number at a time: every use of it must give E_IO. */
static void wild_pointers(void) {
    struct sefs_super *s = (void *)base;
    uint32_t bad[] = {1, 2, s->bitmap, s->inodes, s->data - 1, s->blocks, s->blocks + 1, 1u << 31, ~0u, s->blocks - 1 /* free */};
    static const char *const path[] = {"/big", "/big", "/full/x"};
    for (int i = 0; i < 30; i++) {
        uint32_t ino, v = bad[i % 10], at = i / 10 == 1 ? 27 * SEFS_BLOCK : 0;     /* direct, pointer block, directory */
        char byte;
        struct file_stat st;
        start();
        if (fs_mount() || fs_stat(i / 10 == 2 ? "/full" : "/big", &st)) DIE("setup");
        struct sefs_inode *n = (struct sefs_inode *)(disk + s->inodes * SEFS_BLOCK) + st.id;
        *(i / 10 == 1 ? &n->indirect : &n->direct[0]) = v;
        n->crc = inode_crc(n);
        if (fs_mount()) DIE("mount");
        if (i / 10 == 2) {
            if (fs_mkdir("/full/x") != E_IO || fs_stat("/full/1", &st) != E_IO || fs_remove("/full") != E_IO) DIE("directory at block %u", v);
        } else if (fs_open(path[i / 10], OPEN_READ | OPEN_WRITE, &ino) || fs_read(ino, at, &byte, 1) != E_IO ||
                   fs_write(ino, at, "x", 1) != E_IO || fs_close(ino) || fs_remove("/big") != E_IO) DIE("file at block %u", v);
    }
}
/* One damaged inode or directory entry at a time. */
static void bad_records(void) {
    struct sefs_super *s = (void *)base;
    for (int i = 0; i < 12; i++) {
        struct file_stat root, st;
        struct dirent d;
        start();
        if (fs_mount() || fs_stat("/", &root) || fs_stat("/f", &st)) DIE("setup");
        struct sefs_inode *table = (struct sefs_inode *)(disk + s->inodes * SEFS_BLOCK), *n = table + st.id;
        struct sefs_entry *e = (void *)(disk + table[root.id].direct[0] * SEFS_BLOCK);     /* the first is /f */
        bool fix = true;
        switch (i) {
        case 0: n->size--; fix = false; break;              /* only the checksum can tell */
        case 1: n->type = 3; break;
        case 2: n->links = 2; break;
        case 3: n->size = MAX_FILE_SIZE + 1; break;
        case 4: n->type = FILE_DIRECTORY; break;            /* its size is not whole blocks */
        case 5: n->links = 0; break;
        case 6: e->name[0] = 'g'; fix = false; break;
        case 7: e->inode = 60000; break;
        case 8: e->inode = SEFS_ROOT; break;
        case 9: memset(e->name, 'x', FILE_NAME_MAX); break;
        case 10: e->name[0] = '/'; break;
        case 11: e->inode = 100; break;                     /* a free inode */
        }
        if (fix && i < 6) n->crc = inode_crc(n);
        if (fix && i > 6) e->crc = entry_crc(e);
        if (fs_mount()) DIE("mount");
        if (fs_list("/", 0, &d) != E_IO) DIE("record %d: listed", i);
        if (fs_stat("/f", &st) != E_IO) DIE("record %d: found", i);
        if (fs_stat("/d", &st)) DIE("record %d: hides others", i);
    }
}
static int fuzz(int count, int seed) {
    start();
    if (fs_mount() || make("/f") || put("/f", 0, 5000, 1) || fs_mkdir("/d") || fs_mkdir("/d/e") || make("/d/e/deep") ||
        put("/d/e/deep", 0, 300, 2) || make("/big") || put("/big", 0, 120000, 3) || fs_mkdir("/full")) DIE("setup");
    for (int i = 0; i < 70; i++) { char n[20]; snprintf(n, sizeof n, "/full/%d", i); if (make(n)) DIE("setup"); }
    memcpy(base, disk, disk_sectors * SECTOR);
    wild_pointers();
    bad_records();
    int mounts = 0;
    long good_calls = 0, bad_calls = 0;
    srand(seed);
    static uint8_t data[9000];
    for (int i = 0; i < count; i++) {
        alarm(20);                                          /* a hang ends the test */
        start();
        damage();
        if (fs_mount()) continue;
        mounts++;
        uint32_t open[4];
        int n = 0;
        for (int k = 0; k < 30; k++) {
            int64_t rc = 0;
            struct dirent d;
            struct file_stat st;
            switch (rand() % 11) {
            case 0: if (n < 4 && !(rc = fs_open(random_path(), OPEN_READ | OPEN_WRITE | (rand() % 2 ? OPEN_CREATE : 0) | (rand() % 4 ? 0 : OPEN_TRUNCATE), &open[n]))) n++; break;
            case 1: case 2: if (n) rc = fs_read(open[rand() % n], rand() % 2 ? rand() % 130000 : rand() % MAX_FILE_SIZE, data, rand() % sizeof data); break;
            case 3: case 4: if (n) rc = fs_write(open[rand() % n], rand() % 4 ? rand() % 130000 : rand() % (MAX_FILE_SIZE + 9), data, rand() % sizeof data); break;
            case 5: rc = fs_remove(random_path()); break;
            case 6: rc = fs_rename(random_path(), random_path()); break;
            case 7: rc = fs_mkdir(random_path()); break;
            case 8: { const char *p = random_path(); for (int m = 0; m < 80 && (rc = fs_list(p, m, &d)) == 1; m++) if (strnlen(d.name, 32) > 31) DIE("name"); break; }
            case 9: rc = fs_stat(random_path(), &st); break;
            case 10: if (n && rand() % 3 == 0) rc = fs_close(open[--n]); break;
            }
            if (rc < 0) bad_calls++; else good_calls++;
            unsigned dirty = 0;
            for (unsigned b = 0; b < BUFFERS; b++) dirty += buffers[b].dirty;
            if (dirty != dirty_count || dirty > JOURNAL_MAX) DIE("lost count of changed blocks");
        }
        while (n) fs_close(open[--n]);
    }
    printf("damage: %d corrupted disks, %d mounted, %ld calls worked, %ld gave errors, no memory errors\n", count, mounts, good_calls, bad_calls);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) return puts("usage: see the top of fuzz_fs.c"), 2;
    FILE *f = fopen(argv[2], "rb");
    if (!f) return puts("no image"), 2;
    fseek(f, 0, SEEK_END);
    disk_sectors = ftell(f) / SECTOR;
    rewind(f);
    base = malloc(disk_sectors * SECTOR);
    disk = malloc(disk_sectors * SECTOR);
    if (fread(base, SECTOR, disk_sectors, f) != disk_sectors) return puts("short image"), 2;
    if (!strcmp(argv[1], "damage")) return fuzz(atoi(argv[3]), argc > 4 ? atoi(argv[4]) : 1);
    FILE *out = strcmp(argv[3], "-") ? fopen(argv[3], "wb") : NULL;
    if (argc > 4) keep_every = atoi(argv[4]);
    if (!strcmp(argv[1], "cut")) cut(out); else error(out);
    return out ? fclose(out) : 0;
}
