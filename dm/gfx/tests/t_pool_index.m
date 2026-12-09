// Incremental compact memory-pool index (g_pidx), lock-free pc_get fast paths for mtl_addr_known / mtl_pool_span_flags,
// and 4-slot MRU pool-span caches in mtl_ubq / mtl_b2tq. Pass --bench for M-series timing numbers.
#include "../nvn/nvn_mtl.m"
void *front_metal_layer(void) { return NULL; }
module_t *module_of(const void *p) { (void)p; return NULL; }
module_t *g_mod; int g_nmod;
void svc_thread_dump(void) {}
uint64_t now_ns(void) { return bp_now(); }

static int checks, failed;
#define CHECK(label, c) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL: %s (line %d)\n", label, __LINE__); } } while (0)

static int verify_pidx_invariants(void) {
    pthread_mutex_lock(&g_mu);
    pidx_sort();
    int ok = g_pidx_ok && g_npool >= 0;
    uint8_t *seen = g_npool ? calloc((size_t)g_npool, 1) : NULL;
    uintptr_t m = 0;
    for (int k = 0; k < g_npool && ok; k++) {
        int idx = g_pidx[k].idx;
        if (idx < 0 || idx >= g_npool || seen[idx]) { ok = 0; break; }
        seen[idx] = 1;
        if (g_pidx[k].lo != g_pools[idx].lo || g_pidx[k].hi != g_pools[idx].hi) { ok = 0; break; }
        if (k > 0 && g_pidx[k - 1].lo > g_pidx[k].lo) { ok = 0; break; }
        if (g_pidx[k].hi > m) m = g_pidx[k].hi;
        if (g_pidx[k].max_hi != m) { ok = 0; break; }
    }
    free(seen);
    pthread_mutex_unlock(&g_mu);
    return ok;
}

int main(int argc, char **argv) { @autoreleasepool {
    int bench = argc > 1 && !strcmp(argv[1], "--bench");
    mtl_init();

    // 1. Overlapping and identical-lo pools: verify max_hi backward walk and incremental remove/swap.
    const size_t ov_sz = 256u << 10;
    uint8_t *ov = mmap(NULL, ov_sz, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (ov == MAP_FAILED) abort();
    uintptr_t ob = (uintptr_t)ov;
    mtl_pool_add_flags(ov, ov_sz, NVN_MEMORY_POOL_FLAGS_CPU_CACHED);
    mtl_pool_add_flags(ov, 64u << 10, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED);
    mtl_pool_add_flags(ov + (64u << 10), 64u << 10, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED);
    mtl_pool_add_flags(ov + (128u << 10), 64u << 10, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED);
    CHECK("pidx invariants after overlapping adds", verify_pidx_invariants());
    CHECK("tail inside outer overlapping pool is found", mtl_addr_known(ob + (200u << 10), 4096));
    CHECK("range spanning inner boundary is found via outer pool", mtl_addr_known(ob + (120u << 10), 16u << 10));
    CHECK("range past outer pool misses", !mtl_addr_known(ob + ov_sz - 16, 32));
    CHECK("address before outer pool misses", !mtl_addr_known(ob - 4096, 16));
    CHECK("overflowing length misses", !mtl_addr_known(ob + 4096, UINT64_MAX - 1024));

    // Remove the outer pool (same lo as the first 64K pool) and verify max_hi shrinks properly.
    // Note: pool_take_out matches key == mem, so use mtl_pool_del twice to remove both pools at ov.
    mtl_pool_del(ov);
    CHECK("pidx invariants after deleting first identical-lo pool", verify_pidx_invariants());
    mtl_pool_del(ov);
    CHECK("pidx invariants after deleting second identical-lo pool", verify_pidx_invariants());
    CHECK("tail past remaining inner pools now misses", !mtl_addr_known(ob + (200u << 10), 4096));
    CHECK("remaining inner pools still hit", mtl_addr_known(ob + (64u << 10) + 128, 256) && mtl_addr_known(ob + (128u << 10) + 128, 256));
    mtl_pool_del(ov + (64u << 10));
    mtl_pool_del(ov + (128u << 10));
    CHECK("pidx invariants after clearing overlap pools", verify_pidx_invariants());
    munmap(ov, ov_sz);

    // 2. Lock-free pc_get fast path for mtl_addr_known and mtl_pool_span_flags (ordinary + big pool).
    const size_t ord_sz = 1u << 20;
    uint8_t *ord = mmap(NULL, ord_sz, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (ord == MAP_FAILED) abort();
    uintptr_t ord_b = (uintptr_t)ord;
    uint32_t ord_flags = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    mtl_pool_add_flags(ord, ord_sz, ord_flags);
    int res0 = g_pool_res_n;
    uint64_t slo = 0, shi = 0; uint32_t sfl = 0;
    CHECK("non-resident pool span works without wiring", mtl_pool_span_flags(ord_b + 4096, &slo, &shi, &sfl) && slo == ord_b && shi == ord_b + ord_sz && sfl == ord_flags && g_pool_res_n == res0);
    void *mb = NULL; uint64_t mo = 0;
    CHECK("mtl_addr populates pc_get cache", mtl_addr(ord_b + 4096, 256, &mb, &mo) && mo == 4096);
    CHECK("mtl_addr_known hits lock-free pc_get", mtl_addr_known(ord_b + 4096, 256));
    slo = shi = 0; sfl = 0;
    CHECK("mtl_pool_span_flags hits lock-free pc_get with exact flags", mtl_pool_span_flags(ord_b + 8192, &slo, &shi, &sfl) && slo == ord_b && shi == ord_b + ord_sz && sfl == ord_flags);

    const size_t big_sz = (size_t)BIG_MIN + (32u << 20);
    uint8_t *big = mmap(NULL, big_sz, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (big == MAP_FAILED) abort();
    uintptr_t big_b = (uintptr_t)big;
    mtl_pool_add_flags(big, big_sz, ord_flags);
    CHECK("mtl_addr makes chunk in big pool and caches in pc_get", mtl_addr(big_b + (64u << 20), 4096, &mb, &mo));
    slo = shi = 0; sfl = 0;
    CHECK("mtl_pool_span_flags on cached big chunk returns full big span", mtl_pool_span_flags(big_b + (64u << 20), &slo, &shi, &sfl) && slo == big_b && shi == big_b + big_sz && sfl == ord_flags);

    // 3. mtl_ubq_take 4-slot pool-span MRU cache across 4 distinct pools (including big pool).
    uint8_t *up[3];
    for (int i = 0; i < 3; i++) {
        up[i] = mmap(NULL, 64u << 10, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (up[i] == MAP_FAILED) abort();
        memset(up[i], 0x21 + i, 64u << 10);
        mtl_pool_add_flags(up[i], 64u << 10, ord_flags);
    }
    memset(big + (64u << 20), 0x5a, 4096);
    mtl_ubq *ubq = mtl_ubq_begin();
    CHECK("ubq created", ubq != NULL);
    for (int rep = 0; rep < 8; rep++) {
        for (int i = 0; i < 3; i++) mtl_ubq_take(ubq, (uint64_t)(uintptr_t)up[i] + (uint64_t)rep * 256u, 256);
        mtl_ubq_take(ubq, big_b + (64u << 20) + (uint64_t)rep * 256u, 256);
    }
    CHECK("ubq captured all 32 alternating UBOs across 4 pools", ubq->n == 32 && ubq->pc_n == 4);
    mtl_ubq_seal(ubq);
    mtl_ubq_release(ubq, 0);

    // 4. Bulk pools + churn stress (sparse runs via mtl_pool_replace, keeping g_pidx_ok == 1).
    const int N_TEST = 512;
    const size_t stride = 64u << 10;
    uint8_t *arena = mmap(NULL, (size_t)(N_TEST + 64) * stride, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (arena == MAP_FAILED) abort();
    for (int i = 0; i < N_TEST; i++) {
        const void *a = arena + (size_t)i * stride;
        uint64_t sz = 16u << 10;
        mtl_pool_replace(NULL, 0, &a, &sz, 1);
    }
    CHECK("pidx invariants after 512 sparse adds", verify_pidx_invariants());
    for (int r = 0; r < 128; r++) {
        int idx = (r * 37) % N_TEST;
        const void *del_a = arena + (size_t)idx * stride;
        const void *add_a = arena + (size_t)(N_TEST + (r & 31)) * stride;
        uint64_t sz = 16u << 10;
        mtl_pool_replace(&del_a, 1, &add_a, &sz, 1);
        CHECK("replaced pool hits", mtl_addr_known((uint64_t)(uintptr_t)add_a + 128, 256));
        CHECK("deleted pool misses", !mtl_addr_known((uint64_t)(uintptr_t)del_a + 128, 256));
        mtl_pool_replace(&add_a, 1, &del_a, &sz, 1);
    }
    CHECK("pidx invariants after 128 replace cycles", verify_pidx_invariants());
    for (int i = 0; i < N_TEST; i++) {
        const void *a = arena + (size_t)i * stride;
        mtl_pool_replace(&a, 1, NULL, NULL, 0);
    }
    munmap(arena, (size_t)(N_TEST + 64) * stride);

    if (bench) {
        const int NB = 4096;
        const size_t bstride = 64u << 10;
        uint8_t *ba = mmap(NULL, (size_t)(NB + 16) * bstride, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (ba == MAP_FAILED) abort();
        for (int i = 0; i < NB; i++) {
            const void *a = ba + (size_t)i * bstride;
            uint64_t sz = 16u << 10;
            mtl_pool_replace(NULL, 0, &a, &sz, 1);
        }
        // Warm index once.
        (void)mtl_addr_known((uint64_t)(uintptr_t)ba + 128, 64);

        // Bench A: pool_held misses (gap between pools) at 4096 pools.
        const int NMISS = 200000;
        uint64_t sink = 0;
        pthread_mutex_lock(&g_mu);
        uint64_t t0 = now_ns();
        for (int i = 0; i < NMISS; i++) {
            uint64_t a = (uint64_t)(uintptr_t)(ba + (size_t)((i * 977) & (NB - 1)) * bstride) + (32u << 10);
            sink += (uint64_t)(pool_held(a, 64) + 1);
        }
        uint64_t t1 = now_ns();
        pthread_mutex_unlock(&g_mu);
        printf("BENCH pool_held_miss_4096: %.2f ns/op (sink=%llu)\n", (double)(t1 - t0) / NMISS, (unsigned long long)sink);

        // Bench B: pool_held cold hits across 4096 pools (defeating g_plast).
        const int NHIT = 200000;
        pthread_mutex_lock(&g_mu);
        t0 = now_ns();
        for (int i = 0; i < NHIT; i++) {
            uint64_t a = (uint64_t)(uintptr_t)(ba + (size_t)((i * 977) & (NB - 1)) * bstride) + 128;
            sink += (uint64_t)(pool_held(a, 64) + 1);
        }
        t1 = now_ns();
        pthread_mutex_unlock(&g_mu);
        printf("BENCH pool_held_hit_4096: %.2f ns/op (sink=%llu)\n", (double)(t1 - t0) / NHIT, (unsigned long long)sink);

        // Bench C: pool churn (remove 1 + add 1 + pool_held lookup) at 4096 pools.
        const int NCHURN = 4000;
        t0 = now_ns();
        for (int i = 0; i < NCHURN; i++) {
            int slot = (i * 257) & (NB - 1);
            const void *old_a = ba + (size_t)slot * bstride;
            const void *new_a = ba + (size_t)(NB + (i & 7)) * bstride;
            uint64_t sz = 16u << 10;
            mtl_pool_replace(&old_a, 1, &new_a, &sz, 1);
            sink += (uint64_t)mtl_addr_known((uint64_t)(uintptr_t)new_a + 128, 64);
            mtl_pool_replace(&new_a, 1, &old_a, &sz, 1);
        }
        t1 = now_ns();
        printf("BENCH pool_churn_replace_4096: %.2f ns/op (sink=%llu)\n", (double)(t1 - t0) / (NCHURN * 2), (unsigned long long)sink);

        // Bench D: mtl_addr_known + mtl_pool_span on resident pool (pc_get fast path).
        const int NKNOWN = 500000;
        t0 = now_ns();
        for (int i = 0; i < NKNOWN; i++) {
            uint64_t a = ord_b + ((uint64_t)(i & 127) << 12) + 64;
            uint64_t lo, hi;
            sink += (uint64_t)mtl_addr_known(a, 256);
            sink += (uint64_t)mtl_pool_span(a, &lo, &hi);
        }
        t1 = now_ns();
        printf("BENCH addr_known_plus_span_hot: %.2f ns/pair (sink=%llu)\n", (double)(t1 - t0) / NKNOWN, (unsigned long long)sink);

        // Bench E: mtl_ubq_take alternating across 4 pools (4-slot MRU cache) with unique UBO offsets.
        const int NUBQ = 1000;
        t0 = now_ns();
        for (int r = 0; r < NUBQ; r++) {
            mtl_ubq *q = mtl_ubq_begin();
            for (int k = 0; k < 64; k++) {
                uint64_t off = (uint64_t)k * 256u;
                mtl_ubq_take(q, (uint64_t)(uintptr_t)up[0] + off, 256);
                mtl_ubq_take(q, (uint64_t)(uintptr_t)up[1] + off, 256);
                mtl_ubq_take(q, (uint64_t)(uintptr_t)up[2] + off, 256);
                mtl_ubq_take(q, big_b + (64u << 20) + off, 256);
            }
            sink += q->n;
            mtl_ubq_seal(q);
            mtl_ubq_release(q, 0);
        }
        t1 = now_ns();
        printf("BENCH ubq_take_4pool_alt: %.2f ns/take (sink=%llu)\n", (double)(t1 - t0) / (NUBQ * 256), (unsigned long long)sink);

        for (int i = 0; i < NB; i++) {
            const void *a = ba + (size_t)i * bstride;
            mtl_pool_replace(&a, 1, NULL, NULL, 0);
        }
        munmap(ba, (size_t)(NB + 16) * bstride);
    }

    for (int i = 0; i < 3; i++) { mtl_pool_del(up[i]); munmap(up[i], 64u << 10); }
    mtl_pool_del(big); munmap(big, big_sz);
    mtl_pool_del(ord); munmap(ord, ord_sz);
    printf("t_pool_index: %d checks, %d failed\n", checks, failed);
    return failed != 0;
} }
