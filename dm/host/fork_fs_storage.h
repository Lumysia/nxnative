// What a file's storage still has to read (hle_fs.c includes it where its own statics are in scope)
// What a file's storage still has to read ahead or download. Host files are whole and have no storage of their own to describe: no cache, no encryption key in use, nothing unprepared
HLE_FORCE("_ZN2nn2fs10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", "fsp-srv; storage facts of a file range: none apply to a host file", Result, h_fs_QueryRange, void *info, uint64_t h, int64_t offset, int64_t size) {
    SDK_HANDLE(h, "_ZN2nn2fs10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", Result (*)(void *, uint64_t, int64_t, int64_t), RES_FAIL, info, h, offset, size);
    dm_guest_write_prepare(info, 0x40); memset(info, 0, 0x40); return RES_OK;
}
HLE_FORCE("_ZN2nn2fs15InvalidateCacheENS0_10FileHandleE", "fsp-srv; drop a file's read cache: the host keeps none", Result, h_fs_DropCache, uint64_t h) {
    SDK_HANDLE(h, "_ZN2nn2fs15InvalidateCacheENS0_10FileHandleE", Result (*)(uint64_t), RES_FAIL, h);
    return RES_OK;
}
HLE_FORCE("_ZN2nn2fs15InvalidateCacheENS0_10FileHandleEll", "fsp-srv; drop a file range's read cache: the host keeps none", Result, h_fs_DropCacheRange, uint64_t h, int64_t offset, int64_t size) {
    SDK_HANDLE(h, "_ZN2nn2fs15InvalidateCacheENS0_10FileHandleEll", Result (*)(uint64_t, int64_t, int64_t), RES_FAIL, h, offset, size);
    return RES_OK;
}
HLE_FORCE("_ZN2nn2fs20QueryUnpreparedRangeEPNS0_5RangeENS0_10FileHandleE", "fsp-srv; part of a file still downloading: none", Result, h_fs_Unprepared, int64_t *range, uint64_t h) {
    (void)h; range[0] = range[1] = 0; return RES_OK;
}
HLE_FORCE("_ZN2nn2fs26QueryUnpreparedRangeDetailEPNS0_19UnpreparedRangeInfoENS0_10FileHandleE", "fsp-srv; download progress of a file: complete", Result, h_fs_UnpreparedDetail, int64_t *info, uint64_t h) {
    int64_t size = 0;
    Result res = h_fs_GetFileSize(&size, h);
    if (res) return res;
    memset(info, 0, 0x40);
    info[2] = info[3] = info[4] = size; info[5] = 100;   // after the empty range: the file's size, the prepared and total bytes, the percentage QueryLazyLoadCompletionRate reads (SDK 20's sdk, +0x28)
    return RES_OK;
}
HLE_FORCE("_ZN2nn2fs27QueryLazyLoadCompletionRateEPiNS0_10FileHandleEi", "fsp-srv; percentage of a file that is downloaded: all of it", Result, h_fs_LazyLoad, int *percent, uint64_t h, int guide) { (void)h; (void)guide; *percent = 100; return RES_OK; }
HLE_FORCE("_ZN2nn2fs30QueryUnpreparedFileInformationEPNS0_25UnpreparedFileInformationEPKc", "fsp-srv; a mount's next file to download: none", Result, h_fs_UnpreparedFile, char *path, const char *mount) {
    (void)mount; memset(path, 0, 0x301); return RES_OK;
}
