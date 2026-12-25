// The start's progress and the game's first frame (hle_lifecycle.c includes it where its own statics are in scope)
__attribute__((weak)) void dm_session_events_frame(void) {}
__attribute__((weak)) void save_sync_confirm(void) {}
__attribute__((weak)) void front_first_frame(void) {}
__attribute__((weak)) void front_progress(const char *title, long done, long total, int parts) { (void)title; (void)done; (void)total; (void)parts; }
__attribute__((weak)) int dm_host_quiesce(uint64_t deadline_ns) { (void)deadline_ns; return -1; }
__attribute__((weak)) void dm_memstat_log(const char *when) { (void)when; }
__attribute__((weak)) int dm_end_check_seconds(void) { return 0; }
__attribute__((weak)) void dm_end_check(void *arg) { (void)arg; _exit(0); }
// The progress screen is up from the front end's surface until the game's first frame, so no stretch of a start is a bare black window: a step that ends before the
// frame (front_progress(NULL)) goes back to "Starting game" (front_progress_title), and the first frame takes the screen down
// The game's first frame on screen (the graphics layer's first present): the session is playable. DM_EVENTS gets its frame line, the saves held since the start may
// go to the cloud (save_sync_confirm), and an app that hosts the engine hears it (front_first_frame, front.h). On the present thread: nothing here blocks
static _Atomic int g_first_frame;
const char *front_progress_title(const char *title) { return title || atomic_load(&g_first_frame) ? title : "Starting game"; }
static void grouped(long n, char out[32]) {
    char digits[24];
    int len = snprintf(digits, sizeof digits, "%ld", n), at = 0;
    for (int i = 0; i < len; i++) {
        if (i && (len - i) % 3 == 0) out[at++] = ',';
        out[at++] = digits[i];
    }
    out[at] = 0;
}
void front_progress_count(long done, long total, int parts, char *text, size_t size) {
    char of[32], all[32];
    grouped(done, of); grouped(total, all);
    if (parts && !done) snprintf(text, size, "Writing %s to disk", all);
    else snprintf(text, size, "%s of %s%s", of, all, parts ? " written to disk" : "");
}
void dm_session_first_frame(void) {
    if (atomic_exchange(&g_first_frame, 1)) return;
    LOG("first frame on screen");
    front_progress(NULL, 0, 0, 0);
    dm_session_events_frame();
    save_sync_confirm();
    front_first_frame();
}
