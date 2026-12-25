// Save data limits and sizes (hle_fs.c includes it where its own statics are in scope)
HLE_FORCE("_ZN2nn2fs24GetDeviceSaveDataSizeMaxEPlS1_", "fsp-srv; largest device save data size from control.nacp", Result, h_fs_DeviceSaveSizeMax, int64_t *size, int64_t *journal) {
    const char *from; int64_t s = 0, j = 0;
    save_size_max_limit(1, &s, &j, &from);
    if (size) *size = s;
    if (journal) *journal = j;
    return RES_OK;
}
// By application: this game's own, by its ID or 0; the host has no other program's
HLE_FORCE("_ZN2nn2fs19MountDeviceSaveDataEPKcNS_13ApplicationIdE", "fsp-srv; an application's device save data: this game's own", Result, h_fs_MountDeviceSaveOf, const char *name, uint64_t app) {
    if (save_app_self(app) == DM_GAME_PROGRAM_ID) return h_fs_MountDeviceSave(name);
    LOG("fs device save data mount of another program %016llx: the host has none", (unsigned long long)app); return RES_TARGET_NOT_FOUND;
}
HLE_FORCE("_ZN2nn2fs24IsDeviceSaveDataExistingENS_13ApplicationIdE", "fsp-srv; whether an application has device save data: this game (returns bool)", int, h_fs_DeviceSaveExisting, uint64_t app) { return save_app_self(app) == DM_GAME_PROGRAM_ID; }
HLE_FORCE("_ZN2nn2fs21GetDeviceSaveDataSizeEPlS1_NS_13ApplicationIdE", "fsp-srv; an application's device save data size: this game's own", Result, h_fs_DeviceSaveSizeOf, int64_t *size, int64_t *journal, uint64_t app) {
    return save_app_self(app) == DM_GAME_PROGRAM_ID ? h_fs_DeviceSaveSize(size, journal) : RES_TARGET_NOT_FOUND;
}
