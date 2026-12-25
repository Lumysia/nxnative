// nvdrv by name (hle_nvdrv.c includes it where its own statics are in scope)
// nvdrv by name ([NV services](https://switchbrew.org/wiki/NV_services)): the service is there and every device fails to open, so a client of its own takes the same path as the SDK's above
static Result nv_open(sf_req *r) {
    char path[64] = {0};
    sf_span from = sf_in(r, 0);
    memcpy(path, from.p, from.size < sizeof path ? from.size : sizeof path - 1);
    return put(r, (uint32_t[]){(uint32_t)h_nvos_Open(path), NV_ERR}, 8);
}
static Result nv_failed(sf_req *r) { return put_u32(r, NV_ERR); }
static Result nv_status(sf_req *r) { return put(r, (uint32_t[9]){[8] = NV_ERR}, 36); }   // 0x20 bytes of status, then the error
SF_IFACE(nv_driver, "nvdrv", CALL(0, nv_open), CALL(1, nv_failed), OK(2), OK(3), CALL(4, nv_failed), CALL(5, nv_failed), CALL(6, nv_status), OKS(7, 10), CALL(11, nv_failed), CALL(12, nv_failed), OK(13));
SF_TABLE_SERVICE("nvdrv", nv_driver);
