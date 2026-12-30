// The graphics layer at the session's end (nvn_mtl.m includes it where its own statics are in scope)
// The session's end (hle_dormant.c). DM_END_STOP, the guest threads paused and the GPU drained: the memory pressure source is cancelled, and the display link's thread leaves its run loop
// (CFRunLoopRun is a wait inside CoreFoundation, which the end's sweep cannot suspend a thread in; the way is link_sync's own, to mode 0). The present, encode and copy threads wait in this file's
// own conditions and need nothing; compiles and archive writes under way are waited for by the sweep, and none begins (the guards on their blocks)
static void gfx_end(void) {
    dm_gfx_share(0, 0, NULL, NULL);   // the pixel buffers of a shared picture; an app's own dm_game_share comes too late once the image is dormant
    if (g_mp_src) dispatch_source_cancel(g_mp_src);
    pthread_mutex_lock(&g_pq_mu);
    CAMetalDisplayLink *link = g_link; CFRunLoopRef rl = g_link_rl; g_link = nil;
    int started = g_link_started;
    pthread_mutex_unlock(&g_pq_mu);
    for (int i = 0; started && !(link && rl) && i < 200; i++) {   // the thread is still starting: it publishes its run loop under g_pq_mu
        usleep(5000);
        pthread_mutex_lock(&g_pq_mu); link = g_link; rl = g_link_rl; g_link = nil; started = g_link_started; pthread_mutex_unlock(&g_pq_mu);
    }
    if (!link || !rl) return;
    CFRunLoopPerformBlock(rl, kCFRunLoopDefaultMode, ^{ [link invalidate]; pthread_mutex_lock(&g_pq_mu); g_link_owns_layer = 0; pthread_cond_broadcast(&g_pq_cv); pthread_mutex_unlock(&g_pq_mu); CFRunLoopStop(rl); });
    CFRunLoopWakeUp(rl);
    for (int i = 0; i < 400 && __atomic_load_n(&g_link_started, __ATOMIC_ACQUIRE); i++) usleep(2500);   // at most a second; the thread then ends its function
}
// DM_END_RELEASE, the threads of the image suspended and the GPU drained: what holds the guest's memory goes. The Metal buffers over it (g_pools, the chunks of the big pools, g_keep) are
// no-copy: Metal keeps the pages mapped for as long as one lives, past the munmap that gives the memory back. They go with every texture that is a view of one (tex_buffer, tex_linear:
// its serial's entry, a package's parts and the sharing table's, its cached views), with the deferred releases that name them and with the residency sets, which hold every resource of the run and are named on
// command buffers only, which nothing makes again. The caches, textures and pipelines that do not stand on guest memory stay: releasing them is a step of its own
static int mu_free(pthread_mutex_t *m) { if (pthread_mutex_trylock(m)) return 0; pthread_mutex_unlock(m); return 1; }
static int unfair_free(os_unfair_lock *l) { if (!os_unfair_lock_trylock(l)) return 0; os_unfair_lock_unlock(l); return 1; }
static int g_end_locks_free;   // gfx_release found none of the graphics locks held: the release steps after it may take them
static void gfx_release(void) { @autoreleasepool {
    // A thread suspended in a syscall may hold one of these for good: leave everything as it is then (the pages stay mapped) rather than wait for a lock that is never given back.
    if (!unfair_free(&g_mu) || !unfair_free(&g_smu) || !unfair_free(&g_res_mu) || !mu_free(&g_deferred_mu) || !unfair_free(&g_rmu) || !unfair_free(&g_big_retire_lk) || !unfair_free(&g_gsb_tmp_mu)) { MLOG("the end: a graphics lock is held by a suspended thread; the Metal buffers over guest memory stay"); return; }
    g_end_locks_free = 1;
    NSMutableArray<id<MTLBuffer>> *bufs = [NSMutableArray array];
    os_unfair_lock_lock(&g_mu);
    for (int i = 0; i < g_npool; i++) if (g_pools[i].buf) [bufs addObject:g_pools[i].buf];
    for (id<MTLBuffer> b in g_keep) [bufs addObject:b];
    os_unfair_lock_unlock(&g_mu);
    os_unfair_lock_lock(&g_big_retire_lk); for (id<MTLBuffer> b in g_big_retire) [bufs addObject:b]; os_unfair_lock_unlock(&g_big_retire_lk);
    big_drop_chunk_textures(bufs, 0);   // the textures, views and sharing-table entries standing on them (the routine that a promoted pool uses for its old chunks)
    pthread_mutex_lock(&g_deferred_mu); [g_deferred removeAllObjects]; pthread_mutex_unlock(&g_deferred_mu);   // retired objects waiting for a fence that no submission makes
    os_unfair_lock_lock(&g_gsb_tmp_mu); for (int i = 0; i < g_gsb_tmp_n; i++) CFRelease(g_gsb_tmp[i].buf); free(g_gsb_tmp); g_gsb_tmp = NULL; g_gsb_tmp_n = g_gsb_tmp_cap = 0; os_unfair_lock_unlock(&g_gsb_tmp_mu);   // the GPU's write buffers over texture memory
    os_unfair_lock_lock(&g_mu);
    NSUInteger nb = bufs.count; int np = g_npool;
    for (int i = 0; i < g_npool; i++) g_pools[i].buf = nil;
    g_npool = 0; free(g_pools); g_pools = NULL; g_cap = 0; g_pidx_ok = 0; g_plast = -1; atomic_fetch_add(&g_pool_gen, 1); g_pool_res_n = 0;
    for (int k = 0; k < g_nbig; k++) free(g_big[k].chunk);
    g_nbig = 0; atomic_store(&g_big_n, 0); atomic_store(&g_big_chunked_n, 0);
    [g_keep removeAllObjects];
    os_unfair_lock_unlock(&g_mu);
    os_unfair_lock_lock(&g_big_retire_lk); [g_big_retire removeAllObjects]; atomic_store_explicit(&g_big_retire_n, 0, memory_order_release); os_unfair_lock_unlock(&g_big_retire_lk);
    bufs = nil;
    MLOG("the end: %lu Metal buffers over %d memory pools given back, with the textures standing on them", (unsigned long)nb, np);
} }
// DM_END_RELEASE, after gfx_release: the GPU memory of every allocation still made. The residency set holds every resource and heap the run made (res_add), and many more objects
// hold each of them: the serial and sharing tables, packages, caches of views, the upload rings, the frame's state. Releasing them all would be the inverse of every path that
// makes one; their memory goes without that. An allocation marked purgeable-empty gives its pages back (the system takes them over the next seconds), and nothing uses it
// after (no submission is made again, and the objects that still name it are never called). A heap's resources go with the heap's state; a view, a texture over a buffer and an IOSurface's texture have no memory of their own
static void gfx_purge(void) { @autoreleasepool {
    if (!g_end_locks_free) return;
    // Only once the GPU has finished every submission (the graceful exit's drain): an allocation emptied under work still running would fault the GPU
    if (g_done < g_fence && !(g_ev && g_ev.signaledValue >= g_fence)) { MLOG("the end: the GPU has not finished submission %llu; its allocations stay", (unsigned long long)g_fence); return; }
    os_unfair_lock_lock(&g_res_mu);
    NSMutableArray *all = [NSMutableArray arrayWithArray:g_res_objects.allObjects ?: @[]];
    if (g_res) [all addObjectsFromArray:g_res.allAllocations];
    [all addObjectsFromArray:g_tmp_res_objects.allObjects ?: @[]];
    if (g_tmp_res) [all addObjectsFromArray:g_tmp_res.allAllocations];
    if (g_snap_res) [all addObjectsFromArray:g_snap_res.allAllocations];
    [g_res_objects removeAllObjects]; [g_tmp_res_objects removeAllObjects];
    g_res = nil; g_tmp_res = nil; g_snap_res = nil; atomic_store(&g_res_alloc_bytes, 0); atomic_store(&g_tmp_res_alloc_bytes, 0);
    os_unfair_lock_unlock(&g_res_mu);
    uint64_t bytes = 0; unsigned n = 0; NSHashTable *seen = [NSHashTable hashTableWithOptions:NSPointerFunctionsObjectPointerPersonality];
    for (id o in all) {
        if ([seen containsObject:o]) continue;
        [seen addObject:o];
        if ([o conformsToProtocol:@protocol(MTLHeap)]) { bytes += ((id<MTLHeap>)o).size; [(id<MTLHeap>)o setPurgeableState:MTLPurgeableStateEmpty]; n++; continue; }
        if (![o conformsToProtocol:@protocol(MTLResource)]) continue;
        id<MTLResource> r = o;
        if (r.heap || r.storageMode == MTLStorageModeMemoryless) continue;
        if ([o conformsToProtocol:@protocol(MTLTexture)]) { id<MTLTexture> t = o; if (t.parentTexture || t.buffer || t.iosurface) continue; }
        bytes += r.allocatedSize; [r setPurgeableState:MTLPurgeableStateEmpty]; n++;
    }
    MLOG("the end: %u GPU allocations (%.1f MB) emptied, and the residency sets dropped", n, bytes / 1048576.0);
} }
// DM_END_RELEASE, after gfx_purge: the pipelines, shaders and functions, which hold the driver's compiled programs (in malloc, and their code in GPU memory). The pipeline caches own one
// reference each (hm_put_id); the shader cache and the prewarm's items own the shaders, which own their functions and libraries. Pipeline bases still being built (g_pbase_pending)
// stay: a job's dispatch groups may still be entered, and a group released while entered stops the process
static void hm_drop(nvn_hmap *m, void (*rel)(void *)) { nvn_hm_clear(m, rel); free(m->keys); free(m->vals); m->keys = NULL; m->vals = NULL; m->cap = 0; m->n = 0; }
static void gfx_drop_programs(void) { @autoreleasepool {
    if (!g_end_locks_free || !unfair_free(&g_pbase_lock) || !unfair_free(&g_warm_dict_lock) || !unfair_free(&g_sm_amp_lock)) { MLOG("the end: a graphics lock is held by a suspended thread; the pipelines stay"); return; }
    unsigned n = g_pso.n + g_pso_hy.n + g_cps.n + g_pbase.n + g_pp_easy.n, ns = (unsigned)g_shcache.count;
    hm_drop(&g_pso, hm_rel); hm_drop(&g_pso_hy, hm_rel); hm_drop(&g_pso_fail, hm_rel); hm_drop(&g_pso_pull_fail, hm_rel); hm_drop(&g_cps, hm_rel); hm_drop(&g_dss, hm_rel);
    os_unfair_lock_lock(&g_pbase_lock);
    hm_drop(&g_pbase, hm_rel); hm_drop(&g_pbase_miss, hm_rel); hm_drop(&g_pbase_arch, NULL); hm_drop(&g_pbase_trimmed, NULL);
    os_unfair_lock_unlock(&g_pbase_lock);
    hm_drop(&g_pp_easy, hm_rel); hm_drop(&g_pp_looked, hm_rel); hm_drop(&g_arch_ix, NULL);
    os_unfair_lock_lock(&g_sm_amp_lock); for (int i = 0; i < g_sm_amp_n; i++) g_sm_amp[i].ps = nil; os_unfair_lock_unlock(&g_sm_amp_lock);
    os_unfair_lock_lock(&g_warm_dict_lock); [g_warm_dict removeAllObjects]; os_unfair_lock_unlock(&g_warm_dict_lock);
    [g_warm_items removeAllObjects];
    [g_shcache removeAllObjects];
    // The pipeline archive's current period: its serializer holds what every pipeline captured since the last write compiled to (the period stays: its group may still be entered)
    if (os_unfair_lock_trylock(&g_ep_lock)) { if (g_ep) g_ep->ser = nil; os_unfair_lock_unlock(&g_ep_lock); }
    // The tables read from files: the shader map and its side tables, the libraries of DM_PROGRAMS, and the lines of the pipeline lists already recorded (pso_user_record)
    g_shmap = nil; g_shlib = nil; g_up_keys = nil; g_cb_ext = nil; g_c1_full = nil; g_sib_libs = nil; pso_seen_reset();
    g_shmap_tbl_owner = nil; free(g_shmap_tbl); g_shmap_tbl = NULL; g_shmap_tbl_cap = g_shmap_tbl_n = 0; free(g_shmap_arena); g_shmap_arena = NULL; g_shmap_arena_len = g_shmap_arena_cap = 0;
    if (os_unfair_lock_trylock(&g_c1_lock)) { free(g_c1_dedup); g_c1_dedup = NULL; g_c1_dedup_cap = g_c1_dedup_n = 0; os_unfair_lock_unlock(&g_c1_lock); }
    gfx_drop_commands();
    MLOG("the end: %u pipelines and %u shaders let go, and the command memory", n, ns);
} }
