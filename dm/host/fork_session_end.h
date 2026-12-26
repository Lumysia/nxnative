// The session's end without the process's (hle_lifecycle.c includes it where its own statics are in scope)
// The end of the session without the process's (a game framework's dm_game_end; DM_END_CHECK on the Mac): the graceful exit's order and its end line, then the image goes dormant
// (hle_dormant.c) and done(arg) runs on this thread, which then stays parked. Past the deadline the end goes on and done runs late, or never if something of the session stays stuck: the process is the app's
// and does not exit for it. Only DM_END_CHECK exits then
void dm_host_end(const char *why, void (*done)(void *), void *arg) {
    uint64_t t0 = now_ns();
    if (!begin(why, "the end of the session", DM_QUIT_ARCH_MS + EXIT_LATE_MS + END_QUIESCE_MS, NULL, NULL)) return;
    int s = S_RUNNING;
    if (!atomic_compare_exchange_strong(&g_state, &s, S_ENDING)) for (;;) pause();   // the deadline is exiting
    dm_memstat_log("at the end's start");
    graceful(t0);
    dm_session_events_end_quit();
    if (dm_host_quiesce(t0 + (uint64_t)(DM_QUIT_ARCH_MS + EXIT_LATE_MS + END_QUIESCE_MS) * 1000000)) {
        LOG("[RED] the end could not make the image dormant: the process exits as a quit does");
        _exit(0);
    }
    s = S_ENDING;
    if (!atomic_compare_exchange_strong(&g_state, &s, S_DORMANT)) for (;;) pause();
    done(arg);
    sigset_t all; sigfillset(&all); pthread_sigmask(SIG_SETMASK, &all, NULL);
    for (;;) pause();
}
static dispatch_source_t g_term;
static void term_stop(void) { dispatch_source_cancel(g_term); }
