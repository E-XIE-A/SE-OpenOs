/* Programs from the disk. The whole file is copied into kernel memory while the storage lock is
 * held, so nobody can change it halfway; everything after that, the checks in elf.c included,
 * looks only at the copy. A signature check belongs in app_image_read, on the finished copy. */
#include "app.h"
#include "file.h"
#include "fs.h"

static size_t pages_of(size_t size) { return (size + PAGE_MASK) / PAGE_SIZE; }

static int read_all(uint32_t ino, struct app_image *out) {
    int64_t size = fs_size(ino);
    if (size < 0) return (int)size;
    if (size < 64 || size > APP_PROGRAM_MAX) return E_BADELF;
    uint64_t pa = pmm_alloc_contig(pages_of((size_t)size));
    if (!pa) return E_NOMEM;
    *out = (struct app_image){ (uint8_t *)P2V(pa), (size_t)size };
    for (size_t at = 0; at < out->size;) {
        int64_t n = fs_read(ino, at, out->data + at, out->size - at);
        if (n <= 0) { app_image_free(out); return n ? (int)n : E_IO; }
        at += (size_t)n;
    }
    return 0;
}
int app_image_read(const char *path, struct app_image *out) {
    *out = (struct app_image){0};
    if (!storage_lock(false)) return E_AGAIN;
    uint32_t ino;
    int rc = fs_open(path, OPEN_READ, &ino);
    if (!rc) {
        rc = read_all(ino, out);
        fs_close(ino);
    }
    storage_unlock();
    return rc;
}
void app_image_free(struct app_image *image) {
    if (!image->data) return;
    for (size_t i = 0; i < pages_of(image->size); i++)
        if (pmm_free(V2P((uintptr_t)image->data) + i * PAGE_SIZE) != PMM_OK) panic("program copy freed twice");
    image->data = NULL;
}
const char *app_base_name(const char *path) {
    const char *name = path;
    for (; *path; path++) if (*path == '/' && path[1]) name = path + 1;
    return name;
}
