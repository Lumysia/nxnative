// The save's copy from before the session (save_sync.c includes it where its own statics are in scope)
// The save as the game starts from it: its start copy, and <save>.pending while the session has not shown its first frame
static void session_start(sync_slot_t *sl, const char *save, int nfolders, const ss_meta *known) {
    char started[SS_HASH + 1];
    keep_start_copy_n(save, nfolders, known, started);
    pthread_mutex_lock(&g_mu);
    if (!confirmed_locked() && strcmp(started, "?")) {
        if (write_pending(save, started)) SRED("cannot write %s.pending (errno=%d): a failure before the first frame will not put this save back", save, errno);
        else pending_path(save, sl->pending, sizeof sl->pending);
    }
    pthread_mutex_unlock(&g_mu);
}
