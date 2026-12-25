// pl:u by name (hle_sdk16.c includes it where its own statics are in scope)
// pl:u, for clients that open the service themselves: the fonts in its shared memory, as plain TTF data (https://switchbrew.org/wiki/Shared_Database_services#pl:u). Its size is fixed in the
// clients. The console's fonts fit it; a font that does not, as macOS's own may not, is the standard font instead, or missing
enum { PL_SHMEM_SIZE = 0x1100000 };
static uint32_t pl_offset[FONT_TYPES], pl_size[FONT_TYPES];
static hle_readonly_shmem pl_shmem = {NULL, PL_SHMEM_SIZE};
static void pl_layout(void) {
    uint8_t *memory = mmap(NULL, PL_SHMEM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED) die("pl:u: no memory for the shared fonts");
    size_t at = 0;
    for (int type = 0; type < FONT_TYPES; type++) {
        font_t f = font_get(type);
        for (int k = 0; k < type && f.p; k++) if (font_get(k).p == f.p) { pl_offset[type] = pl_offset[k]; pl_size[type] = pl_size[k]; f.p = NULL; }
        if (!f.p) continue;
        size_t size = f.n - 8;
        if (size > PL_SHMEM_SIZE - at) {
            LOG("[RED] pl:u: shared font %d (%zu bytes) does not fit the service's memory", type, size);
            pl_offset[type] = pl_offset[0]; pl_size[type] = pl_size[0];
            continue;
        }
        memcpy(memory + at, f.p + 8, size);
        pl_offset[type] = (uint32_t)at; pl_size[type] = (uint32_t)size;
        at = (at + size + 0xf) & ~(size_t)0xf;
    }
    pl_shmem.bytes = memory;
}
static void pl_ready(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, pl_layout); }
static unsigned pl_type(const sf_req *r) { uint32_t type; args(r, &type, sizeof type); pl_ready(); return type < FONT_TYPES ? type : 0; }
static Result pl_font_size(sf_req *r) { return put_u32(r, pl_size[pl_type(r)]); }
static Result pl_font_offset(sf_req *r) { return put_u32(r, pl_offset[pl_type(r)]); }
static Result pl_memory(sf_req *r) { pl_ready(); return (r->out_copy = hle_new_readonly_shmem(&pl_shmem)) ? RES_OK : SF_R(1, 105); }
static Result pl_priority(sf_req *r) {   // {loaded, count} and three lists: types, offsets, sizes. The order is the console's for a western language
    uint32_t types[FONT_TYPES], out[2] = {1, 0};
    pl_ready();
    for (uint32_t k = 0; k < FONT_TYPES; k++) types[k] = k;
    const uint32_t *lists[3] = {types, pl_offset, pl_size};
    for (unsigned k = 0; k < 3; k++) {
        sf_span to = sf_out(r, k);
        size_t n = to.size / 4 < FONT_TYPES ? to.size / 4 : FONT_TYPES;
        if (to.size) sf_fill(to, lists[k], n * 4);
        if (!k || n < out[1]) out[1] = (uint32_t)n;
    }
    return put(r, out, sizeof out);
}
SF_IFACE(pl_service, "pl:u",
    OK(0), CALL(1, one), CALL(2, pl_font_size), CALL(3, pl_font_offset), CALL(4, pl_memory), CALL(5, pl_priority), CALL(6, pl_priority), OKS(100, 108), OKS(1000, 1001));
SF_TABLE_SERVICE("pl:u", pl_service);
