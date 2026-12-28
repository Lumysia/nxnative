// A session before its first frame, and whose save each cloud file is (save_sync.c includes it where its own statics are in scope)
// ---------- a session before its first frame (DM_SAVE_FIRST_FRAME=1) ----------
static int replace_n(const char *save, int nfolders, const char *bundle, const char *side, ss_meta *r, char *kept, size_t kn);
// Until the game shows its first frame (save_sync_confirm) a session is not known to be playable: a new build may fail at boot after it wrote a save. So the
// session's saves stay on this device, and <save>.pending names the save the session started from (its hash, "none" for no save). A process that ends before
// its first frame leaves the file, and the save's next mount puts that save back from its start copy, keeping what the failed session wrote in
// <save>-backups/<date> pending. The file goes only when a session reaches its first frame: until then nothing of this save is sent.
static void pending_path(const char *save, char *out, size_t n) { snprintf(out, n, "%s.pending", save); }
static int read_pending(const char *save, char hash[SS_HASH + 1]) {   // 1: a session that did not reach its first frame (hash "" for no save), 0: none, -1: unreadable
    char p[PATH_MAX], ln[SS_HASH + 8];
    pending_path(save, p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return errno == ENOENT ? 0 : -1;
    int ok = fgets(ln, sizeof ln, f) != NULL;
    fclose(f);
    if (!ok) return -1;
    ln[strcspn(ln, "\n")] = 0;
    if (!strcmp(ln, "none")) { hash[0] = 0; return 1; }
    if (strlen(ln) != SS_HASH || strspn(ln, "0123456789abcdef") != SS_HASH) return -1;
    snprintf(hash, SS_HASH + 1, "%s", ln);
    return 1;
}
static int write_pending(const char *save, const char *hash) {
    char p[PATH_MAX], tmp[PATH_MAX + 16], buf[SS_HASH + 2];
    pending_path(save, p, sizeof p); snprintf(tmp, sizeof tmp, "%s.tmp", p);
    int n = snprintf(buf, sizeof buf, "%s\n", *hash ? hash : "none");
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int e = write_all(fd, buf, (size_t)n) ? (errno ? errno : EIO) : 0;
    if (close(fd) && !e) e = errno;
    if (!e && rename(tmp, p)) e = errno;
    if (e) { unlink(tmp); errno = e; return -1; }
    return 0;
}
// The newest start copy with this hash, "" when none is kept
static void start_copy_with(const char *save, const char *hash, char *out, size_t n) {
    char dir[PATH_MAX], **v, h[SS_HASH + 1]; size_t count; out[0] = 0;
    if (snprintf(dir, sizeof dir, "%s-backups", save) >= (int)sizeof dir || names_of(dir, &v, &count)) return;
    const char *best = NULL;
    for (size_t i = 0; i < count; i++) {
        char p[PATH_MAX];
        if (!is_backup(v[i], START_SIDE) || snprintf(p, sizeof p, "%s/%s", dir, v[i]) >= (int)sizeof p || read_start_hash(p, h, NULL) || strcmp(h, hash)) continue;
        if (!best || by_backup_order(&best, &v[i]) < 0) best = v[i];
    }
    if (best && snprintf(out, n, "%s/%s", dir, best) >= (int)n) out[0] = 0;
    free_names(v, count);
}
// A session that ended before its first frame: its save goes back to the one it started from. 0: in place (or nothing to do), -1: the save may not be mounted
// (what it is made of stays where the journal says, as after a pull that could not be put back)
static int undo_pending(const char *save, const char *title, int nfolders) {
    char started[SS_HASH + 1], copy[PATH_MAX], from[PATH_MAX], tmp[PATH_MAX], bundle[PATH_MAX], kept[PATH_MAX];
    int pr = read_pending(save, started);
    if (pr < 0) { SRED("%s.pending cannot be read (errno=%d): this device's save stays as it is and is not sent until a session reaches its first frame", save, errno); return 0; }
    if (!pr) return 0;
    ss_meta now, back;
    if (ss_scan_n(save, nfolders, &now)) { SRED("%s cannot be read (errno=%d): not put back to the save before the session that ended before its first frame", save, errno); return 0; }
    if (now.files ? !strcmp(now.hash, started) : !*started) { SLOG("the last session ended before its first frame without changing the save; it stays held until a session reaches its first frame"); return 0; }
    snprintf(tmp, sizeof tmp, "%s.sync-tmp", save); snprintf(bundle, sizeof bundle, "%s/pending.dmsync", tmp);
    if (*started) {
        start_copy_with(save, started, copy, sizeof copy);
        if (!*copy) { SRED("the last session ended before its first frame after changing the save, and the save it started from is not kept (DM_SAVE_BACKUPS=0?): this device's save stays as it is and is not sent until a session reaches its first frame"); return 0; }
        snprintf(from, sizeof from, "%s/save", copy);
    } else snprintf(from, sizeof from, "%s/none", tmp);
    if (rm_tree(tmp) || mkdirs(tmp) || (!*started && mkdirs(from)) || ss_pack_n(from, title, bundle, nfolders, &back)) { SRED("cannot stage the save the last session started from (errno=%d): this device's save stays as it is and is not sent until a session reaches its first frame", errno); rm_tree(tmp); return 0; }
    int r = replace_n(save, nfolders, bundle, "pending", &back, kept, sizeof kept);
    rm_tree(tmp);
    if (r == -2) { SRED("putting back the save the last session started from failed (errno=%d), and this device's could not all be put back: it is not mounted; what is not in %s is kept in %s, and the next start tries again", errno, save, kept); return -1; }
    if (r) { SRED("putting back the save the last session started from failed (errno=%d): this device's save stays as it is and is not sent until a session reaches its first frame", errno); return 0; }
    SLOG("the last session ended before its first frame: the save it started from is back%s%s", *kept ? ", and what it wrote is kept in " : "", kept);
    return 0;
}

// <save>.sync's `file` line, the cloud file's name: all that this fork's engines before 2026-12-28 and a front end that marks a save as synced (Potoo) write beside the hash,
// and what those engines read. It stands for the cloud, title and user lines where a record has none of them, or every save would count as never synced once
static const char *file_name(const char *cloud) { const char *s = strrchr(cloud, '/'); return s ? s + 1 : cloud; }
static int base_by_file_name(const char *save, const char *cloud) {
    char p[PATH_MAX], ln[128]; int same = 0;
    if (snprintf(p, sizeof p, "%s.sync", save) >= (int)sizeof p) return 0;
    FILE *f = fopen(p, "r"); if (!f) return 0;
    while (!same && fgets(ln, sizeof ln, f)) { ln[strcspn(ln, "\n")] = 0; same = !strncmp(ln, "file\t", 5) && !strcmp(ln + 5, file_name(cloud)); }
    fclose(f);
    return same;
}

// DM_SAVE_SYNC_ONE_USER=1, with the files named by slot: only user 1 (user 0 here) and the device save it carries sync, and only in a session user 1 plays: slot numbers
// name nobody across devices
static int one_user(void) { const char *e = getenv("DM_SAVE_SYNC_ONE_USER"); return !by_person() && e && !strcmp(e, "1"); }

// DM_SAVE_SYNC_USERS: user's stem into out (1), or 0 when that user does not sync. A bad entry, "device", or a stem two users share is told once and syncs nothing
static int stem_ok(const char *p, size_t len) {
    if (!len || len > SS_STEM || (len == 1 && *p == '-')) return 0;
    for (size_t i = 0; i < len; i++) {
        char c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return !(len == 6 && !strncasecmp(p, "device", 6));
}
static int user_stem(int user, char out[SS_STEM + 1]) {
    static _Atomic int told;
    char stems[SS_USERS][SS_STEM + 1] = {{0}};
    const char *p = getenv("DM_SAVE_SYNC_USERS"); int bad = 0;
    for (int u = 0; p && *p && u < SS_USERS; u++) {
        size_t len = strcspn(p, ",");
        if (stem_ok(p, len)) memcpy(stems[u], p, len);
        else if (len && !(len == 1 && *p == '-')) bad = 1;   // '-' and empty: this user does not sync
        p = p[len] ? p + len + 1 : NULL;
    }
    if (p && *p) bad = 1;   // more than one entry per user
    for (int u = 0; u < SS_USERS; u++)
        for (int v = u + 1; v < SS_USERS; v++)
            if (*stems[u] && !strcasecmp(stems[u], stems[v])) { bad = 1; stems[v][0] = 0; if (u == user || v == user) user = -1; }
    if (bad && !atomic_exchange(&told, 1)) SRED("DM_SAVE_SYNC_USERS=%s: an entry that is no stem (1..%d letters, digits, '_' or '-'; not \"device\"), one stem for two users, or more than %d entries: those users do not sync", getenv("DM_SAVE_SYNC_USERS"), SS_STEM, SS_USERS);
    if (user < 0 || !*stems[user]) return 0;
    memcpy(out, stems[user], SS_STEM + 1);
    return 1;
}
// The name of a part's cloud file in <folder>/<title ID>; 0 when that part does not sync
static int part_file(int part, char *out, size_t n) {
    char stem[SS_STEM + 1];
    if (!part_ok(part)) return 0;
    if (!by_person()) {
        if (part == SS_DEVICE || (part && one_user())) return 0;
        return (part ? snprintf(out, n, "save_user%d.dmsync", part + 1) : snprintf(out, n, "save.dmsync")) < (int)n;
    }
    if (part == SS_DEVICE) return snprintf(out, n, "device.dmsync") < (int)n;
    return user_stem(part, stem) && snprintf(out, n, "%s.dmsync", stem) < (int)n;
}
