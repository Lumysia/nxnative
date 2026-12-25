// A copy of every commit (save_sync.c includes it where its own statics are in scope)
}

// ---------- a copy of every commit (DM_SAVE_SNAPSHOTS) ----------
// DM_SAVE_SNAPSHOTS=<folder>: each commit's save is cloned into <folder>/<user>-<n>/ (save, save_device and their .size records, as a start copy is laid out) while the
// commit still holds the fs locks, so the copy is that commit's; a thread hashes it later and writes the DM_EVENTS snapshot line. The folder is the front end's: nothing
// in it is ever removed here
__attribute__((weak)) void dm_session_events_snapshot(int user, int n, const char *hash, const char *name) { (void)user; (void)n; (void)hash; (void)name; }
typedef struct snapshot_job { struct snapshot_job *next; int user, n; char name[32]; } snapshot_job;
static pthread_mutex_t g_snap_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_snap_cv = PTHREAD_COND_INITIALIZER;
static snapshot_job *g_snap_head, **g_snap_tail = &g_snap_head;
static int g_snap_thread;

static void *snapshot_hasher(void *arg) {
    (void)arg;
    const char *dir = getenv("DM_SAVE_SNAPSHOTS");
    for (;;) {
        pthread_mutex_lock(&g_snap_mu);
        while (!g_snap_head) pthread_cond_wait(&g_snap_cv, &g_snap_mu);
        snapshot_job *j = g_snap_head;
        if (!(g_snap_head = j->next)) g_snap_tail = &g_snap_head;
        pthread_mutex_unlock(&g_snap_mu);
        char save[PATH_MAX]; ss_meta m;
        if (snprintf(save, sizeof save, "%s/%s/save", dir, j->name) >= (int)sizeof save || ss_scan_n(save, part_folders(j->user), &m))
            SRED("the copy of commit %d in %s/%s cannot be read (errno=%d): no snapshot line for it", j->n, dir, j->name, errno);
        else dm_session_events_snapshot(j->user, j->n, m.files ? m.hash : "", j->name);
        free(j);
    }
    return NULL;
}

void save_sync_snapshot_unlocked(const char *save, int user, int n) {
    const char *dir = getenv("DM_SAVE_SNAPSHOTS");
    if (!dir || !*dir) return;
    snapshot_job *j = calloc(1, sizeof *j);
    char at[PATH_MAX], snap[PATH_MAX];
    if (!j) { SRED("no memory for the copy of commit %d", n); return; }
    j->user = user; j->n = n; snprintf(j->name, sizeof j->name, "%d-%d", user + 1, n);
    if (snprintf(at, sizeof at, "%s/%s", dir, j->name) >= (int)sizeof at || snprintf(snap, sizeof snap, "%s/save", at) >= (int)sizeof snap) { free(j); errno = ENAMETOOLONG; }
    else if (rm_tree(at) || mkdirs(at) || ss_snapshot_committed_unlocked(save, snap)) { int e = errno; ss_discard_snapshot(snap); free(j); errno = e; }
    else {
        pthread_mutex_lock(&g_snap_mu);
        *g_snap_tail = j; g_snap_tail = &j->next;
        if (!g_snap_thread) {
            pthread_t t;
            if (!pthread_create(&t, NULL, snapshot_hasher, NULL)) { pthread_detach(t); g_snap_thread = 1; }
        }
        pthread_cond_signal(&g_snap_cv);
        pthread_mutex_unlock(&g_snap_mu);
        return;
    }
    SRED("cannot copy commit %d of %s into %s (errno=%d)", n, save, dir, errno);
