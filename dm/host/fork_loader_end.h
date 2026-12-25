// The modules' images at the session's end (loader.c includes it where its own statics are in scope)
// The session's end (hle_dormant.c), DM_END_UNMAP: the modules' images go with the reservations they were placed in (the jit layout's, the span of the startup modules with
// the stand-in rtld's pages) and the translated code of 32-bit modules. The guest threads that ran their code are suspended for good; anything the game's pools placed in a
// module's data or bss was a Metal buffer, which DM_END_RELEASE let go. On iOS the code is a mapping of the framework's own pages (clean, file-backed) and the data a copy
// made on write: the copy goes here, and the framework's pages were never written
static void modules_unmap(void) {
    uint64_t gone = 0;
    for (int i = 0; i < g_nmod; i++) {
        module_t *m = &g_mod[i];
        if (m->tr_map && m->tr_map_size && !munmap(m->tr_map, m->tr_map_size)) gone += m->tr_map_size;
        if (!m->base || m->is_arm32) continue;
        uint64_t pre = m->patch_off < 0 ? (uint64_t)-m->patch_off : 0;
        if (!munmap(m->base - pre, pre + m->size)) gone += pre + m->size;
    }
#if !TARGET_OS_IPHONE
    if (g_mod_span && g_mod_span_len) munmap(g_mod_span, g_mod_span_len);
#endif
    if (g_jit_base && g_jit_span) munmap(g_jit_base, g_jit_span);
    LOG("the end: %d modules given back (%.1f MB of images)", g_nmod, gone / 1048576.0);
}
