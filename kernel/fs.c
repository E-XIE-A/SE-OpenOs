/* SEFS. Format and power-cut design: fs.h. Everything read from the disk is checked before use:
 * damage gives E_IO, never a wild access or an endless loop. */
#include "fs.h"
#include "blk.h"
#include "block.h"
#include "kernel.h"

#define SECTORS (SEFS_BLOCK / SECTOR)
#define BUFFERS (JOURNAL_MAX + 16)          /* always at least 16 that are not waiting for a commit */

/* A dirty buffer holds uncommitted metadata and is never evicted. A pointer to a clean one is
 * only good until the next get(). */
struct buffer {
    uint32_t block;
    bool valid, dirty;
    uint64_t last_used;
    union {
        uint8_t byte[SEFS_BLOCK];
        uint32_t word[SEFS_BLOCK / 4];
        struct sefs_inode inode[INODES_PER_BLOCK];
        struct sefs_entry entry[ENTRIES_PER_BLOCK];
        struct sefs_super super;
        struct sefs_journal journal;
    } u;
};
static struct buffer buffers[BUFFERS], scratch;
static uint32_t dirty_count;
static uint64_t use_clock;

static struct sefs_super sb;
static bool mounted, read_only, data_waiting;
static uint32_t free_blocks, free_inodes, block_hint, inode_count;
static uint32_t saved_blocks, saved_inodes;
static uint32_t floor_blocks, floor_inodes;    /* quotas: perm.c sets them around each operation */
static bool floor_hit;
static uint8_t opens[MAX_INODE_BLOCKS * INODES_PER_BLOCK];

static uint32_t crc_by_hand(uint32_t crc, const uint8_t *p, size_t n) {
    static uint32_t table[16];
    if (!table[1])
        for (uint32_t i = 0; i < 16; i++) {
            uint32_t c = i;
            for (int k = 0; k < 4; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
            table[i] = c;
        }
    while (n--) {
        crc ^= *p++;
        crc = crc >> 4 ^ table[crc & 15];
        crc = crc >> 4 ^ table[crc & 15];
    }
    return crc;
}
#if !__STDC_HOSTED__                        /* tests also build this file for the PC */
/* Most processors can do it themselves, eight bytes in one instruction. */
static uint32_t crc_by_processor(uint32_t crc, const uint8_t *p, size_t n) {
    for (; n && (uintptr_t)p & 7; n--, p++) __asm__(".arch_extension crc\n crc32b %w0, %w0, %w1" : "+r"(crc) : "r"(*p));
    for (; n >= 8; n -= 8, p += 8) __asm__(".arch_extension crc\n crc32x %w0, %w0, %x1" : "+r"(crc) : "r"(*(const block_eight *)(const void *)p));
    for (; n; n--, p++) __asm__(".arch_extension crc\n crc32b %w0, %w0, %w1" : "+r"(crc) : "r"(*p));
    return crc;
}
bool crc32_agrees(void) {                   /* tests only: both ways, every start and length */
    uint8_t text[96];
    for (size_t i = 0; i < sizeof text; i++) text[i] = (uint8_t)(i * 151 + (i >> 3));
    if (!(read_sysreg(id_aa64isar0_el1) >> 16 & 15)) return true;       /* there is only one way */
    for (size_t from = 0; from < 16; from++)
        for (size_t n = 0; from + n <= sizeof text; n++)
            if (crc_by_hand((uint32_t)(n * 0x01234567u), text + from, n) != crc_by_processor((uint32_t)(n * 0x01234567u), text + from, n)) return false;
    return true;
}
#endif
uint32_t crc32(uint32_t crc, const void *data, size_t n) {
#if !__STDC_HOSTED__
    if (read_sysreg(id_aa64isar0_el1) >> 16 & 15) return ~crc_by_processor(~crc, data, n);
#endif
    return ~crc_by_hand(~crc, data, n);
}

/* ---- buffers ---- */
static int offline(void) {                  /* the disk stopped working half way: trust nothing until the next mount */
    if (mounted) kprintf("filesystem: disk error, files are off until restart\n");
    mounted = false;
    return E_IO;
}
static int read_block(uint32_t block, void *to) { return blk_read((uint64_t)block * SECTORS, to, SECTORS); }
static int write_block(uint32_t block, const void *from) { return blk_write((uint64_t)block * SECTORS, from, SECTORS); }

static struct buffer *cached(uint32_t block) {
    for (unsigned i = 0; i < BUFFERS; i++) if (buffers[i].valid && buffers[i].block == block) return &buffers[i];
    return NULL;
}
static struct buffer *claim(uint32_t block) {   /* the buffer for a block; contents only if it was cached */
    struct buffer *b = cached(block);
    if (!b) {
        for (unsigned i = 0; i < BUFFERS; i++) {
            if (buffers[i].dirty) continue;
            if (!b || !buffers[i].valid || (b->valid && buffers[i].last_used < b->last_used)) b = &buffers[i];
            if (!b->valid) break;
        }
        b->valid = false;
        b->block = block;
    }
    b->last_used = ++use_clock;
    return b;
}
static int get(uint32_t block, struct buffer **out) {
    if (block >= sb.blocks) return E_IO;
    struct buffer *b = claim(block);
    if (!b->valid && read_block(block, b->u.byte)) return E_IO;
    b->valid = true;
    *out = b;
    return 0;
}
static struct buffer *get_empty(uint32_t block) {
    struct buffer *b = claim(block);
    memset(b->u.byte, 0, SEFS_BLOCK);
    b->valid = true;
    return b;
}
static int mark(struct buffer *b) {         /* call before changing metadata */
    if (b->dirty) return 0;
    if (dirty_count == JOURNAL_MAX) return E_LIMIT;
    b->dirty = true;
    dirty_count++;
    return 0;
}
static int get_marked(uint32_t block, struct buffer **out) {
    int rc = get(block, out);
    return rc ? rc : mark(*out);
}
static void forget(uint32_t block) {
    struct buffer *b = cached(block);
    if (!b) return;
    if (b->dirty) dirty_count--;
    b->dirty = b->valid = false;
}

/* ---- commit ---- */
static int clear_journal(void) {
    memset(&scratch.u, 0, SECTOR);
    return blk_write((uint64_t)sb.journal * SECTORS, scratch.u.byte, 1);
}
static int commit(void) {
    if (!mounted) return E_IO;
    if (data_waiting && blk_flush()) return offline();      /* contents first, then the sizes that reveal them */
    data_waiting = false;
    if (!dirty_count) return 0;
    struct sefs_journal *j = &scratch.u.journal;
    memset(j, 0, sizeof *j);
    j->magic = JOURNAL_MAGIC;
    for (unsigned i = 0; i < BUFFERS; i++) if (buffers[i].dirty) j->block[j->count++] = buffers[i].block;
    uint32_t crc = crc32(0, j, sizeof *j), n = 0;
    for (unsigned i = 0; i < BUFFERS; i++) {
        if (!buffers[i].dirty) continue;
        crc = crc32(crc, buffers[i].u.byte, SEFS_BLOCK);
        if (write_block(sb.journal + 1 + n++, buffers[i].u.byte)) return offline();
    }
    j->crc = crc;
    if (blk_write((uint64_t)sb.journal * SECTORS, j, 1) || blk_flush()) return offline();
    for (unsigned i = 0; i < BUFFERS; i++)
        if (buffers[i].dirty && write_block(buffers[i].block, buffers[i].u.byte)) return offline();
    if (blk_flush() || clear_journal()) return offline();   /* replaying twice is harmless, so no third flush */
    for (unsigned i = 0; i < BUFFERS; i++) buffers[i].dirty = false;
    dirty_count = 0;
    return 0;
}
/* Everything except fs_write is one transaction: begin, change buffers, finish. File writes
 * collect until the next commit. They never free blocks, so a block that is free in memory is
 * also free on the disk and can be written directly. */
static int begin(void) {
    if (read_only) return E_IO;
    int rc = commit();
    saved_blocks = free_blocks;
    saved_inodes = free_inodes;
    return rc;
}
static int finish(int rc) {
    if (!rc) return commit();
    for (unsigned i = 0; i < BUFFERS; i++) if (buffers[i].dirty) buffers[i].dirty = buffers[i].valid = false;
    dirty_count = 0;
    free_blocks = saved_blocks;
    free_inodes = saved_inodes;
    return rc;
}
static int replay(void) {
    if (read_block(sb.journal, scratch.u.byte)) return E_IO;
    struct sefs_journal j = scratch.u.journal;
    if (j.magic != JOURNAL_MAGIC || !j.count || j.count > JOURNAL_MAX) return 0;
    uint32_t want = j.crc;
    j.crc = 0;
    uint32_t crc = crc32(0, &j, sizeof j);
    for (uint32_t i = 0; i < j.count; i++) {
        if (j.block[i] < sb.bitmap || j.block[i] >= sb.blocks) return 0;
        if (read_block(sb.journal + 1 + i, scratch.u.byte)) return E_IO;
        crc = crc32(crc, scratch.u.byte, SEFS_BLOCK);
    }
    if (crc != want) return 0;              /* power was cut before the commit was complete */
    if (read_only) return E_IO;
    for (uint32_t i = 0; i < j.count; i++)
        if (read_block(sb.journal + 1 + i, scratch.u.byte) || write_block(j.block[i], scratch.u.byte)) return E_IO;
    if (blk_flush() || clear_journal() || blk_flush()) return E_IO;
    kprintf("filesystem: finished a change that a power cut interrupted\n");
    return 0;
}

/* ---- blocks ---- */
static int check_block(uint32_t p) {        /* a pointer read from the disk */
    struct buffer *b;
    if (p < sb.data || p >= sb.blocks) return E_IO;
    int rc = get(sb.bitmap + p / BITS_PER_BLOCK, &b);
    if (rc) return rc;
    return b->u.word[p % BITS_PER_BLOCK / 32] >> p % 32 & 1 ? 0 : E_IO;
}
static int alloc_block(uint32_t *out) {
    if (floor_blocks && free_blocks <= floor_blocks) { floor_hit = true; return E_NOSPC; }
    uint32_t first = block_hint / BITS_PER_BLOCK, w = block_hint % BITS_PER_BLOCK / 32;
    for (uint32_t k = 0; k <= sb.bitmap_blocks; k++, w = 0) {
        struct buffer *b;
        uint32_t map = (first + k) % sb.bitmap_blocks;
        int rc = get(sb.bitmap + map, &b);
        if (rc) return rc;
        while (w < SEFS_BLOCK / 4 && b->u.word[w] == ~0u) w++;
        if (w == SEFS_BLOCK / 4) continue;
        uint32_t p = map * BITS_PER_BLOCK + w * 32 + (uint32_t)__builtin_ctz(~b->u.word[w]);
        if (p < sb.data || p >= sb.blocks) return E_IO;
        if ((rc = mark(b))) return rc;
        b->u.word[w] |= 1u << p % 32;
        if (free_blocks) free_blocks--;
        *out = block_hint = p;
        return 0;
    }
    return E_NOSPC;
}
static int free_block(uint32_t p) {
    struct buffer *b;
    int rc = check_block(p);
    if (!rc) rc = get_marked(sb.bitmap + p / BITS_PER_BLOCK, &b);
    if (rc) return rc;
    b->u.word[p % BITS_PER_BLOCK / 32] &= ~(1u << p % 32);
    free_blocks++;
    if (p < block_hint) block_hint = p;
    forget(p);
    return 0;
}

/* ---- inodes ---- */
static uint32_t inode_crc(const struct sefs_inode *n) { return crc32(0, (const uint8_t *)n + 4, sizeof *n - 4); }
static bool all_zero(const void *p, size_t n) {
    for (const uint8_t *b = p; n--; b++) if (*b) return false;
    return true;
}
/* type is 0 for a free inode. */
static int load_inode(uint32_t ino, struct sefs_inode *n) {
    struct buffer *b;
    if (!ino || ino >= inode_count) return E_IO;
    int rc = get(sb.inodes + ino / INODES_PER_BLOCK, &b);
    if (rc) return rc;
    *n = b->u.inode[ino % INODES_PER_BLOCK];
    if (all_zero(n, sizeof *n)) return 0;
    if (n->crc != inode_crc(n) || n->links > 1 || n->size > MAX_FILE_SIZE) return E_IO;
    if (n->type != FILE_REGULAR && (n->type != FILE_DIRECTORY || n->size % SEFS_BLOCK)) return E_IO;
    return 0;
}
static int save_inode(uint32_t ino, struct sefs_inode *n) {
    struct buffer *b;
    int rc = get_marked(sb.inodes + ino / INODES_PER_BLOCK, &b);
    if (rc) return rc;
    if (n->type) n->crc = inode_crc(n); else memset(n, 0, sizeof *n);
    b->u.inode[ino % INODES_PER_BLOCK] = *n;
    return 0;
}
static int load_linked(uint32_t ino, struct sefs_inode *n) {    /* one that a directory refers to */
    int rc = load_inode(ino, n);
    return rc ? rc : n->type && n->links ? 0 : E_IO;
}
static int load_open(uint32_t ino, struct sefs_inode *n) {
    if (!mounted) return E_IO;
    int rc = load_inode(ino, n);
    return rc ? rc : n->type == FILE_REGULAR ? 0 : E_IO;
}
static int create_inode(uint16_t type, uint32_t *ino) {
    if (floor_inodes && free_inodes <= floor_inodes) { floor_hit = true; return E_NOSPC; }
    for (uint32_t i = SEFS_ROOT + 1; i < inode_count; i++) {
        struct buffer *b;
        int rc = get(sb.inodes + i / INODES_PER_BLOCK, &b);
        if (rc) return rc;
        if (opens[i] || !all_zero(&b->u.inode[i % INODES_PER_BLOCK], sizeof b->u.inode[0])) continue;
        struct sefs_inode n = { .type = type, .links = 1 };
        *ino = i;
        if (free_inodes) free_inodes--;
        return save_inode(i, &n);
    }
    return E_NOSPC;
}

/* ---- file blocks ---- */
static int find_block(const struct sefs_inode *n, uint32_t index, uint32_t *out) {  /* 0 = not allocated */
    uint32_t p = 0;
    if (index < DIRECT) p = n->direct[index];
    else if (index < MAX_FILE_BLOCKS && n->indirect) {
        struct buffer *b;
        int rc = check_block(n->indirect);
        if (!rc) rc = get(n->indirect, &b);
        if (rc) return rc;
        p = b->u.word[index - DIRECT];
    }
    *out = p;
    return p ? check_block(p) : 0;
}
/* Changes n in memory; the caller saves it. */
static int add_block(struct sefs_inode *n, uint32_t index, uint32_t *out) {
    struct buffer *table = NULL;
    uint32_t fresh = 0;
    int rc;
    if (index >= MAX_FILE_BLOCKS) return E_LIMIT;
    if (index >= DIRECT) {
        if (n->indirect) {
            if ((rc = check_block(n->indirect)) || (rc = get_marked(n->indirect, &table))) return rc;
        } else {
            if ((rc = alloc_block(&fresh))) return rc;
            table = get_empty(fresh);
            if ((rc = mark(table))) { free_block(fresh); return rc; }
        }
    }
    if ((rc = alloc_block(out))) {
        if (fresh) free_block(fresh);       /* its bitmap block is still in memory */
        return rc;
    }
    if (table) table->u.word[index - DIRECT] = *out; else n->direct[index] = *out;
    if (fresh) n->indirect = fresh;
    return 0;
}
static int free_contents(struct sefs_inode *n) {
    int rc;
    for (uint32_t i = 0; i < DIRECT; i++)
        if (n->direct[i] && (rc = free_block(n->direct[i]))) return rc;
    if (n->indirect) {
        if ((rc = check_block(n->indirect))) return rc;
        for (uint32_t i = 0; i < POINTERS; i++) {
            struct buffer *b;
            if ((rc = get(n->indirect, &b))) return rc;     /* again each time: free_block may evict it */
            if (b->u.word[i] && (rc = free_block(b->u.word[i]))) return rc;
        }
        if ((rc = free_block(n->indirect))) return rc;
    }
    memset(n->direct, 0, sizeof n->direct);
    n->indirect = 0;
    n->size = 0;
    return 0;
}
static int destroy(uint32_t ino, struct sefs_inode *n) {
    int rc = free_contents(n);
    if (rc) return rc;
    memset(n, 0, sizeof *n);
    free_inodes++;
    return save_inode(ino, n);
}
/* The last name of a file has gone. Its contents stay while somebody has it open. */
static int drop(uint32_t ino, struct sefs_inode *n) {
    if (!opens[ino]) return destroy(ino, n);
    n->links = 0;
    return save_inode(ino, n);
}

/* ---- names ---- */
static bool char_ok(char c) { return c >= 32 && c < 127 && c != '/'; }
static size_t name_length(const char *s) {  /* 0 = not a valid name */
    size_t n = 0;
    while (n < FILE_NAME_MAX && char_ok(s[n])) n++;
    if (n >= FILE_NAME_MAX || (s[n] && s[n] != '/')) return 0;
    if (s[0] == '.' && (n == 1 || (n == 2 && s[1] == '.'))) return 0;
    return n;
}
bool fs_path_ok(const char *path) {
    if (path[0] != '/') return false;
    if (!path[1]) return true;
    for (const char *p = path; *p;) {
        size_t n = name_length(++p);
        if (!n) return false;
        p += n;
    }
    return true;
}
static uint32_t entry_crc(const struct sefs_entry *e) { return crc32(crc32(0, &e->inode, 4), e->name, FILE_NAME_MAX); }
static bool entry_ok(const struct sefs_entry *e) {
    if (e->crc != entry_crc(e) || e->inode <= SEFS_ROOT || e->inode >= inode_count) return false;
    size_t n = name_length(e->name);
    return n && !e->name[n];
}
static bool names_equal(const char *entry, const char *name, size_t n) {
    for (size_t i = 0; i < n; i++) if (entry[i] != name[i]) return false;
    return !entry[n];
}
static int directory_block(const struct sefs_inode *dir, uint32_t index, struct buffer **b) {
    uint32_t p = 0;
    int rc = find_block(dir, index, &p);
    return rc ? rc : p ? get(p, b) : E_IO;  /* directories have no gaps */
}
/* Finds a name in a directory. A damaged entry makes "not found" uncertain, so that is E_IO. */
static int find_name(const struct sefs_inode *dir, const char *name, size_t n, uint32_t *ino, uint32_t *slot) {
    bool damaged = false;
    for (uint32_t i = 0; i < dir->size / SEFS_BLOCK; i++) {
        struct buffer *b;
        int rc = directory_block(dir, i, &b);
        if (rc) return rc;
        for (uint32_t k = 0; k < ENTRIES_PER_BLOCK; k++) {
            const struct sefs_entry *e = &b->u.entry[k];
            if (!e->inode) continue;
            if (!entry_ok(e)) { damaged = true; continue; }
            if (!names_equal(e->name, name, n)) continue;
            *ino = e->inode;
            *slot = i * ENTRIES_PER_BLOCK + k;
            return 0;
        }
    }
    return damaged ? E_IO : E_NOENT;
}
static int set_entry(const struct sefs_inode *dir, uint32_t slot, const char *name, uint32_t ino) {
    struct buffer *b;
    int rc = directory_block(dir, slot / ENTRIES_PER_BLOCK, &b);
    if (!rc) rc = mark(b);
    if (rc) return rc;
    struct sefs_entry *e = &b->u.entry[slot % ENTRIES_PER_BLOCK];
    memset(e, 0, sizeof *e);
    if (!ino) return 0;
    e->inode = ino;
    for (size_t i = 0, n = name_length(name); i < n; i++) e->name[i] = name[i];
    e->crc = entry_crc(e);
    return 0;
}
static int add_entry(uint32_t dir_ino, const char *name, uint32_t ino) {
    struct sefs_inode dir;
    int rc = load_inode(dir_ino, &dir);
    if (rc) return rc;
    uint32_t count = (uint32_t)(dir.size / SEFS_BLOCK), p;
    for (uint32_t i = 0; i < count; i++) {
        struct buffer *b;
        if ((rc = directory_block(&dir, i, &b))) return rc;
        for (uint32_t k = 0; k < ENTRIES_PER_BLOCK; k++)
            if (!b->u.entry[k].inode) return set_entry(&dir, i * ENTRIES_PER_BLOCK + k, name, ino);
    }
    if ((rc = add_block(&dir, count, &p)) || (rc = mark(get_empty(p)))) return rc;
    dir.size += SEFS_BLOCK;
    if ((rc = save_inode(dir_ino, &dir))) return rc;
    return set_entry(&dir, count * ENTRIES_PER_BLOCK, name, ino);
}
/* Where a path leads. E_NOENT with parent set means only the last name is missing. */
struct place { uint32_t parent, slot, ino; const char *name; };
static int walk(const char *path, struct place *at) {
    *at = (struct place){ .ino = SEFS_ROOT };
    if (!mounted) return E_IO;
    if (!fs_path_ok(path)) return E_INVAL;
    if (!path[1]) return 0;
    for (const char *p = path + 1;;) {
        struct sefs_inode dir;
        size_t n = name_length(p);
        int rc = load_linked(at->ino, &dir);
        if (rc) return rc;
        if (dir.type != FILE_DIRECTORY) { at->parent = 0; return E_NOENT; }
        bool last = !p[n];
        at->name = p;
        at->parent = last ? at->ino : 0;
        if ((rc = find_name(&dir, p, n, &at->ino, &at->slot)) || last) return rc;
        p += n + 1;
    }
}
static int find(const char *path, struct place *at, struct sefs_inode *n) {     /* the thing itself must exist */
    int rc = walk(path, at);
    return rc ? rc : load_linked(at->ino, n);
}

/* ---- interface ---- */
static int create(uint16_t type, struct place *at) {    /* after walk said E_NOENT with a parent */
    int rc = begin();
    if (rc) return rc;
    uint32_t ino = 0;
    rc = create_inode(type, &ino);
    if (!rc) rc = add_entry(at->parent, at->name, ino);
    at->ino = ino;
    return finish(rc);
}
int fs_open(const char *path, uint64_t flags, uint32_t *ino) {
    struct place at;
    struct sefs_inode n;
    bool writes = flags & OPEN_WRITE;
    if ((flags & ~(uint64_t)OPEN_ALL) || !(flags & (OPEN_READ | OPEN_WRITE)) ||
        (!writes && (flags & (OPEN_CREATE | OPEN_TRUNCATE | OPEN_APPEND)))) return E_INVAL;
    int rc = walk(path, &at);
    if (writes && read_only && (!rc || rc == E_NOENT)) return E_IO;
    if (rc == E_NOENT && at.parent && (flags & OPEN_CREATE)) rc = create(FILE_REGULAR, &at);
    if (!rc) rc = load_linked(at.ino, &n);
    if (rc) return rc;
    if (n.type != FILE_REGULAR) return E_INVAL;
    if (opens[at.ino] == 255) return E_LIMIT;
    if ((flags & OPEN_TRUNCATE) && (n.size || n.direct[0])) {
        if ((rc = begin())) return rc;
        if (!(rc = free_contents(&n))) rc = save_inode(at.ino, &n);
        if ((rc = finish(rc))) return rc;
    }
    opens[at.ino]++;
    *ino = at.ino;
    return 0;
}
int fs_close(uint32_t ino) {
    struct sefs_inode n;
    if (ino >= inode_count || !opens[ino]) return E_INVAL;
    opens[ino]--;
    int rc = read_only ? 0 : commit();
    if (rc || opens[ino]) return rc;
    if ((rc = load_open(ino, &n)) || n.links) return rc;
    if ((rc = begin())) return rc;
    return finish(destroy(ino, &n));        /* if this fails, the next mount tries again */
}
int64_t fs_size(uint32_t ino) {
    struct sefs_inode n;
    int rc = load_open(ino, &n);
    return rc ? rc : (int64_t)n.size;
}
int64_t fs_read(uint32_t ino, uint64_t offset, void *buf, size_t n) {
    struct sefs_inode node;
    int rc = load_open(ino, &node);
    if (rc) return rc;
    if (offset >= node.size) return 0;
    if (n > node.size - offset) n = (size_t)(node.size - offset);
    size_t done = 0;
    while (done < n) {
        uint32_t p, at = (uint32_t)((offset + done) % SEFS_BLOCK);
        size_t part = n - done < SEFS_BLOCK - at ? n - done : SEFS_BLOCK - at;
        struct buffer *b;
        if ((rc = find_block(&node, (uint32_t)((offset + done) / SEFS_BLOCK), &p)) || (p && (rc = get(p, &b))))
            return done ? (int64_t)done : rc;
        if (p) memcpy((char *)buf + done, b->u.byte + at, part); else memset((char *)buf + done, 0, part);
        done += part;
    }
    return (int64_t)done;
}
/* Part of one block. Either all of it happens or nothing changes. */
static int write_part(uint32_t ino, uint64_t offset, const void *buf, uint32_t n) {
    struct sefs_inode node;
    struct buffer *b;
    uint32_t p, index = (uint32_t)(offset / SEFS_BLOCK), at = (uint32_t)(offset % SEFS_BLOCK);
    int rc;
    if (dirty_count + 6 > JOURNAL_MAX && (rc = commit())) return rc;    /* needs at most 4 */
    if ((rc = load_open(ino, &node)) || (rc = find_block(&node, index, &p))) return rc;
    if ((rc = get_marked(sb.inodes + ino / INODES_PER_BLOCK, &b))) return rc;   /* so save_inode cannot fail */
    bool fresh = !p;
    if (fresh) {
        if ((rc = add_block(&node, index, &p))) return rc;
        b = get_empty(p);                   /* write all of it: no trace of a deleted file */
    } else if ((rc = get(p, &b))) return rc;
    memcpy(b->u.byte + at, buf, n);
    uint32_t first = fresh ? 0 : at / SECTOR, last = fresh ? SECTORS - 1 : (at + n - 1) / SECTOR;
    if (blk_write((uint64_t)p * SECTORS + first, b->u.byte + first * SECTOR, last - first + 1)) return offline();
    data_waiting = true;
    if (offset + n > node.size) node.size = offset + n;
    return save_inode(ino, &node);
}
int64_t fs_write(uint32_t ino, uint64_t offset, const void *buf, size_t n) {
    if (read_only || !mounted) return E_IO;
    size_t done = 0;
    while (done < n) {
        if (offset + done >= MAX_FILE_SIZE) return done ? (int64_t)done : E_LIMIT;
        uint32_t room = SEFS_BLOCK - (uint32_t)((offset + done) % SEFS_BLOCK);
        uint32_t part = n - done < room ? (uint32_t)(n - done) : room;
        int rc = write_part(ino, offset + done, (const char *)buf + done, part);
        if (rc) return done ? (int64_t)done : rc;
        done += part;
    }
    return (int64_t)done;
}
int fs_list(const char *path, uint64_t index, struct dirent *out) {
    struct place at;
    struct sefs_inode dir, n;
    int rc = find(path, &at, &dir);
    if (rc) return rc;
    if (dir.type != FILE_DIRECTORY) return E_INVAL;
    for (uint32_t i = 0; i < dir.size / SEFS_BLOCK; i++) {
        struct buffer *b;
        if ((rc = directory_block(&dir, i, &b))) return rc;
        for (uint32_t k = 0; k < ENTRIES_PER_BLOCK; k++) {
            if (!b->u.entry[k].inode || index--) continue;
            struct sefs_entry e = b->u.entry[k];
            if (!entry_ok(&e) || load_linked(e.inode, &n)) return E_IO;
            memset(out, 0, sizeof *out);
            memcpy(out->name, e.name, FILE_NAME_MAX);
            out->type = n.type;
            out->size = n.type == FILE_REGULAR ? n.size : 0;
            return 1;
        }
    }
    return 0;
}
int fs_stat(const char *path, struct file_stat *out) {
    struct place at;
    struct sefs_inode n;
    int rc = find(path, &at, &n);
    if (rc) return rc;
    *out = (struct file_stat){ .size = n.type == FILE_REGULAR ? n.size : 0, .type = n.type, .id = at.ino };
    return 0;
}
int fs_mkdir(const char *path) {
    struct place at;
    int rc = walk(path, &at);
    if (!rc) return E_EXIST;
    return rc == E_NOENT && at.parent ? create(FILE_DIRECTORY, &at) : rc;
}
int fs_remove(const char *path) {
    struct place at;
    struct sefs_inode n, dir;
    int rc = find(path, &at, &n);
    if (rc) return rc;
    if (!at.parent) return E_INVAL;         /* the root */
    if (n.type == FILE_DIRECTORY)
        for (uint32_t i = 0; i < n.size / SEFS_BLOCK; i++) {
            struct buffer *b;
            if ((rc = directory_block(&n, i, &b))) return rc;
            for (uint32_t k = 0; k < ENTRIES_PER_BLOCK; k++) if (b->u.entry[k].inode) return E_EXIST;
        }
    if ((rc = begin())) return rc;
    if (!(rc = load_inode(at.parent, &dir)) && !(rc = set_entry(&dir, at.slot, NULL, 0))) rc = drop(at.ino, &n);
    return finish(rc);
}
int fs_rename(const char *from, const char *to) {
    struct place a, b;
    struct sefs_inode n, old, dir;
    int rc = find(from, &a, &n);
    if (rc) return rc;
    rc = walk(to, &b);
    if (rc && !(rc == E_NOENT && b.parent)) return rc;
    bool replace = !rc;
    if (!a.parent || !b.parent) return E_INVAL;
    if (replace && a.ino == b.ino) return 0;
    size_t i = 0;
    while (from[i] && from[i] == to[i]) i++;
    if (!from[i] && to[i] == '/') return E_INVAL;           /* a directory into itself */
    if (replace) {
        if ((rc = load_linked(b.ino, &old))) return rc;
        if (n.type != FILE_REGULAR || old.type != FILE_REGULAR) return E_EXIST;
    }
    if ((rc = begin())) return rc;
    if (!(rc = load_inode(a.parent, &dir))) rc = set_entry(&dir, a.slot, NULL, 0);
    if (!rc && !replace) rc = add_entry(b.parent, b.name, a.ino);
    if (!rc && replace && !(rc = load_inode(b.parent, &dir)) && !(rc = set_entry(&dir, b.slot, b.name, a.ino)))
        rc = drop(b.ino, &old);
    return finish(rc);
}
int fs_sync(void) { return read_only && mounted ? 0 : commit(); }
bool fs_mounted(void) { return mounted; }
bool fs_set_floor(uint32_t blocks, uint32_t inodes) {
    bool hit = floor_hit;
    floor_blocks = blocks;
    floor_inodes = inodes;
    floor_hit = false;
    return hit;
}
void fs_usage(struct fs_usage *out) {
    *out = mounted ? (struct fs_usage){ sb.blocks - sb.data, free_blocks, inode_count - 2, free_inodes } : (struct fs_usage){ 0 };
}

/* ---- mount ---- */
static bool magic_ok(void) {
    static const char magic[9] = SEFS_MAGIC;
    for (int i = 0; i < 8; i++) if (sb.magic[i] != magic[i]) return false;
    return true;
}
static bool super_ok(uint64_t disk_blocks) {
    /* The layout follows from two numbers; nothing else is accepted. */
    return sb.crc == crc32(0, &sb, sizeof sb - 4) && sb.version == SEFS_VERSION && sb.block_size == SEFS_BLOCK &&
           sb.blocks <= disk_blocks && sb.blocks <= MAX_BITMAP * BITS_PER_BLOCK &&
           sb.inode_blocks && sb.inode_blocks <= MAX_INODE_BLOCKS && sb.journal == 1 && sb.bitmap == 2 + JOURNAL_MAX &&
           sb.bitmap_blocks == (sb.blocks + BITS_PER_BLOCK - 1) / BITS_PER_BLOCK && sb.bitmap_blocks &&
           sb.inodes == sb.bitmap + sb.bitmap_blocks && sb.data == sb.inodes + sb.inode_blocks && sb.data < sb.blocks;
}
static int count_free(void) {
    for (uint32_t i = 0; i < sb.bitmap_blocks; i++) {
        struct buffer *b;
        int rc = get(sb.bitmap + i, &b);
        if (rc) return rc;
        for (uint32_t w = 0; w < SEFS_BLOCK / 4; w++)
            for (uint32_t bits = ~b->u.word[w]; bits; bits &= bits - 1) free_blocks++;
    }
    return 0;
}
int fs_mount(void) {
    mounted = data_waiting = false;
    memset(buffers, 0, sizeof buffers);
    memset(opens, 0, sizeof opens);
    dirty_count = free_blocks = free_inodes = block_hint = 0;
    read_only = blk_read_only();
    memset(&sb, 0, sizeof sb);
    if (blk_sectors() < SECTORS || read_block(0, scratch.u.byte)) return E_IO;
    sb = scratch.u.super;
    if (!magic_ok()) return E_NOENT;
    if (!super_ok(blk_sectors() / SECTORS)) return E_IO;
    inode_count = sb.inode_blocks * INODES_PER_BLOCK;
    int rc = replay();
    if (rc || (rc = count_free())) return rc;
    struct sefs_inode n;
    if (load_linked(SEFS_ROOT, &n) || n.type != FILE_DIRECTORY) return E_IO;
    mounted = true;
    for (uint32_t i = SEFS_ROOT + 1; i < inode_count; i++) {
        if (load_inode(i, &n)) continue;    /* damaged: leave it for sefs.py check */
        if (!n.type) { free_inodes++; continue; }
        if (n.links || read_only) continue;
        if ((rc = begin()) || (rc = finish(destroy(i, &n)))) {      /* deleted while open, then the power went */
            if (!mounted) return rc;
            kprintf("filesystem: damaged leftovers of a deleted file were kept\n");
        }
    }
    return 0;
}
