// Overloads that name an application (hle_fs.c includes it where its own statics are in scope)
// The overloads that name an application: its own calls, for this game's ID or 0; the host has no other program's data
static Result fs_other_app(const char *what, uint64_t app) {
    LOG("fs %s of another program %016llx: the host has none", what, (unsigned long long)app); return RES_TARGET_NOT_FOUND;
}
HLE_FORCE("_ZN2nn2fs13MountSaveDataEPKcNS_13ApplicationIdERKNS_7account3UidE", "fsp-srv; an application's save data: this game's own", Result, h_fs_MountSaveOf, const char *name, uint64_t app, const void *uid) {
    return save_app_self(app) == DM_GAME_PROGRAM_ID ? h_fs_MountSave(name, uid) : fs_other_app("save data mount", app);
}
HLE_FORCE("_ZN2nn2fs18IsSaveDataExistingEPbNS_13ApplicationIdERKNS_7account3UidE", "fsp-srv; only this game's own save data exists (answer by pointer)", Result, h_fs_SaveExistingOut, uint8_t *out, uint64_t app, const void *uid) { *out = (uint8_t)h_fs_SaveExisting(app, uid); return RES_OK; }
HLE_FORCE("_ZN2nn2fs18IsSaveDataExistingEPbRKNS_7account3UidE", "fsp-srv; this game's own save data exists for registered users (answer by pointer)", Result, h_fs_SaveExistsOut, uint8_t *out, const void *uid) { *out = (uint8_t)h_fs_SaveExists(uid); return RES_OK; }
HLE_FORCE("_ZN2nn2fs8MountRomEPKcNS_13ApplicationIdEPvm", "fsp-srv; an application's rom: this game's own", Result, h_fs_MountRomOf, const char *name, uint64_t app, void *cache, size_t sz) {
    return save_app_self(app) == DM_GAME_PROGRAM_ID ? h_fs_MountRom(name, cache, sz) : fs_other_app("rom mount", app);
}
HLE_FORCE("_ZN2nn2fs22QueryMountRomCacheSizeEPmNS_13ApplicationIdE", "fsp-srv; an application's rom cache size: this game's own", Result, h_fs_QueryRomCacheOf, size_t *out, uint64_t app) {
    return save_app_self(app) == DM_GAME_PROGRAM_ID ? h_fs_QueryRomCache(out) : fs_other_app("rom cache size", app);
}
HLE_FORCE("_ZN2nn2fs17MountAddOnContentEPKcNS_13ApplicationIdEiPvm", "fsp-srv; an application's add-on content: this game's own", Result, h_fs_MountAocOf, const char *name, uint64_t app, int index, void *cache, size_t sz) {
    return save_app_self(app) == DM_GAME_PROGRAM_ID ? h_fs_MountAoc(name, index, cache, sz) : fs_other_app("add-on content mount", app);
}
HLE_FORCE("_ZN2nn2fs31QueryMountAddOnContentCacheSizeEPmNS_13ApplicationIdEi", "fsp-srv; an application's add-on content cache size: this game's own", Result, h_fs_QueryAocCacheOf, size_t *out, uint64_t app, int index) {
    return save_app_self(app) == DM_GAME_PROGRAM_ID ? h_fs_QueryAocCache(out, index) : fs_other_app("add-on content cache size", app);
}
HLE_FORCE("_ZN2nn2fs10CreateFileEPKcli", "fsp-srv; create a file; the option for files over 4 GB needs nothing here", Result, h_fs_CreateFileOpt, const char *path, int64_t sz, int option) { (void)option; return h_fs_CreateFile(path, sz); }
HLE_FORCE("_ZN2nn2fs25EnableGlobalFileDataCacheEPvmNS0_20ReplacementAlgorithmENS0_17PrefetchAlgorithmE", "fsp-srv global read cache; unused by the host", void, h_fs_EnableGlobalCacheAlgo, void *buf, size_t sz, int replace, int prefetch) { (void)replace; (void)prefetch; h_fs_EnableGlobalCache(buf, sz); }
