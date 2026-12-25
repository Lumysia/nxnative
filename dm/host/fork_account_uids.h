// The users' identities, a room's among them (hle_account_users.c includes it where its own statics are in scope)
}

static uint64_t user_uids[DM_USERS][2];

static uint64_t parse_uid_hi(const char *s) {
    char *end = NULL;
    uint64_t v = s && *s ? strtoull(s, &end, 16) : 0;
    while (end && (*end == '\n' || *end == ' ')) end++;
    return v && end && !*end ? v : 0;
}
static uint64_t device_uid_file(void) {
    const char *home = getenv("HOME");
    if (!home || !*home) return 0;
    char dir[1024], path[1100], tmp[1200], text[32] = "";
    snprintf(dir, sizeof dir, "%s/Library/Application Support/nxnative", home);
    snprintf(path, sizeof path, "%s/device-uid", dir);
    FILE *f = fopen(path, "r");
    if (f) { size_t n = fread(text, 1, sizeof text - 1, f); text[n] = 0; fclose(f); uint64_t v = parse_uid_hi(text); if (v) return v; }
    uint64_t v = 0;
    while (!v) { arc4random_buf(&v, sizeof v); }
    char made[1024]; snprintf(made, sizeof made, "%s/Library", home); mkdir(made, 0755);
    snprintf(made, sizeof made, "%s/Library/Application Support", home); mkdir(made, 0755);
    mkdir(dir, 0755);
    snprintf(tmp, sizeof tmp, "%s.%d", path, (int)getpid());
    f = fopen(tmp, "w");
    if (!f) return v;
    fprintf(f, "%016llx\n", (unsigned long long)v);
    fclose(f);
    if (link(tmp, path)) {   // another game made it first: use theirs
        unlink(tmp);
        f = fopen(path, "r");
        if (f) { size_t n = fread(text, 1, sizeof text - 1, f); text[n] = 0; fclose(f); uint64_t theirs = parse_uid_hi(text); if (theirs) return theirs; }
        return v;
    }
    unlink(tmp);
    return v;
}
uint64_t dm_account_identity(void) {
    const char *s = getenv("DM_NSA_ID");
    char *end = NULL;
    uint64_t id = s && *s ? strtoull(s, &end, 16) : 0;
    return end && !*end ? id : 0;
}

uint64_t dm_uid_hi(void) {
    static _Atomic uint64_t hi;
    uint64_t v = hi;
    if (v) return v;
    v = parse_uid_hi(getenv("DM_DEVICE_UID"));
    if (!v) v = device_uid_file();
    if (!v) v = DM_UID1_DEFAULT;
    hi = v;
    return v;
}

// DM_USER_UIDS: one entry per user 1..8, comma-separated: 32 hex digits (the upper half, as DM_DEVICE_UID, then the lower) for a UID the front end keeps the same on every
// device the person plays (games that tie data to the user, as Animal Crossing's residents), or empty or '-' for this device's own (DM_UID0 + slot, dm_uid_hi()). An entry that is
// not 32 hex digits, has a zero half, or is another user's UID is told and not used: the user keeps this device's
static int uid_entry(const char *p, size_t len, uint64_t uid[2]) {
    char half[17] = {0};
    if (len != 32 || strspn(p, "0123456789abcdefABCDEF") < 32) return 0;
    memcpy(half, p, 16); uid[1] = strtoull(half, NULL, 16);
    memcpy(half, p + 16, 16); uid[0] = strtoull(half, NULL, 16);
    return uid[0] && uid[1];
}
static void user_uids_fill_locked(void) {
    uint64_t own[DM_USERS][2], given[DM_USERS][2]; int has[DM_USERS] = {0}, bad = 0;
    for (int i = 0; i < DM_USERS; i++) { own[i][0] = DM_UID0 + (uint64_t)i; own[i][1] = dm_uid_hi(); }
    const char *list = getenv("DM_USER_UIDS"), *p = list;
    for (int i = 0; p && *p && i < DM_USERS; i++) {
        size_t len = strcspn(p, ",");
        if (len && !(len == 1 && *p == '-') && !(has[i] = uid_entry(p, len, given[i]))) bad = 1;
        p = p[len] ? p + len + 1 : NULL;
    }
    if (p && *p) bad = 1;
    for (int i = 0; i < DM_USERS; i++) {
        int clash = 0;
        for (int j = 0; has[i] && j < DM_USERS; j++)
            if (j != i && !memcmp(given[i], has[j] ? given[j] : own[j], sizeof given[i])) clash = 1;
        if (clash) bad = 1;
        memcpy(user_uids[i], has[i] && !clash ? given[i] : own[i], sizeof user_uids[i]);
    }
    if (bad) ALOG("[RED] account: DM_USER_UIDS=%s: an entry that is not 32 hex digits, has a zero half, or is another user's UID; those users keep this device's UID", list);
}
void dm_user_uid(int user, uint64_t uid[2]) {
    static int filled;
    if (user < 0 || user >= DM_USERS) { uid[0] = uid[1] = 0; return; }
    pthread_mutex_lock(&g_users_lock);
    if (!filled) { user_uids_fill_locked(); filled = 1; }
    memcpy(uid, user_uids[user], sizeof user_uids[user]);
    pthread_mutex_unlock(&g_users_lock);
}

int dm_uid_user(const void *uid) {
    if (!uid) return -1;
    for (int i = 0; i < DM_USERS; i++) {
        uint64_t candidate[2];
        dm_user_uid(i, candidate);
        if (!memcmp(uid, candidate, sizeof candidate)) return i;
    }
    return -1;
