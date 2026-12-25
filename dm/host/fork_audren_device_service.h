// IAudioDevice by name (hle_audren_sv.c includes it where its own statics are in scope)
// IAudioDevice, the output device's name, volume and events, from hle_audren.c as for nn::audio's functions
static Result dev_list(sf_req *r) {
    char name[0x100]; dm_audio_out_device_name(name);
    sf_span to = sf_out(r, 0);
    if (to.size < sizeof name) return put_u32(r, 0);
    Result result = sf_fill(to, name, sizeof name);
    return result ? result : one(r);
}
static Result dev_name(sf_req *r) { char name[0x100]; dm_audio_out_device_name(name); return sf_fill(sf_out(r, 0), name, sizeof name); }
static Result dev_set_volume(sf_req *r) { float v; args(r, &v, sizeof v); dm_audio_device_volume(&v); return RES_OK; }
static Result dev_volume(sf_req *r) { float v = dm_audio_device_volume(NULL); return put(r, &v, sizeof v); }
static Result dev_master_volume(sf_req *r) {   // command 13: the active output's name since 13.0.0 (an output buffer), the system's volume setting before it
    if (r->nb || r->nc) return dev_name(r);
    float v = 1.0f; return put(r, &v, sizeof v);
}
static Result dev_channels(sf_req *r) { return put_u32(r, (uint32_t)dm_audio_route()); }
static Result dev_event(sf_req *r, int input) { return (r->out_copy = dm_audio_device_event(input)) ? RES_OK : SF_R(1, 105); }
static Result dev_output_event(sf_req *r) { return dev_event(r, 0); }
static Result dev_input_event(sf_req *r) { return dev_event(r, 1); }
static Result dev_set_autotune(sf_req *r) { uint8_t on; args(r, &on, sizeof on); dm_audio_device_autotune(on & 1); return RES_OK; }
static Result dev_autotune(sf_req *r) { return put_u32(r, (uint32_t)dm_audio_device_autotune(-1)); }
SF_IFACE(audio_device, "audren:device", CALL(0, dev_list), CALL(1, dev_set_volume), CALL(2, dev_volume), CALL(3, dev_name), CALL(4, dev_output_event), CALL(5, dev_channels),
         CALL(6, dev_list), CALL(7, dev_set_volume), CALL(8, dev_volume), CALL(10, dev_name), CALL(11, dev_input_event), CALL(12, dev_output_event), CALL(13, dev_master_volume), CALL(14, dev_list),
         CALL(15, dev_input_event), OK(16), CALL(17, dev_output_event), OK(18), CALL(19, dev_set_autotune), CALL(20, dev_autotune), OK(21));
