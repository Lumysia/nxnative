// Shader library images compressed file by file (dm/tools/shader_pack.py, which describes the format). nvn_mtl.m includes this after msl_image.h, and from there on it opens, searches and closes
// its images through this file. A pack is opened as the image it was made from: a sparse scratch file with the same size, index and offsets, already deleted from its folder, into which a file of the
// image is decompressed when it is first looked up. The loader maps and reads that file as it does any image, so the libraries Metal keeps are file pages the system can write out and drop,
// never memory the game is charged for. Any thread
#pragma once
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include "../../third_party/zstd/zstd.h"

typedef struct {
    uint64_t image_size;
    uint8_t image[32], base[32];   // SHA-256 of the image, and of the base's (zeros without one)
    uint32_t files, index_size, table_frame, dictionary, dictionary_frame, zero;
} shader_pack_head;
_Static_assert(sizeof(shader_pack_head) == 96, "shader pack header layout");

typedef struct {
    int fd;
    shader_pack_head head;
    uint8_t *index;                                // head.index_size bytes, then the columns; NULL once the image is open
    uint64_t *at, *frame;                          // each file's place in the image, and its frame's in the pack
    uint32_t *size, *stored, *reference;
    uint8_t *dictionary;                           // mapped from a scratch file of its own; NULL when the pack has none
} shader_pack_part;

typedef struct {
    romfs_img img;                                 // first: the rest of the host knows a pack by it
    shader_pack_part *pack, *base;                 // NULL for a plain image
    _Atomic uint8_t *filled;                       // per file: its bytes are in the scratch file
    int fd;                                        // the scratch file to write to: img.fd is for reading
} shader_pack;

#ifndef SHADER_PACK_LOG
#include "../../host/dm.h"
#define SHADER_PACK_LOG(...) dm_log("[dm] [nvn-mtl] " __VA_ARGS__)
#endif

// A file of size bytes, all holes. The caller unlinks path
static int shader_pack_scratch(uint64_t size, char path[PATH_MAX]) {
    const char *dir = getenv("TMPDIR"); path[0] = 0;
#ifdef __OBJC__
    @autoreleasepool { if (NSTemporaryDirectory().length) snprintf(path, PATH_MAX, "%s/dm-shaders.XXXXXX", NSTemporaryDirectory().fileSystemRepresentation); }
    if (!path[0])
#endif
    snprintf(path, PATH_MAX, "%s/dm-shaders.XXXXXX", dir && *dir ? dir : "/tmp");
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (ftruncate(fd, (off_t)size)) { int e = errno; unlink(path); close(fd); errno = e; return -1; }
    return fd;
}
// One thread at a time, as shader_pack.py unpacks: files share disk blocks, and macOS does not always keep the unwritten bytes of a block that several threads write to zero
static int shader_pack_write(int fd, const void *data, size_t size, uint64_t at) {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    for (size_t done = 0; done < size;) {
        pthread_mutex_lock(&one);
        ssize_t n = pwrite(fd, (const char *)data + done, size - done, (off_t)(at + done)); int e = errno;
        pthread_mutex_unlock(&one); errno = e;
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = ENOSPC; return 0; }
        done += (size_t)n;
    }
    return 1;
}
// Memory for the large buffers of opening a pack. Darwin's malloc keeps freed blocks of this size, charged to the game
static void *shader_pack_block(size_t size) {
    void *p = mmap(NULL, size ? size : 1, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
static void shader_pack_block_free(void *p, size_t size) { if (p) munmap(p, size ? size : 1); }
// One frame of the pack's file into out, which holds exactly size bytes
static int shader_pack_decode(int fd, uint64_t at, size_t stored, const void *prefix, size_t prefix_size, void *out, size_t size) {
    int large = stored >= 1 << 20; void *frame = large ? shader_pack_block(stored) : malloc(stored ? stored : 1); ZSTD_DCtx *z = ZSTD_createDCtx();
    int ok = frame && z && romfs_image_read(fd, frame, stored, (off_t)at);
    if (ok) {
        if (prefix_size) ZSTD_DCtx_refPrefix(z, prefix, prefix_size);
        ok = ZSTD_decompressDCtx(z, out, size, frame, stored) == size;
        if (!ok) errno = EINVAL;
    }
    ZSTD_freeDCtx(z);
    if (large) shader_pack_block_free(frame, stored); else free(frame);
    return ok;
}

static size_t shader_pack_table(const shader_pack_head *h) { return h->index_size + (size_t)h->files * 20; }
static void shader_pack_index_free(shader_pack_part *p) { shader_pack_block_free(p->index, shader_pack_table(&p->head)); p->index = NULL; }
static void shader_pack_part_free(shader_pack_part *p) {
    if (!p) return;
    int e = errno;
    if (p->dictionary) munmap(p->dictionary, p->head.dictionary);
    if (p->fd >= 0) close(p->fd);
    shader_pack_index_free(p); free(p->at); free(p->frame); free(p->size); free(p);
    errno = e;
}
// NULL with errno, or with *plain set when the file is no pack
static shader_pack_part *shader_pack_part_open(const char *path, int *plain) {
    struct { char magic[8]; shader_pack_head head; } h; struct stat st;
    shader_pack_part *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    if ((p->fd = open(path, O_RDONLY | O_CLOEXEC)) < 0 || fstat(p->fd, &st)) goto failed;
    if (st.st_size < (off_t)sizeof h || !romfs_image_read(p->fd, &h, sizeof h, 0) || memcmp(h.magic, "DMSHPAK1", 8)) { shader_pack_part_free(p); *plain = 1; return NULL; }
    p->head = h.head;
    uint64_t n = h.head.files, table = shader_pack_table(&h.head), at = sizeof h + (uint64_t)h.head.dictionary_frame, end = at + h.head.table_frame;
    if (h.head.image_size > INT64_MAX || h.head.index_size > h.head.image_size || h.head.image_size - h.head.index_size < 32 || end > (uint64_t)st.st_size) goto bad;
    if (!(p->index = shader_pack_block(table)) || !(p->at = malloc(n * 8 + 8)) || !(p->frame = malloc(n * 8 + 8)) || !(p->size = malloc(n * 12 + 12))) goto failed;
    if (!shader_pack_decode(p->fd, at, h.head.table_frame, NULL, 0, p->index, table)) goto failed;
    p->stored = p->size + n; p->reference = p->stored + n;
    memcpy(p->at, p->index + h.head.index_size, n * 8);
    memcpy(p->size, p->index + h.head.index_size + n * 8, n * 12);
    uint64_t index_at = h.head.image_size - h.head.index_size, last = 32;
    for (uint64_t k = 0; k < n; k++) {
        if (p->at[k] < last || p->at[k] > index_at || !p->size[k] || p->size[k] > index_at - p->at[k] || p->stored[k] > (uint64_t)st.st_size - end) goto bad;
        last = p->at[k] + p->size[k];
        p->frame[k] = end; end += p->stored[k];
    }
    if (end != (uint64_t)st.st_size) goto bad;
    if (h.head.dictionary) {
        char scratch[PATH_MAX]; int fd = shader_pack_scratch(h.head.dictionary, scratch);
        if (fd < 0) goto failed;
        unlink(scratch);
        void *d = mmap(NULL, h.head.dictionary, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (d == MAP_FAILED) { int e = errno; close(fd); errno = e; goto failed; }
        close(fd);
        p->dictionary = d;
        if (!shader_pack_decode(p->fd, sizeof h, h.head.dictionary_frame, NULL, 0, d, h.head.dictionary)) goto failed;
        mprotect(d, h.head.dictionary, PROT_READ);
    }
    return p;
bad:
    errno = EINVAL;
failed:
    shader_pack_part_free(p); return NULL;
}
static int shader_pack_based(const shader_pack_part *p) {
    static const uint8_t none[32];
    return memcmp(p->head.base, none, 32) != 0;
}
// The base lies beside the pack: b-<chain>.base of b-<chain>.img. A base has no base
static shader_pack_part *shader_pack_base_open(const char *path, const shader_pack_part *p) {
    char beside[PATH_MAX]; size_t n = strlen(path);
    if (n < 4 || strcmp(path + n - 4, ".img") || (size_t)snprintf(beside, sizeof beside, "%.*s.base", (int)(n - 4), path) >= sizeof beside) { errno = EINVAL; return NULL; }
    int plain = 0; shader_pack_part *b = shader_pack_part_open(beside, &plain);
    if (!b) { if (plain) errno = EINVAL; return NULL; }
    int good = !memcmp(b->head.image, p->head.base, 32) && !shader_pack_based(b);
    for (uint32_t k = 0; good && k < p->head.files; k++) {
        uint32_t r = p->reference[k];
        good = r ? r <= b->head.files && (p->stored[k] || p->size[k] == b->size[r - 1]) : p->stored[k] != 0;
    }
    if (good) { shader_pack_index_free(b); return b; }
    shader_pack_part_free(b); errno = EINVAL; return NULL;
}
static int shader_pack_plain(const shader_pack_part *p) {   // every frame of a pack without a base stands on its own dictionary
    for (uint32_t k = 0; k < p->head.files; k++) if (p->reference[k] || !p->stored[k]) return 0;
    return 1;
}

static void shader_pack_close(romfs_img *m) {
    shader_pack *p = (shader_pack *)m;
    if (!p) return;
    if (p->pack) close(p->fd);
    shader_pack_part_free(p->pack); shader_pack_part_free(p->base); free(p->filled);
    romfs_image_close(m);
}
static romfs_img *shader_pack_open(const char *path) {
    shader_pack *p = calloc(1, sizeof *p); romfs_img *m = NULL; int fd, plain = 0; char scratch[PATH_MAX];
    if (!p) return NULL;
    p->pack = shader_pack_part_open(path, &plain);
    if (p->pack) {
        const shader_pack_head *h = &p->pack->head;
        struct { char magic[8]; uint64_t index_at, index_size, entries; } head = { "", h->image_size - h->index_size, h->index_size, 0 };
        memcpy(head.magic, "DMROMFS1", 8);
        if (h->index_size >= sizeof(img_ent)) head.entries = ((const img_ent *)(const void *)p->pack->index)->b + 1;
        int good = 1;
        if (shader_pack_based(p->pack)) good = (p->base = shader_pack_base_open(path, p->pack)) != NULL;
        else if (!shader_pack_plain(p->pack)) { good = 0; errno = EINVAL; }
        if (good && (p->filled = calloc(h->files + 1, 1)) && (fd = shader_pack_scratch(h->image_size, scratch)) >= 0) {
            if (shader_pack_write(fd, &head, sizeof head, 0) && shader_pack_write(fd, p->pack->index, h->index_size, head.index_at)) m = romfs_image_open(scratch);
            int e = errno; unlink(scratch); if (m) p->fd = fd; else close(fd); errno = e;
        }
        if (!m) SHADER_PACK_LOG("[RED] shader library pack %s cannot be used (errno %d, %s)", path, errno, strerror(errno));
    } else if (plain) m = romfs_image_open(path);
    if (!m) { int e = errno; shader_pack_part_free(p->pack); shader_pack_part_free(p->base); free(p->filled); free(p); errno = e; return NULL; }
    if (p->pack) shader_pack_index_free(p->pack);
    p->img = *m; free(m);
    return &p->img;
}

// File r of the base, decompressed: malloc'd
static void *shader_pack_base_file(const shader_pack_part *b, uint32_t r) {
    void *out = malloc(b->size[r]);
    if (out && !shader_pack_decode(b->fd, b->frame[r], b->stored[r], b->dictionary, b->head.dictionary, out, b->size[r])) { free(out); return NULL; }
    return out;
}
static int shader_pack_fill(const shader_pack *p, uint32_t k) {
    const shader_pack_part *a = p->pack, *b = p->base; uint32_t r = a->reference[k], size = a->size[k]; int ok = 0;
    if (r && !b) { errno = EINVAL; return 0; }
    void *old = r ? shader_pack_base_file(b, r - 1) : NULL, *out = NULL;
    if (r && !old) return 0;
    if (r && !a->stored[k]) return ok = shader_pack_write(p->fd, old, size, a->at[k]), free(old), ok;
    const shader_pack_part *d = a->dictionary || !b ? a : b;
    if ((out = malloc(size)))
        ok = shader_pack_decode(a->fd, a->frame[k], a->stored[k], r ? old : d->dictionary, r ? b->size[r - 1] : d->head.dictionary, out, size)
             && shader_pack_write(p->fd, out, size, a->at[k]);
    free(old); free(out);
    return ok;
}
// Two threads may decompress the same file at once: they write the same bytes
static const img_ent *shader_pack_find(const romfs_img *m, const char *name) {
    const img_ent *x = msl_image_find(m, name); const shader_pack *p = (const shader_pack *)(const void *)m;
    if (!x || !p->pack || !x->b) return x;
    uint32_t lo = 0, hi = p->pack->head.files;
    while (lo < hi) { uint32_t mid = lo + (hi - lo) / 2; if (p->pack->at[mid] < x->a) lo = mid + 1; else hi = mid; }
    int ok = lo < p->pack->head.files && p->pack->at[lo] == x->a && p->pack->size[lo] == x->b;
    if (!ok) errno = EINVAL;
    if (ok && atomic_load_explicit(&p->filled[lo], memory_order_acquire)) return x;
    if (!ok || !shader_pack_fill(p, lo)) { SHADER_PACK_LOG("[RED] shader library pack: %s cannot be read (errno %d, %s)", name, errno, strerror(errno)); return NULL; }
    atomic_store_explicit(&p->filled[lo], 1, memory_order_release);
    return x;
}

#define romfs_image_open shader_pack_open
#define romfs_image_close shader_pack_close
#define msl_image_find shader_pack_find
