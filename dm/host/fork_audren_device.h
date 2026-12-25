// The output device for audren:u's device service (hle_audren.c includes it where its own statics are in scope)
// The events of audren:u's device service, for its clients by name: one for the outputs, one for the inputs, made when first asked for
static pthread_mutex_t g_ad_service_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint32_t readable, writable; } g_ad_service[2];
static void ad_service_signal(int input) {
    pthread_mutex_lock(&g_ad_service_lock);
    if (g_ad_service[input].writable) hle_signal_event_handle(g_ad_service[input].writable);
    pthread_mutex_unlock(&g_ad_service_lock);
}
uint32_t dm_audio_device_event(int input) {
    if (input) dm_audio_input_watch(); else dm_audio_route();
    pthread_mutex_lock(&g_ad_service_lock);
    if (!g_ad_service[input].readable) g_ad_service[input].readable = hle_new_event(&g_ad_service[input].writable);
    uint32_t h = hle_dup_readable_handle(g_ad_service[input].readable);
    pthread_mutex_unlock(&g_ad_service_lock);
    return h;
}
void dm_audio_out_device_name(char name[DEVNAME]) { out_devname(name); }
float dm_audio_device_volume(const float *set) { if (set) atomic_store(&g_dev_vol, *set); return atomic_load(&g_dev_vol); }
int dm_audio_device_autotune(int set) { if (set >= 0) atomic_store(&g_dev_autotune, (unsigned char)(set & 1)); return atomic_load(&g_dev_autotune); }
