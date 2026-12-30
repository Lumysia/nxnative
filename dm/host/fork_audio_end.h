// The audio devices at the session's end (hle_audio.c includes it where its own statics are in scope)
#if !TARGET_OS_IPHONE
static void route_unlisten(void) {   // no Core Audio notification calls this image after the end
    pthread_mutex_lock(&g_route_mu);
    AudioObjectPropertyAddress pa = {kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    if (g_route_listening) AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &pa, route_device_changed, NULL);
    g_route_listening = 0;
    for (size_t i = 0; g_route_device && i < sizeof g_route_watched / sizeof *g_route_watched; i++) {
        AudioObjectPropertyAddress da = {g_route_watched[i], kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
        AudioObjectRemovePropertyListener(g_route_device, &da, route_device_changed, NULL);
    }
    g_route_device = 0;
    pthread_mutex_unlock(&g_route_mu);
}
#endif
// The session's end (DM_END_STOP, with the guest threads paused): every output stops for good. Its unit is stopped and disposed (a Core Audio thread inside au_render cannot be suspended),
// its silent sink and its notifier thread end, its dump file closes, and an app that shares the sound gets no more. The outputs stay allocated: a paused guest thread may still sleep on their semaphores. Nothing here starts again: the
// entry points and the queued workers return at once once the image is dormant, and the watchdog ends
static void audio_end(void) {
    for (int i = 0; i < 1500 && atomic_load(&g_au_busy); i++) usleep(1000);   // start and stop workers in a HAL call; those not begun skip it
    if (atomic_load(&g_au_busy)) LOG("[RED] the end: an AudioUnit start or stop is still inside Core Audio");
    AudioUnit units[AOMAX]; aout *notified[AOMAX]; int nu = 0, nn = 0;
    pthread_mutex_lock(&g_aos_lock);
    for (int i = 0; i < AOMAX; i++) {
        aout *a = g_aos[i]; if (!a) continue;
        if (a->au) au_quiesce_device(a);
        if (a->backend == BK_NULL) null_stop(a);
        a->backend = BK_NONE;
        if (a->au) { units[nu++] = a->au; a->au = NULL; }
        if (a->notify_sem && atomic_load_explicit(&a->notify_run, memory_order_acquire)) {
            atomic_store_explicit(&a->notify_run, 0, memory_order_release);
            dispatch_semaphore_signal(a->notify_sem);
            notified[nn++] = a;
        }
        if (a->dump) { fclose(a->dump); a->dump = NULL; }
    }
    pthread_mutex_unlock(&g_aos_lock);
    for (int k = 0; k < nu; k++) { AudioOutputUnitStop(units[k]); au_dispose(units[k]); }   // outside the lock, as every stop is: the HAL can take seconds
    for (int k = 0; k < nn; k++) pthread_join(notified[k]->notify_th, NULL);
    dm_audio_share(NULL, NULL);
    dm_audio_input_end();
#if !TARGET_OS_IPHONE
    route_unlisten();
#endif
}

// ---------- for audout:u and audin:u by name (hle_audio_sv.c) ----------
static Result out_open(void *g, void *ev, const char *name, const uint8_t *param) { return au_open_at(g, ev, name, param, dm_bigstack_caller(__builtin_return_address(0)), AU_GUEST_AUDIO_OUT); }
static aout_buf *out_released(void *g, int *more) { return au_pop_released(ao(g), more); }
const hle_audio_ops hle_audio_out = {h_au_List, out_open, h_au_Close, h_au_Start, h_au_Stop, h_au_Flush, h_au_State, h_au_Append, out_released, h_au_BufCount, h_au_Played, h_au_SetVol};
static int in_list(char *names, int n) { return h_ai_List(names, n); }
static Result in_open(void *g, void *ev, const char *name, const uint8_t *param) { return ai_open_at(g, ev, name, param, dm_bigstack_caller(__builtin_return_address(0))); }
static aout_buf *in_released(void *g, int *more) {
    ain *a = objmap_get(g);
    aout_buf *b = h_ai_Released(g);
    pthread_mutex_lock(&a->m);
    *more = a->r_head != a->r_tail;
    pthread_mutex_unlock(&a->m);
    return b;
}
const hle_audio_ops hle_audio_in = {in_list, in_open, h_ai_Close, h_ai_Start, h_ai_Stop, h_ai_Flush, h_ai_State, h_ai_Append, in_released, h_ai_BufCount, NULL, NULL};
