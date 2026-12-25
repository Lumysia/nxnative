// audout:u, audin:u and aud:u by name (Switchbrew "Audio services"): for a client of its own, as an engine or a homebrew library brings. The outputs and inputs are the ones behind
// nn::audio::AudioOut and AudioIn (hle_audio.c). A buffer crosses as its 40-byte descriptor and a tag, and the tag comes back once the buffer is played or filled
#include "sf_table.h"
#include <pthread.h>

enum { AUDIO_NOT_FOUND = SF_R(153, 1), AUDIO_BAD_RATE = SF_R(153, 3), AUDIO_RING_FULL = SF_R(153, 8), AUDIO_BAD_CHANNELS = SF_R(153, 10) };
enum { AUDIO_NAME = 0x100, AUDIO_SLOTS = 64 };
typedef struct {
    const sf_iface *iface;
    const hle_audio_ops *dev;
    uint32_t info[4];   // the open device, by address: sample rate, channels, sample format, state
    uint32_t event;     // the release event's read end; its write end is bound to this address
    float gain;
    pthread_mutex_t m;
    struct { aout_buf buf; uint64_t tag; int used; } slot[AUDIO_SLOTS];
} audio_session;

static Result audio_state(sf_req *r) { audio_session *s = r->state; return put_u32(r, (uint32_t)s->dev->state(s->info)); }
static Result audio_start(sf_req *r) { audio_session *s = r->state; return s->dev->start(s->info); }
static Result audio_stop(sf_req *r) { audio_session *s = r->state; s->dev->stop(s->info); return RES_OK; }
static Result audio_flush(sf_req *r) { audio_session *s = r->state; return put_u32(r, s->dev->flush(s->info)); }
static Result audio_count(sf_req *r) { audio_session *s = r->state; return put_u32(r, s->dev->count(s->info)); }
static Result audio_played(sf_req *r) { audio_session *s = r->state; return put_u64(r, s->dev->played(s->info)); }
static Result audio_event(sf_req *r) {
    audio_session *s = r->state;
    return (r->out_copy = hle_dup_readable_handle(s->event)) ? RES_OK : SF_R(1, 105);
}
static Result audio_append(sf_req *r) {
    audio_session *s = r->state;
    sf_span from = sf_in(r, 0);
    aout_buf b;
    if (from.size < sizeof b) return SF_R(10, 235);
    memcpy(&b, from.p, sizeof b);
    if (!b.ptr || b.size > b.cap) return SF_R(153, 2);
    uint64_t tag; args(r, &tag, sizeof tag);
    Result result = AUDIO_RING_FULL;
    pthread_mutex_lock(&s->m);
    unsigned i = 0;
    while (i < AUDIO_SLOTS && s->slot[i].used) i++;
    if (i < AUDIO_SLOTS) {
        s->slot[i].buf = b; s->slot[i].tag = tag;
        if (s->dev->append(s->info, &s->slot[i].buf)) { s->slot[i].used = 1; result = RES_OK; }
    }
    pthread_mutex_unlock(&s->m);
    return result;
}
static Result audio_released(sf_req *r) {
    audio_session *s = r->state;
    sf_span to = sf_out(r, 0);
    uint64_t tags[AUDIO_SLOTS] = {0};
    size_t room = to.size / sizeof *tags; if (room > AUDIO_SLOTS) room = AUDIO_SLOTS;
    uint32_t n = 0;
    int more = 0;
    pthread_mutex_lock(&s->m);
    while (n < room) {
        const aout_buf *b = s->dev->released(s->info, &more);
        if (!b) break;
        unsigned i = 0;
        while (&s->slot[i].buf != b) i++;
        tags[n++] = s->slot[i].tag; s->slot[i].used = 0;
    }
    pthread_mutex_unlock(&s->m);
    if (n) { dm_guest_write_prepare(to.p, to.size); memcpy(to.p, tags, n * sizeof *tags); }
    if (more) hle_signal_bound_system_event(&s->event);   // a client that takes one tag for each signal gets the next one too
    return put_u32(r, n);
}
static Result audio_contains(sf_req *r) {
    audio_session *s = r->state;
    uint64_t tag; args(r, &tag, sizeof tag);
    int found = 0;
    pthread_mutex_lock(&s->m);
    for (unsigned i = 0; i < AUDIO_SLOTS; i++) found |= s->slot[i].used && s->slot[i].tag == tag;
    pthread_mutex_unlock(&s->m);
    return put_u32(r, (uint32_t)found);
}
static Result audio_set_gain(sf_req *r) {   // an input's gain is kept and read back, not applied
    audio_session *s = r->state;
    args(r, &s->gain, sizeof s->gain);
    if (s->dev->set_volume) s->dev->set_volume(s->info, s->gain);
    return RES_OK;
}
static Result audio_gain(sf_req *r) { audio_session *s = r->state; return put(r, &s->gain, sizeof s->gain); }
static void audio_close(void *state) {
    audio_session *s = state;
    s->dev->close(s->info);
    hle_drop_bound_event(&s->event);
    hle_close_event_handle(s->event);
    pthread_mutex_destroy(&s->m);
    free(s);
}
SF_IFACE(audout_device, "audout:device", CALL(0, audio_state), CALL(1, audio_start), CALL(2, audio_stop), CALL(3, audio_append), CALL(4, audio_event), CALL(5, audio_released),
         CALL(6, audio_contains), CALL(7, audio_append), CALL(8, audio_released), CALL(9, audio_count), CALL(10, audio_played), CALL(11, audio_flush), CALL(12, audio_set_gain), CALL(13, audio_gain));
SF_IFACE(audin_device, "audin:device", CALL(0, audio_state), CALL(1, audio_start), CALL(2, audio_stop), CALL(3, audio_append), CALL(4, audio_event), CALL(5, audio_released),
         CALL(6, audio_contains), CALL(7, audio_append), CALL(8, audio_append), CALL(9, audio_released), CALL(10, audio_append), CALL(11, audio_count), CALL(12, audio_set_gain), CALL(13, audio_gain),
         CALL(14, audio_flush));

static Result audio_list(sf_req *r, const hle_audio_ops *dev) {
    sf_span to = sf_out(r, 0);
    if (to.size < AUDIO_NAME) return put_u32(r, 0);
    dm_guest_write_prepare(to.p, to.size);
    return put_u32(r, (uint32_t)dev->list((char *)to.p, 1));
}
// The parameter (int32 sample rate, uint16 channels, uint16 reserved) at `at` of the input, then the applet's ID; the name wanted in, the name opened out, and the device's four words back
static Result audio_open(sf_req *r, const hle_audio_ops *dev, const sf_iface *iface, unsigned at) {
    uint8_t in[0x10]; args(r, in, sizeof in);
    const uint8_t *param = in + at;
    int32_t rate; uint16_t channels;
    memcpy(&rate, param, 4); memcpy(&channels, param + 4, 2);
    if (rate && rate != 48000) return AUDIO_BAD_RATE;
    if (channels > 2 && (channels != 6 || dev == &hle_audio_in)) return AUDIO_BAD_CHANNELS;
    char name[AUDIO_NAME + 1] = {0}, opened[AUDIO_NAME] = {0};
    sf_span want = sf_in(r, 0);
    memcpy(name, want.p, want.size < AUDIO_NAME ? want.size : AUDIO_NAME);
    dev->list(opened, 1);
    // The console's own names for the default devices, and the host's
    if (*name && strcmp(name, opened) && strcmp(name, dev == &hle_audio_in ? "BuiltInHeadset" : "DeviceOut")) return AUDIO_NOT_FOUND;
    audio_session *s = calloc(1, sizeof *s);
    if (!s) return RES_FAIL;
    s->iface = iface; s->dev = dev; s->gain = 1.0f;
    pthread_mutex_init(&s->m, NULL);
    s->event = hle_new_bound_event(&s->event);
    if (dev->open(s->info, &s->event, NULL, param)) {
        hle_drop_bound_event(&s->event); hle_close_event_handle(s->event);
        pthread_mutex_destroy(&s->m); free(s);
        return AUDIO_NOT_FOUND;
    }
    sf_span to = sf_out(r, 0);
    if (to.size) { dm_guest_write_prepare(to.p, to.size); memcpy(to.p, opened, to.size < AUDIO_NAME ? to.size : AUDIO_NAME); }
    r->out_move = sf_state_session(s, audio_close);
    return put(r, s->info, sizeof s->info);
}
static Result audout_list(sf_req *r) { return audio_list(r, &hle_audio_out); }
static Result audout_open(sf_req *r) { return audio_open(r, &hle_audio_out, &audout_device, 0); }
static Result audin_list(sf_req *r) { return audio_list(r, &hle_audio_in); }
static Result audin_open(sf_req *r) { return audio_open(r, &hle_audio_in, &audin_device, 0); }
static Result audin_open_protocol(sf_req *r) { return audio_open(r, &hle_audio_in, &audin_device, 8); }   // the protocol first: a built-in or a USB device
SF_IFACE(audout_manager, "audout:u", CALL(0, audout_list), CALL(1, audout_open), CALL(2, audout_list), CALL(3, audout_open));
SF_IFACE(audin_manager, "audin:u", CALL(0, audin_list), CALL(1, audin_open), CALL(2, audin_list), CALL(3, audin_open), CALL(4, audin_list), CALL(5, audin_open_protocol));
SF_TABLE_SERVICE("audout:u", audout_manager);
SF_TABLE_SERVICE("audin:u", audin_manager);

// aud:u, one session to the managers (Switch 2). No karaoke microphone is ever connected
static Result aud_renderers(sf_req *r) { r->out_move = dm_audren_session(); return RES_OK; }
SF_IFACE(aud_downmix, "aud:downmix", OK(0));
SF_IFACE(aud_karaoke_client, "karaoke:client", OK(0), OK(100), OK(200), FAILS(300, 500, AUDIO_NOT_FOUND));
SF_IFACE(aud_karaoke, "aud:karaoke", OBJECT(0, aud_karaoke_client));
SF_IFACE(aud_client, "aud:u", OBJECT(0, audin_manager), OBJECT(1, audout_manager), CALL(2, aud_renderers), OBJECT(3, aud_downmix), OBJECT(4, aud_karaoke));
SF_TABLE_SERVICE("aud:u", aud_client);
