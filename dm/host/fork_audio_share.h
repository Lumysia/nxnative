// The game's sound for an app that shares it with others (dm_audio_share; hle_audio.c includes it where its own statics are in scope)
// The app's function runs in the device's own callback with what the device is about to play, so it copies the samples and returns: no lock, no allocation, no file.
// A game may play through several outputs at once (aout.id): each comes under its own number and the app mixes them
#include <mach/mach_time.h>
typedef struct { dm_audio_share_fn sound; void *ctx; } audio_share;
static _Atomic(audio_share *) g_audio_share;
static _Atomic int g_audio_share_in;
static mach_timebase_info_data_t g_audio_share_tb;   // written before the first share is published
void dm_audio_share(dm_audio_share_fn sound, void *ctx) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
    audio_share *old = atomic_exchange(&g_audio_share, NULL);
    while (atomic_load(&g_audio_share_in)) usleep(200);   // a callback under way ends within one device buffer
    free(old);
    mach_timebase_info(&g_audio_share_tb);
    audio_share *now = sound ? malloc(sizeof *now) : NULL;
    if (now) { *now = (audio_share){sound, ctx}; atomic_store(&g_audio_share, now); }
    pthread_mutex_unlock(&mu);
}
static void share_sound(const aout *a, const AudioTimeStamp *ts, const AudioBuffer *played) {
    atomic_fetch_add(&g_audio_share_in, 1);
    const audio_share *share = atomic_load(&g_audio_share);
    unsigned channels = a->dev_ch > 0 ? (unsigned)a->dev_ch : 2;
    if (share && ts && ts->mFlags & kAudioTimeStampHostTimeValid) share->sound(a->id, played->mData, played->mDataByteSize / (2 * channels), channels, a->rate ? a->rate : RATE,
                            ts->mHostTime * g_audio_share_tb.numer / g_audio_share_tb.denom, share->ctx);
    atomic_fetch_sub(&g_audio_share_in, 1);
}
