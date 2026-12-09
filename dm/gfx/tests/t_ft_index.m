// O(1) serial/pool/spatial index and lock-free poll fast path for g_ft (hle_nvn.c).
// Build with a tex_dirty_upload=on profile (e.g. GAME=0100F2C0115B6000).
#define nvn_game_fps nvn_game_fps_mtl_default
#include "../nvn/nvn_mtl.m"
#undef nvn_game_fps
#define g_ft g_ft_hle
#include "../nvn/hle_nvn.c"
#undef g_ft
uint64_t g_t0_ns;
void *front_metal_layer(void) { return NULL; }
module_t *module_of(const void *p) { (void)p; return NULL; }
module_t *g_mod; int g_nmod;
void svc_thread_dump(void) {}
uint64_t now_ns(void) { return bp_now(); }

static int checks, failed;
#define CHECK(label, c) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL: %s (line %d)\n", label, __LINE__); } } while (0)

static int verify_ft_invariants(void) {
    pthread_mutex_lock(&g_ft_mu);
    int ok = (atomic_load(&g_nft_live) == g_nft) && (g_ft_smap.n == g_nft);
    size_t lv_sum[FT_LV] = {0}, wide = 0, pool_total = 0;
    for (size_t i = 0; i < g_nft && ok; i++) {
        const flush_tex *f = &g_ft_hle[i];
        void *v = nvn_hm_get(&g_ft_smap, &f->t.serial);
        if ((size_t)(uintptr_t)v != i + 1) { ok = 0; break; }
        uintptr_t pk = (uintptr_t)f->t.pool;
        ft_pool *fp = nvn_hm_get(&g_ft_pmap, &pk);
        if (!fp || f->pslot >= fp->n || fp->idx[f->pslot] != (uint32_t)i) { ok = 0; break; }
        if (f->glv == FT_LV) { wide++; if (f->ngran != 0) ok = 0; }
        else if (f->glv < FT_LV) {
            lv_sum[f->glv]++;
            if (f->ngran == 0 || f->ngran > FT_GSPAN) { ok = 0; break; }
            for (uint8_t k = 0; k < f->ngran; k++) {
                int32_t nid = (int32_t)((i << 2) | k);
                int32_t p = f->gprev[k], nx = f->gnext[k];
                if (p < 0) { if (!g_ft_head || g_ft_head[f->gbkt[k]] != nid) { ok = 0; break; } }
                else if (g_ft_hle[p >> 2].gnext[p & 3] != nid) { ok = 0; break; }
                if (nx >= 0 && g_ft_hle[nx >> 2].gprev[nx & 3] != nid) { ok = 0; break; }
            }
        } else ok = 0;
    }
    if (ok) {
        if (wide != g_ft_nwide) ok = 0;
        for (unsigned lv = 0; lv < FT_LV; lv++) {
            if (lv_sum[lv] != g_ft_lv_cnt[lv]) ok = 0;
            if ((lv_sum[lv] != 0) != ((g_ft_lv_mask >> lv & 1u) != 0)) ok = 0;
        }
        for (uint32_t s = 0; s < g_ft_pmap.cap; s++) {
            ft_pool *fp = g_ft_pmap.vals ? g_ft_pmap.vals[s] : NULL;
            if (fp) pool_total += fp->n;
        }
        if (pool_total != g_nft) ok = 0;
    }
    pthread_mutex_unlock(&g_ft_mu);
    return ok;
}

int main(void) { @autoreleasepool {
    mtl_init();
    CHECK("profile enables tex_flush_upload and tex_dirty_upload", DM_GAME_TEX_FLUSH_UPLOAD && DM_GAME_TEX_DIRTY_UPLOAD);

    // 1. Multi-pool, multi-size registration (4 KB, 64 KB, 1 MB, 16 MB) + targeted flushes + pool drop + poll.
    const size_t pool_sz = 64u << 20;
    uint8_t *m0 = mmap(NULL, pool_sz, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    uint8_t *m1 = mmap(NULL, 4u << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    uint8_t *m2 = mmap(NULL, 1u << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (m0 == MAP_FAILED || m1 == MAP_FAILED || m2 == MAP_FAILED) abort();

    pool_t p0 = {0}, p1 = {0}, p2 = {0};
    pool_builder_t pb0 = {.mem = m0, .size = pool_sz, .flags = NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED};
    pool_builder_t pb1 = {.mem = m1, .size = 4u << 20, .flags = NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED};
    pool_builder_t pb2 = {.mem = m2, .size = 1u << 20, .flags = NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED};
    CHECK("pools initialize", h_nvnMemoryPoolInitialize((NVNmemoryPool *)&p0, (const NVNmemoryPoolBuilder *)&pb0)
        && h_nvnMemoryPoolInitialize((NVNmemoryPool *)&p1, (const NVNmemoryPoolBuilder *)&pb1)
        && h_nvnMemoryPoolInitialize((NVNmemoryPool *)&p2, (const NVNmemoryPoolBuilder *)&pb2));

    // Create textures spanning all spatial levels (lv 0..3) in p0.
    enum { NSMALL = 256, NMED = 64, NBIG = 4 };
    NVNtexture t_small[NSMALL], t_med[NMED], t_big[NBIG], t_huge, t_p1[32];
    memset(t_small, 0, sizeof t_small); memset(t_med, 0, sizeof t_med);
    memset(t_big, 0, sizeof t_big); memset(&t_huge, 0, sizeof t_huge); memset(t_p1, 0, sizeof t_p1);
    NVNtextureBuilder tb;
    size_t off = 0;

    // 32x32 RGBA8 (4 KB -> lv 0)
    for (int i = 0; i < NSMALL; i++) {
        h_nvnTextureBuilderSetDefaults(&tb);
        h_nvnTextureBuilderSetWidth(&tb, 32); h_nvnTextureBuilderSetHeight(&tb, 32);
        h_nvnTextureBuilderSetFormat(&tb, NVN_FORMAT_RGBA8);
        h_nvnTextureBuilderSetStorage(&tb, (NVNmemoryPool *)&p0, (ptrdiff_t)off);
        CHECK("small tex init", h_nvnTextureInitialize(&t_small[i], &tb));
        off += 8192;
    }
    // 128x128 RGBA8 (64 KB -> lv 1)
    off = (off + 65535) & ~(size_t)65535;
    for (int i = 0; i < NMED; i++) {
        h_nvnTextureBuilderSetDefaults(&tb);
        h_nvnTextureBuilderSetWidth(&tb, 128); h_nvnTextureBuilderSetHeight(&tb, 128);
        h_nvnTextureBuilderSetFormat(&tb, NVN_FORMAT_RGBA8);
        h_nvnTextureBuilderSetStorage(&tb, (NVNmemoryPool *)&p0, (ptrdiff_t)off);
        CHECK("med tex init", h_nvnTextureInitialize(&t_med[i], &tb));
        off += 128u << 10;
    }
    // 512x512 RGBA8 (1 MB -> lv 2)
    off = (off + (1u << 20) - 1) & ~((size_t)(1u << 20) - 1);
    for (int i = 0; i < NBIG; i++) {
        h_nvnTextureBuilderSetDefaults(&tb);
        h_nvnTextureBuilderSetWidth(&tb, 512); h_nvnTextureBuilderSetHeight(&tb, 512);
        h_nvnTextureBuilderSetFormat(&tb, NVN_FORMAT_RGBA8);
        h_nvnTextureBuilderSetStorage(&tb, (NVNmemoryPool *)&p0, (ptrdiff_t)off);
        CHECK("big tex init", h_nvnTextureInitialize(&t_big[i], &tb));
        off += 2u << 20;
    }
    // 2048x2048 RGBA8 (16 MB -> lv 3)
    off = (off + (16u << 20) - 1) & ~((size_t)(16u << 20) - 1);
    h_nvnTextureBuilderSetDefaults(&tb);
    h_nvnTextureBuilderSetWidth(&tb, 2048); h_nvnTextureBuilderSetHeight(&tb, 2048);
    h_nvnTextureBuilderSetFormat(&tb, NVN_FORMAT_RGBA8);
    h_nvnTextureBuilderSetStorage(&tb, (NVNmemoryPool *)&p0, (ptrdiff_t)off);
    CHECK("huge tex init", h_nvnTextureInitialize(&t_huge, &tb));

    for (int i = 0; i < 32; i++) {
        h_nvnTextureBuilderSetDefaults(&tb);
        h_nvnTextureBuilderSetWidth(&tb, 64); h_nvnTextureBuilderSetHeight(&tb, 64);
        h_nvnTextureBuilderSetFormat(&tb, NVN_FORMAT_RGBA8);
        h_nvnTextureBuilderSetStorage(&tb, (NVNmemoryPool *)&p1, (ptrdiff_t)(i * 65536));
        CHECK("p1 tex init", h_nvnTextureInitialize(&t_p1[i], &tb));
    }

    CHECK("all levels active and invariants hold", verify_ft_invariants() && (g_ft_lv_mask & 0xf) == 0xf);

    // 2. Targeted flushes across every level hit ONLY the overlapping texture.
    tex_t *ts17 = (tex_t *)&t_small[17], *tm9 = (tex_t *)&t_med[9], *tb2 = (tex_t *)&t_big[2], *th = (tex_t *)&t_huge;
    h_nvnMemoryPoolFlushMappedRange((NVNmemoryPool *)&p0, ts17->mem - m0 + 64, 128);
    CHECK("small flush marks exact texture and untracks it", tex_cpu_written(ts17) && !nvn_ft_tracked(ts17->serial) && nvn_ft_tracked(((tex_t *)&t_small[16])->serial) && nvn_ft_tracked(((tex_t *)&t_small[18])->serial));
    h_nvnMemoryPoolFlushMappedRange((NVNmemoryPool *)&p0, tm9->mem - m0 + 4096, 4096);
    CHECK("med flush marks exact texture", tex_cpu_written(tm9) && !nvn_ft_tracked(tm9->serial) && nvn_ft_tracked(((tex_t *)&t_med[8])->serial));
    h_nvnMemoryPoolFlushMappedRange((NVNmemoryPool *)&p0, tb2->mem - m0 + (512u << 10), 4096);
    CHECK("big flush marks exact texture", tex_cpu_written(tb2) && !nvn_ft_tracked(tb2->serial) && nvn_ft_tracked(((tex_t *)&t_big[1])->serial));
    h_nvnMemoryPoolFlushMappedRange((NVNmemoryPool *)&p0, th->mem - m0 + (8u << 20), 4096);
    CHECK("huge flush marks exact texture", tex_cpu_written(th) && !nvn_ft_tracked(th->serial));
    CHECK("invariants after targeted flushes", verify_ft_invariants());

    // 3. O(1) ft_del churn across half of t_small.
    for (int i = 0; i < NSMALL; i += 2) h_nvnTextureFinalize(&t_small[i]);
    CHECK("finalized textures untracked and invariants hold", verify_ft_invariants() && !nvn_ft_tracked(((tex_t *)&t_small[0])->serial) && nvn_ft_tracked(((tex_t *)&t_small[1])->serial));

    // 4. nvn_ft_poll lock-free clean fast path + dirty detection after write.
    nvn_ft_poll();
    nvn_ft_poll();
    tex_t *ts3 = (tex_t *)&t_small[3];
    CHECK("clean poll leaves untouched texture tracked", nvn_ft_tracked(ts3->serial) && !tex_cpu_written(ts3));
    dm_guest_write_prepare(ts3->mem, ts3->L.size);
    memset(ts3->mem, 0x77, ts3->L.size);
    nvn_ft_poll();
    CHECK("dirty write wakes poll and uploads texture", tex_cpu_written(ts3) && !nvn_ft_tracked(ts3->serial));
    CHECK("invariants after poll", verify_ft_invariants());

    // 5. ft_drop_pool on empty pool p2 and populated pool p1.
    h_nvnMemoryPoolFinalize((NVNmemoryPool *)&p2);
    CHECK("dropping empty pool preserves p0/p1 invariants", verify_ft_invariants() && nvn_ft_tracked(((tex_t *)&t_p1[0])->serial));
    h_nvnMemoryPoolFinalize((NVNmemoryPool *)&p1);
    CHECK("dropping p1 removes all p1 textures and preserves p0", verify_ft_invariants() && !nvn_ft_tracked(((tex_t *)&t_p1[0])->serial) && !nvn_ft_tracked(((tex_t *)&t_p1[31])->serial) && nvn_ft_tracked(((tex_t *)&t_med[0])->serial));

    // 6. Clean up p0 and verify empty invariants.
    h_nvnMemoryPoolFinalize((NVNmemoryPool *)&p0);
    CHECK("dropping p0 empties g_ft completely", verify_ft_invariants() && g_nft == 0 && g_ft_lv_mask == 0);

    defer_drain();
    munmap(m0, pool_sz); munmap(m1, 4u << 20); munmap(m2, 1u << 20);
    printf("t_ft_index: %d checks, %d failed\n", checks, failed);
    return failed != 0;
} }
