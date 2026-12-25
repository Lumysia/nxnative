// Guest memory at the session's end (hle_svc.c includes it where its own statics are in scope)
// The session's end (hle_dormant.c), with every thread that could touch it suspended and the graphics' buffers over it released: the guest's block and the file-backed module .bss
// spans go back to the system, address space included (an iPhone bounds it: the next session reserves its own block), and their files (unlinked when made) close, which gives
// their blocks back to the disk. Nothing runs that could reach the range again
void dm_guest_memory_release(void) {
    size_t gone = 0;
    if (g_as && g_reserve) {
        if (!munmap(g_as, g_reserve)) gone += g_reserve;
        else LOG("[RED] the end: the guest's block was not given back (errno %d)", errno);
    }
    for (int k = 0; k < g_gf_n; k++) close(g_gf_tab[k]);
    int nb = atomic_load_explicit(&g_gf_nbss, memory_order_acquire);
    for (int i = 0; i < nb; i++) {
        gf_bss_t *b = &g_gf_bss[i];
        if (!munmap(b->base, b->size)) gone += b->size;
        for (int k = 0; k < b->nfds; k++) close(b->fds[k]);
    }
    LOG("the end: guest memory given back (%.2f GB of address space%s)", gone / 1073741824.0, g_gf_n || nb ? ", its files closed" : "");
}
