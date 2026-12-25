// hwopus by name (hle_codec.c includes it where its own statics are in scope)
// ---------- hwopus by name ----------
// For a client of its own (Switchbrew "Audio services"), on the decoders above. A decoder's work buffer is the client's memory, which the host does not use
enum { HWOPUS_LENGTH = SF_R(111, 3), HWOPUS_BAD_PACKET = SF_R(111, 133), HWOPUS_STREAMS = SF_R(111, 1000), HWOPUS_RATE = SF_R(111, 1001), HWOPUS_CHANNELS = SF_R(111, 1002) };
typedef struct { const sf_iface *iface; hw_opus_single *single; hw_opus_ms *multi; pthread_mutex_t m; } hwopus_session;
static Result hwopus_decode(sf_req *r, int reset, int timed) {
    hwopus_session *s = r->state;
    sf_span in = sf_in(r, 0), out = sf_out(r, 0);
    struct { int32_t consumed, samples; int64_t time; } answer = {0};
    size_t consumed = 0; int samples = 0, res;
    if (out.size) dm_guest_write_prepare(out.p, out.size);
    pthread_mutex_lock(&s->m);
    if (s->multi) {
        if (reset) hw_opus_ms_reset(s->multi);
        res = hw_opus_ms_decode(s->multi, &consumed, &samples, (int16_t *)(void *)out.p, out.size, in.p, in.size);
    } else {
        if (reset) hw_opus_single_reset(s->single);
        res = hw_opus_single_decode(s->single, &consumed, &samples, (int16_t *)(void *)out.p, out.size, in.p, in.size);
    }
    pthread_mutex_unlock(&s->m);
    if (res == OPUS_RES_INVALID_DATA && in.size > 8 && read_be32(in.p) && read_be32(in.p) <= in.size - 8) return HWOPUS_BAD_PACKET;
    if (res) return HWOPUS_LENGTH;
    answer.consumed = (int32_t)consumed; answer.samples = samples;
    return put(r, &answer, timed ? sizeof answer : 8);
}
static Result hwopus_decode_old(sf_req *r) { return hwopus_decode(r, 0, 0); }
static Result hwopus_decode_timed(sf_req *r) { return hwopus_decode(r, 0, 1); }
static Result hwopus_decode_reset(sf_req *r) { uint8_t reset; args(r, &reset, sizeof reset); return hwopus_decode(r, reset & 1, 1); }
SF_IFACE(hwopus_decoder, "hwopus:decoder", CALL(0, hwopus_decode_old), OK(1), CALL(2, hwopus_decode_old), OK(3), CALL(4, hwopus_decode_timed), CALL(5, hwopus_decode_timed),
         {6, 9, .answer = hwopus_decode_reset});
static void hwopus_close(void *state) {
    hwopus_session *s = state;
    hw_opus_single_destroy(s->single); hw_opus_ms_destroy(s->multi);
    pthread_mutex_destroy(&s->m); free(s);
}
// The parameter: sample rate, channels, and for several streams their number and how many are stereo, then (after the newer form's flags) the channel mapping. The newer form is 8 bytes longer
typedef struct { int32_t rate, channels, streams, stereo; uint8_t mapping[0x100]; } hwopus_param;
static Result hwopus_single_param(sf_req *r, hwopus_param *p) {
    memset(p, 0, sizeof *p); args(r, p, 8);
    return !opus_valid_rate(p->rate) ? HWOPUS_RATE : p->channels != 1 && p->channels != 2 ? HWOPUS_CHANNELS : RES_OK;
}
static Result hwopus_multi_param(sf_req *r, hwopus_param *p) {
    size_t map = r->cmd == 6 || r->cmd == 7 || r->cmd == 9 ? 0x18 : 0x10;
    sf_span in = sf_in(r, 0);
    if (in.size < map + sizeof p->mapping) return SF_R(10, 235);
    memcpy(p, in.p, 0x10); memcpy(p->mapping, in.p + map, sizeof p->mapping);
    if (!opus_valid_rate(p->rate)) return HWOPUS_RATE;
    if (p->channels < 1 || p->channels > 255) return HWOPUS_CHANNELS;
    return p->streams < 1 || p->stereo < 0 || p->stereo > p->streams || p->streams > p->channels - p->stereo ? HWOPUS_STREAMS : RES_OK;
}
static Result hwopus_size(sf_req *r) {
    hwopus_param p; Result res = hwopus_single_param(r, &p);
    return res ? res : put_u32(r, (uint32_t)hw_opus_single_work_size(p.rate, p.channels));
}
static Result hwopus_multi_size(sf_req *r) {
    hwopus_param p; Result res = hwopus_multi_param(r, &p);
    return res ? res : put_u32(r, (uint32_t)hw_opus_ms_work_size(p.rate, p.channels, p.streams, p.stereo));
}
static Result hwopus_opened(sf_req *r, hw_opus_single *single, hw_opus_ms *multi) {
    hwopus_session *s = calloc(1, sizeof *s);
    if (!s) die("hwopus session calloc");
    s->iface = &hwopus_decoder; s->single = single; s->multi = multi;
    pthread_mutex_init(&s->m, NULL);
    r->out_move = sf_state_session(s, hwopus_close);
    return RES_OK;
}
static Result hwopus_open(sf_req *r) {
    hwopus_param p; Result res = hwopus_single_param(r, &p);
    return res ? res : hwopus_opened(r, hw_opus_single_create(p.rate, p.channels), NULL);
}
static Result hwopus_multi_open(sf_req *r) {
    hwopus_param p; Result res = hwopus_multi_param(r, &p);
    if (res) return res;
    hw_opus_ms *d = NULL;
    return hw_opus_ms_create(p.rate, p.channels, p.streams, p.stereo, p.mapping, &d) ? HWOPUS_STREAMS : hwopus_opened(r, NULL, d);
}
SF_IFACE(hwopus_manager, "hwopus", CALL(0, hwopus_open), CALL(1, hwopus_size), CALL(2, hwopus_multi_open), CALL(3, hwopus_multi_size), CALL(4, hwopus_open), CALL(5, hwopus_size),
         CALL(6, hwopus_multi_open), CALL(7, hwopus_multi_size), CALL(8, hwopus_size), CALL(9, hwopus_multi_size));
SF_TABLE_SERVICE("hwopus", hwopus_manager);
