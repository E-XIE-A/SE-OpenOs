/* Storage self-tests. Queue tests always run; the rest need a disk with a SEFS filesystem.
 * They work in /selftest and leave the disk as they found it. */
#include "blk.h"
#include "file.h"
#include "fs.h"
#include "virtio.h"

static int run(const char *arg) {
    int pid = proc_spawn("fstest", arg, 0);
    return pid < 0 ? pid : proc_wait((uint64_t)pid, 0);
}
/* A device is simulated by writing the "used" ring by hand. */
static bool answer(uint64_t page, struct virtq *q, uint16_t idx, uint32_t id, uint32_t len) {
    volatile uint16_t *used = (volatile uint16_t *)(page + 8192);
    volatile uint32_t *ring = (volatile uint32_t *)(page + 8192 + 4);
    ring[q->seen % q->num * 2] = id;
    ring[q->seen % q->num * 2 + 1] = len;
    used[1] = idx;
    uint32_t a = 0, b = 0;
    return virtq_poll(q, &a, &b) == VIRTQ_DONE && a == id && b == len;
}
static void test_queue(void (*check)(bool, const char *)) {
    static char bytes[64];
    struct virtq_seg seg[3] = {{ bytes, 16, false }, { bytes, 32, true }, { bytes, 1, true }};
    uint64_t page = P2V(pmm_alloc());
    struct virtq q;
    virtq_setup(&q, page, 8);
    int a = virtq_add(&q, seg, 3), b = virtq_add(&q, seg, 3);
    bool ok = a >= 0 && b >= 0 && a != b && virtq_add(&q, seg, 3) == -1;    /* only two descriptors left */
    uint32_t id, len;
    ok = ok && virtq_poll(&q, &id, &len) == VIRTQ_EMPTY;
    ok = ok && answer(page, &q, 1, (uint32_t)b, 33) && answer(page, &q, 2, (uint32_t)a, 0);     /* any order */
    for (uint16_t i = 3; i < 100 && ok; i++) ok = virtq_add(&q, seg, 3) >= 0 && answer(page, &q, i, (uint32_t)a, 1);
    check(ok, "disk queue: requests are tracked and descriptors reused");
    struct virtq fresh;
    memset((void *)page, 0, PAGE_SIZE);
    virtq_setup(&fresh, page, 8);
    a = virtq_add(&fresh, seg, 3);
    static const struct { uint16_t idx; uint32_t id, len; } lies[] = {
        {1, 1, 0}, {1, 3, 0}, {1, 8, 0}, {1, 0xffffffff, 0}, {1, 0x80000000, 0}, {1, 0, 34}, {1, 0, 0xffffffff}, {9, 0, 1}, {0xffff, 0, 1}};
    ok = a == 0;
    for (unsigned i = 0; i < sizeof lies / sizeof *lies; i++) {
        q = fresh;
        ok = ok && !answer(page, &q, lies[i].idx, lies[i].id, lies[i].len) && virtq_poll(&q, &id, &len) == VIRTQ_BROKEN;
    }
    q = fresh;
    ok = ok && answer(page, &q, 1, 0, 33) && !answer(page, &q, 2, 0, 1);    /* finished twice */
    check(ok, "disk queue: false ids, lengths and counts from the device are refused");
    pmm_free(V2P(page));
}
static bool clean(const char *dir) {        /* delete everything in one directory; one level is enough */
    struct dirent d;
    char path[PATH_MAX];
    int rc;
    while ((rc = fs_list(dir, 0, &d)) == 1) {
        size_t n = 0;
        for (const char *s = dir; *s; s++) path[n++] = *s;
        path[n++] = '/';
        for (const char *s = d.name; *s; s++) path[n++] = *s;
        path[n] = '\0';
        if (fs_remove(path)) return false;
    }
    return rc == 0;
}
static bool ready(void) {                   /* an empty /selftest */
    storage_lock(true);
    int rc = fs_mkdir("/selftest");
    bool ok = (rc == 0 || rc == E_EXIST) && clean("/selftest");
    storage_unlock();
    return ok;
}
static uint64_t blocks_free(void) {
    struct fs_usage u;
    storage_lock(true);
    fs_usage(&u);
    storage_unlock();
    return u.free_blocks * 100000 + u.free_inodes;
}
void test_storage(void (*check)(bool ok, const char *name)) {
    static const struct { const char *arg, *what; } cases[] = {
        {"basics", "files: create, write, read, truncate, list and delete"},
        {"paths", "files: bad paths and pointers are refused"},
        {"big", "files: more than 1 MiB survives a round trip"},
        {"append", "files: append, sharing and gaps"},
        {"open-delete", "files: a file deleted while open stays readable, then goes away"},
        {"directories", "files: nested directories and renames"},
        {"limits", "files: too many open files is reported"},
        {"redirect", "files: a child can inherit a file as its output"},
        {"full", "files: a full disk and the largest file are reported, nothing is lost"},
        {"share", "files: three programs at once do not disturb each other"},
    };
    test_queue(check);
    if (!storage_ready()) {
        check(run("no-disk") == 0, "files: without a usable disk every call reports an error");
        kprintf("SKIP: files: no usable disk\n");
        return;
    }
    if (blk_read_only()) { kprintf("SKIP: files: the disk is read-only\n"); return; }
    static uint8_t sector[SECTOR * (BLK_MAX_SECTORS + 1)];
    storage_lock(true);
    uint64_t end = blk_sectors();
    check(!blk_read(end - 1, sector, 1) && !blk_read(end - 8, sector, 8) && blk_read(end, sector, 1) && blk_read(end - 7, sector, 8) &&
          blk_read(~0UL, sector, 8) && blk_read(0, sector, 0) && blk_read(0, sector, 9) && blk_write(end, sector, 1) && !blk_read(0, sector, 1),
          "disk: requests outside the disk are refused");
    storage_unlock();

    size_t pages = pmm_free_count();
    ready();                                /* the directory entry itself may need a block that is then kept */
    uint64_t before = blocks_free();
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        int status = run(cases[i].arg);
        if (status) kprintf("      status %d\n", status);
        check(status == 0 && files_open() == 0, cases[i].what);
        if (!ready()) check(false, "files: the test directory can be emptied");
    }
    /* Kill programs at many different moments, in the middle of file operations. */
    bool ok = true;
    for (int i = 0; i < 25 && ok; i++) {
        int a = proc_spawn("fstest", "hammer-A", 0), b = proc_spawn("fstest", "hammer-B", 0);
        thread_sleep(1 + (uint64_t)i % 5);
        for (uint64_t spin = read_sysreg(cntvct_el0) + (uint64_t)i * 7919 % 50000; read_sysreg(cntvct_el0) < spin;) { }
        proc_kill((uint64_t)a, 0);
        proc_kill((uint64_t)b, 0);
        ok = a > 0 && b > 0 && proc_wait((uint64_t)a, 0) == STATUS_KILLED && proc_wait((uint64_t)b, 0) == STATUS_KILLED && !files_open();
    }
    check(ok && ready(), "files: programs killed in the middle of file work leave nothing locked or open");
    storage_lock(true);
    struct file_stat s;
    ok = clean("/selftest") && fs_remove("/selftest") == 0 && fs_stat("/selftest", &s) == E_NOENT;
    storage_unlock();
    check(ok && storage_remount() == 0, "files: the disk can be mounted again");
    ready();
    check(blocks_free() == before && pmm_free_count() == pages, "files: no disk block, file slot or memory page is lost");
    storage_lock(true);
    fs_remove("/selftest");
    storage_unlock();
}

/* Boot arguments for the power-cut tests: test=cut-N writes until N sectors are on the disk and
 * then switches the machine off; test=cut-check looks at what the next start finds. */
bool storage_boot_test(const char *mode) {
    static const char cut[] = "test=cut-";
    for (size_t i = 0; i < sizeof cut - 1; i++) if (mode[i] != cut[i]) return false;
    const char *what = mode + sizeof cut - 1;
    if (streq(what, "check")) {
        kprintf("CUT-CHECK: %s\n", storage_ready() && run("cut-check") == 0 ? "PASS" : "FAIL");
        storage_sync();
        return true;
    }
    int64_t n = 0;
    if (!*what) return false;
    for (; *what; what++) {
        if (*what < '0' || *what > '9' || n > 100000000) return false;
        n = n * 10 + (*what - '0');
    }
    uint64_t start = blk_written;
    blk_stop_after = n;
    int status = run("cut-work");
    kprintf("CUT-WORK: status %d, %lu sectors\n", status, blk_written - start);
    return true;
}
