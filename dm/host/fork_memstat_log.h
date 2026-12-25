// The process's memory in one line (memstat.m includes it where its own statics are in scope)
// One line of the process's memory in the log, with a walk: the footprint, the system's room (iOS), Metal's allocations, the graphics ledger, and the charged memory by class (the end of a session)
void dm_memstat_log(const char *when) {
    task_vm_info_data_t vi = {0}; mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    uint64_t fp = task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vi, &n) == KERN_SUCCESS ? vi.phys_footprint : 0, avail = 0;
#if TARGET_OS_IPHONE
    avail = os_proc_available_memory();
#endif
    char *buf = NULL; size_t len = 0; FILE *f = open_memstream(&buf, &len);
    if (!f) return;
    dm_memstat_sample(f, 0, MTLCreateSystemDefaultDevice(), 1);
    fclose(f);
    // the sample's columns after its first eight: virtual/resident/charged MB of each class, then the charged sum and the unattributed rest
    char cls[512] = ""; size_t at = 0; int col = 0;
    for (char *tok = buf ? strtok(buf, "\t\n") : NULL; tok; tok = strtok(NULL, "\t\n"), col++) {
        if (col == 3 || col == 6) at += (size_t)snprintf(cls + at, sizeof cls - at, "%s%s %s MB", at ? ", " : "", col == 3 ? "Metal" : "graphics ledger", tok);
        else if (col >= 8 && col < 8 + NC) {
            char *charged = strrchr(tok, '/');
            if (charged && at < sizeof cls) at += (size_t)snprintf(cls + at, sizeof cls - at, ", %s %s MB", k_cls[col - 8], charged + 1);
        }
        if (at >= sizeof cls) at = sizeof cls - 1;
    }
    free(buf);
    char room[48] = "";
    if (avail) snprintf(room, sizeof room, ", room %llu MB", (unsigned long long)(avail >> 20));
    LOG("[mem] %s: footprint %llu MB%s; %s (charged)", when, (unsigned long long)(fp >> 20), room, cls);
}
