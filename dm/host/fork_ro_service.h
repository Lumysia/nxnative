// ldr:ro by name (hle_ro.c includes it where its own statics are in scope)
// ---------- ldr:ro, for a client that opens the service itself (a copy of nn::ro the host does not know): https://switchbrew.org/wiki/RO_services ----------
// Mapping an NRO answers the base of the host's rewritten module, already relocated; the client's own pass over its relative relocations writes the same words again, and it calls the init and fini
static Result ro_map(sf_req *r) {
    struct { uint64_t pid, image, size, bss, bss_size; } in;
    args(r, &in, sizeof in);
    module_t *m;
    Result result = ro_load((const void *)(uintptr_t)in.image, NULL, NULL, &m);
    if (result) return result;
    LOG("ldr:ro: mapped %s (%u bytes)", m->name, m->nro_size);
    return put_u64(r, (uint64_t)(uintptr_t)m->base);
}
static Result ro_unmap(sf_req *r) {
    uint64_t in[2];
    args(r, in, sizeof in);
    module_t *m = NULL;
    for (int i = 0; in[1] && i < g_nmod; i++) if (g_mod[i].nro && g_mod[i].loaded && (uintptr_t)g_mod[i].base == in[1]) m = &g_mod[i];
    if (!m) return RO_FAIL;
    pthread_mutex_lock(&g_ro_mu);
    nro_unload(m);
    pthread_mutex_unlock(&g_ro_mu);
    return RES_OK;
}
static Result ro_register(sf_req *r) { uint64_t in[3]; args(r, in, sizeof in); return h_ro_RegisterModuleInfo(NULL, (const void *)(uintptr_t)in[1]); }
SF_IFACE(ro_service, "ldr:ro", CALL(0, ro_map), CALL(1, ro_unmap), CALL(2, ro_register), OKS(3, 4), CALL(10, ro_register));
SF_TABLE_SERVICE("ldr:ro", ro_service);
