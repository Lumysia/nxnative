// audout:u, audin:u and aud:u by name (hle_audio_sv.c), on the real outputs (the silent sink) and inputs (samples fed to the capture core) of hle_audio.c
#include "../hle_audio.c"
#include "../hle_sf.c"
#include "../hle_audio_sv.c"
#include <time.h>

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, what); } } while (0)
#include "sf_request.h"

__thread _Atomic int dm_host_work;
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_MONOTONIC); }
static struct { const void *k; void *v; } om[16];
void *objmap_get(const void *k) { for (int i = 0; i < 16; i++) if (om[i].k == k) return om[i].v; return NULL; }
void objmap_put(const void *k, void *v) { for (int i = 0; i < 16; i++) if (!om[i].k) { om[i].k = k; om[i].v = v; return; } }
void *objmap_del(const void *k) { for (int i = 0; i < 16; i++) if (om[i].k == k) { om[i].k = 0; return om[i].v; } return NULL; }

// One device is open at a time: its bound event, the read ends given out, and the signals
static _Atomic(void *) g_key;
static _Atomic int g_signals;
static int g_read_ends;
uint32_t hle_new_bound_event(void *key) { atomic_store(&g_key, key); g_read_ends++; return 0x1001; }
void hle_drop_bound_event(void *key) { CHECK(key == atomic_load(&g_key), "the event of the open device is dropped"); atomic_store(&g_key, NULL); }
void hle_close_event_handle(uint32_t h) { CHECK(h == 0x1001, "the session's own read end is closed"); g_read_ends--; }
uint32_t hle_dup_readable_handle(uint32_t h) { return h == 0x1001 ? 0x1002 : 0; }
uint32_t hle_new_event(uint32_t *write_end) { if (write_end) *write_end = 0; return 0; }
int hle_signal_event_handle(uint32_t h) { (void)h; return 1; }
void hle_signal_system_event(void *g) { if (g == atomic_load(&g_key)) atomic_fetch_add(&g_signals, 1); }
int hle_signal_bound_system_event(void *g) { hle_signal_system_event(g); return 1; }
void hle_bind_system_event(void *g, int autoclear) { (void)autoclear; CHECK(g == atomic_load(&g_key), "the device binds the event the service made"); }
void hle_destroy_system_event(void *g) { (void)g; }
module_t *module_of(const void *p) { (void)p; return NULL; }
int dm_guest_as_contains(uintptr_t a) { (void)a; return 0; }
void dm_guest_write_prepare(void *a, size_t n) { (void)a; (void)n; }
void dm_host_helper_qos(qos_class_t q) { (void)q; }
void dm_audio_device_changed(void) { }
void dm_audio_input_device_changed(void) { }
uint32_t dm_audren_session(void) { return sf_session("audren:u", NULL, NULL, NULL); }

void dm_audio_input_platform_listen(void) { }
int dm_audio_input_platform_device_available(void) { return 1; }
int dm_audio_input_platform_prepare(void) { return 0; }
int dm_audio_input_platform_start(void) { return 0; }
void dm_audio_input_platform_close(void) { }
void dm_audio_input_platform_session_release(void) { }
int dm_audio_input_platform_failed(void) { return 0; }
int dm_audio_input_platform_route_changed(void) { return 0; }
void dm_audio_input_platform_info(char name[0x100], char uid[0x100], double *sample_rate, int *channels) {
    if (name) snprintf(name, 0x100, "synthetic input");
    if (uid) snprintf(uid, 0x100, "synthetic.uid");
    if (sample_rate) *sample_rate = 48000.0;
    if (channels) *channels = 1;
}

static float float_at(const void *p) { float v; memcpy(&v, p, sizeof v); return v; }
static uint32_t word(uint32_t h, unsigned cmd) { answer r = ask_(h, cmd, NONE, NONE, NONE); CHECK(!r.result, "a query succeeds"); return (uint32_t)r.w[0]; }
static Result append(uint32_t h, unsigned cmd, int16_t *pcm, size_t size, int tag) {
    aout_buf b = {.ptr = pcm, .cap = size, .size = size};
    return ask_(h, cmd, IN(tag, 0), BUFS({&b, sizeof b}), NONE).result;
}
static int wait_signal(int above) { for (int i = 0; i < 2000 && atomic_load(&g_signals) <= above; i++) usleep(1000); return atomic_load(&g_signals) > above; }
// Take released tags until n of them have come (two seconds at most): the tags in order
static unsigned take(uint32_t h, unsigned cmd, uint64_t *tags, unsigned n) {
    unsigned got = 0;
    for (int i = 0; i < 2000 && got < n; i++) {
        uint64_t some[8] = {0};
        unsigned k = (unsigned)ask_(h, cmd, NONE, NONE, BUFS({some, sizeof some})).w[0];
        for (unsigned j = 0; j < k && got < n; j++) tags[got++] = some[j];
        if (!k) usleep(1000);
    }
    return got;
}
static void outputs(uint32_t manager) {
    char name[2][0x100] = {{0}};
    answer r = ask_(manager, 0, NONE, NONE, BUFS({name, sizeof name}));
    CHECK(!r.result && r.w[0] == 1 && !strcmp(name[0], "DeviceOut"), "one output");
    CHECK(ask_(manager, 1, IN(44100, 2, 0, 0), NONE, NONE).result == 0x699, "only 48 kHz");
    CHECK(ask_(manager, 1, IN(48000, 3, 0, 0), NONE, NONE).result == 0x1499, "not three channels");
    CHECK(ask_(manager, 1, IN(48000, 2, 0, 0), BUFS({"NoSuchDevice", 13}), NONE).result == 0x299, "no such device");
    memset(name, 0xff, sizeof name);
    r = ask_(manager, 3, IN(0, 0, 0, 0), BUFS({"DeviceOut", 10}), BUFS({name[0], sizeof name[0]}));
    CHECK(!r.result && r.move && r.w[0] == 48000 && r.w[1] == 2 && r.w[2] == 2 && r.w[3] == 1 && !strcmp(name[0], "DeviceOut"), "the default output: 48 kHz, stereo, 16-bit, stopped");
    uint32_t h = r.move;
    CHECK(ask_(h, 4, NONE, NONE, NONE).copy[0] == 0x1002, "its event");
    enum { FRAMES = 480 };
    static int16_t pcm[FRAMES * 2];
    aout_buf bad = {.ptr = pcm, .cap = 4, .size = 8};
    CHECK(ask_(h, 3, IN(1, 0), BUFS({&bad, sizeof bad}), NONE).result && ask_(h, 3, IN(1, 0), BUFS({&bad, 8}), NONE).result, "a descriptor must fit its buffer, and be whole");
    for (int i = 0; i < 3; i++) CHECK(!append(h, i ? 7 : 3, pcm, sizeof pcm, 100 + i), "append");
    CHECK(word(h, 9) == 3 && ask_(h, 6, IN(101, 0), NONE, NONE).w[0] == 1 && ask_(h, 6, IN(7, 0), NONE, NONE).w[0] == 0, "three buffers, by their tags");
    int before = atomic_load(&g_signals);
    CHECK(!ask_(h, 1, NONE, NONE, NONE).result && word(h, 0) == 0, "start");
    CHECK(wait_signal(before), "a played buffer signals the event");
    uint64_t tags[3] = {0};
    CHECK(take(h, 5, tags, 3) == 3 && tags[0] == 100 && tags[1] == 101 && tags[2] == 102, "the tags come back in order");
    CHECK(word(h, 9) == 0 && word(h, 10) == 3 * FRAMES && ask_(h, 6, IN(101, 0), NONE, NONE).w[0] == 0, "all of it was played");
    const float half = 0.5f;
    CHECK(!ask_(h, 12, &half, 4, NONE, NONE).result && float_at(ask_(h, 13, NONE, NONE, NONE).w) == half, "its volume");
    int slot = sf_slot(h);
    CHECK(slot >= 0 && h_au_GetVol(((audio_session *)g_sf[slot].obj->ctx)->info) == half, "the output's own volume");
    CHECK(!ask_(h, 2, NONE, NONE, NONE).result && word(h, 0) == 1, "stop");
    // Stopped, 64 buffers wait and one more is refused; a stop gives them all back, and a client that takes one tag for each signal is signaled again
    for (int i = 0; i < 64; i++) if (append(h, 3, pcm, 4, i)) CHECK(0, "the queue takes 64 buffers");
    CHECK(append(h, 3, pcm, 4, 64) == 0x1099, "and no more");
    ask_(h, 1, NONE, NONE, NONE); ask_(h, 2, NONE, NONE, NONE);
    before = atomic_load(&g_signals);
    CHECK(ask_(h, 5, NONE, NONE, BUFS({tags, 8})).w[0] == 1 && tags[0] == 0 && wait_signal(before), "one tag, and a signal for the next");
    CHECK(ask_(h, 8, NONE, NONE, NONE).w[0] == 0, "no room for a tag, none taken");
    h_sf_Close(h);
    CHECK(!g_read_ends && !atomic_load(&g_key), "closing the session closes the output and its event");
}
static void inputs(uint32_t manager) {
    char name[0x100] = {0};
    unsetenv("DM_MIC");
    CHECK(ask_(manager, 0, NONE, NONE, BUFS({name, sizeof name})).w[0] == 0 && ask_(manager, 1, IN(0, 0, 0, 0), NONE, NONE).result == 0x299 && !g_read_ends, "without a microphone there is no input");
    setenv("DM_MIC", "1", 1);
    CHECK(ask_(manager, 2, NONE, NONE, BUFS({name, sizeof name})).w[0] == 1 && !strcmp(name, DM_AUDIO_INPUT_DEVICE), "one input");
    CHECK(ask_(manager, 1, IN(48000, 6, 0, 0), NONE, NONE).result == 0x1499, "one or two channels");
    answer r = ask_(manager, 5, IN(0, 0, 48000, 1, 0, 0), BUFS({"BuiltInHeadset", 15}), BUFS({name, sizeof name}));
    CHECK(!r.result && r.move && r.w[0] == 48000 && r.w[1] == 1 && r.w[3] == 1, "open by the console's name, with a protocol");
    uint32_t h = r.move;
    enum { FRAMES = 64 };
    int16_t pcm[2][FRAMES] = {{0}};
    CHECK(!append(h, 3, pcm[0], sizeof pcm[0], 11) && !append(h, 8, pcm[1], sizeof pcm[1], 12) && word(h, 11) == 2, "append");
    CHECK(!ask_(h, 1, NONE, NONE, NONE).result && word(h, 0) == 0, "start");
    float samples[2 * FRAMES];
    for (int i = 0; i < 2 * FRAMES; i++) samples[i] = 0.25f;
    const float *planes[] = {samples};
    int before = atomic_load(&g_signals);
    dm_audio_input_process(planes, 1, 2 * FRAMES, 48000.0);
    uint64_t tags[2] = {0};
    CHECK(wait_signal(before) && take(h, 9, tags, 2) == 2 && tags[0] == 11 && tags[1] == 12, "the filled buffers' tags");
    CHECK(pcm[0][0] > 4000 && pcm[1][FRAMES - 1] == pcm[0][0], "with the samples");
    const float two = 2.0f;
    CHECK(!ask_(h, 12, &two, 4, NONE, NONE).result && float_at(ask_(h, 13, NONE, NONE, NONE).w) == two, "a gain is read back");
    append(h, 3, pcm[0], sizeof pcm[0], 13);
    CHECK(word(h, 14) == 1 && take(h, 5, tags, 1) == 1 && tags[0] == 13, "a flush gives the empty buffer back");
    CHECK(!ask_(h, 2, NONE, NONE, NONE).result && word(h, 0) == 1, "stop");
    h_sf_Close(h);
    CHECK(!g_read_ends, "closing the session closes the input and its event");
}
int main(void) {
    setenv("DM_AUDIO", "0", 1);
    CHECK(check_tables() == 3, "audout:u, audin:u and aud:u have tables");
    uint32_t out = open_service("audout:u"), in = open_service("audin:u"), aud = open_service("aud:u");
    outputs(out); inputs(in);
    uint32_t sub = ask_(aud, 1, NONE, NONE, NONE).move;
    outputs(sub); h_sf_Close(sub);
    sub = ask_(aud, 2, NONE, NONE, NONE).move;
    CHECK(sub, "aud:u gives the renderer's manager"); h_sf_Close(sub);
    uint32_t karaoke = ask_(aud, 4, NONE, NONE, NONE).move, client = ask_(karaoke, 0, IN(0, 0, 0, 0), NONE, NONE).move;
    CHECK(client && ask_(client, 200, NONE, NONE, NONE).w[0] == 0 && ask_(client, 300, NONE, NONE, NONE).result == 0x299, "no karaoke microphone");
    h_sf_Close(client); h_sf_Close(karaoke); h_sf_Close(out); h_sf_Close(in); h_sf_Close(aud);
    printf("t_audio_sv: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
