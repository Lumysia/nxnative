// vi:u by name ([Display services](https://switchbrew.org/wiki/Display_services)): the display, its size and its vsync are the ones behind nn::vi (dm/gfx/hle_vi.c), and a layer opens.
// The picture itself reaches the screen through NVN, Vulkan or OpenGL, never through the buffer queue behind the layer's binder: that one refuses, with a red line, so a client of its own
// fails at its first buffer instead of waiting for one
#include "dm.h"
#include "sf_table.h"

int dm_vi_docked_res(int *w, int *h);    // dm/gfx/hle_vi.c: the TV of a docked Switch 2 game
void dm_vi_vsync_event(void *ev);        // hle_sdk16.c
enum { VI_FAILED = SF_R(114, 1), VI_DENIED = SF_R(114, 5), VI_UNSUPPORTED = SF_R(114, 6) };
enum { VI_DISPLAY = 1, VI_BINDER = 1, VI_NAME = 0x40 };

static Result binder_transact(sf_req *r) {
    uint32_t in[3]; args(r, in, sizeof in);
    static int red;
    if (!red++) LOG("[RED] vi:u: the game queues its own buffers to the display (binder %u, code %u), which the host has no compositor for; answered with 0x%x", in[0], in[1], (unsigned)VI_FAILED);
    return VI_FAILED;
}
SF_IFACE(vi_binder, "vi:binder", CALL(0, binder_transact), OK(1), FAILS(2, 2, VI_FAILED), CALL(3, binder_transact));

typedef struct { const sf_iface *iface; uint32_t vsync; } vi_session;   // vsync: the event's read end once asked for; its write end is bound to this address
static void vi_size(int64_t size[2]) {
    int w = 1920, h = 1080;
    if (dm_opmode() != 1) w = 1280, h = 720;
    else if (dm_sdk_ounce()) dm_vi_docked_res(&w, &h);
    size[0] = w; size[1] = h;
}
static Result vi_list(sf_req *r) {   // DisplayInfo: name, a layer limit, then the limit and the largest layer
    struct { char name[VI_NAME]; uint8_t limited, pad[7]; int64_t layers, size[2]; } info = {"Default", 1, {0}, 1, {1920, 1080}};
    if (dm_sdk_ounce()) vi_size(info.size);
    sf_span to = sf_out(r, 0);
    if (to.size < sizeof info) return put_u64(r, 0);
    Result res = sf_fill(to, &info, sizeof info);
    return res ? res : put_u64(r, 1);
}
static Result vi_open(sf_req *r) {
    char name[VI_NAME + 1] = {0}; args(r, name, VI_NAME);
    return strcmp(name, "Default") ? VI_FAILED : put_u64(r, VI_DISPLAY);
}
static Result vi_open_default(sf_req *r) { return put_u64(r, VI_DISPLAY); }
static Result vi_resolution(sf_req *r) { int64_t size[2]; vi_size(size); return put(r, size, sizeof size); }
// NativeWindow: a parcel that carries the binder of the layer's buffer queue
static Result vi_window(sf_req *r, uint64_t *size) {
    struct { uint32_t head[4], type, process, binder, zero[3]; char driver[8]; uint32_t zero2[2], object; } window = {{0x28, 0x10, 4, 0x38}, 2, 0, VI_BINDER, {0}, "dispdrv", {0}, 0};
    *size = sizeof window;
    return sf_fill(sf_out(r, 0), &window, sizeof window);
}
static Result vi_open_layer(sf_req *r) { uint64_t size; Result res = vi_window(r, &size); return res ? res : put_u64(r, size); }
static Result vi_stray_layer(sf_req *r) { uint64_t out[2] = {DM_VI_LAYER_ID}; Result res = vi_window(r, &out[1]); return res ? res : put(r, out, sizeof out); }
static Result vi_convert_scaling(sf_req *r) {   // nn::vi's mode to the buffer queue's
    static const uint8_t to[] = {3, 0, 1, 2, 4};
    uint32_t mode; args(r, &mode, sizeof mode);
    return mode < sizeof to ? put_u64(r, to[mode]) : VI_UNSUPPORTED;
}
static Result vi_indirect_memory(sf_req *r) {   // linear RGBA8, 4 KB aligned, as nn::vi::GetIndirectImageMemoryRequirement says it
    int64_t in[2]; args(r, in, sizeof in);
    if (in[0] <= 0 || in[1] <= 0 || in[0] > 0x4000 || in[1] > 0x4000) return VI_FAILED;
    return put(r, (int64_t[]){(in[0] * in[1] * 4 + 0xfff) & ~INT64_C(0xfff), 0x1000}, 16);
}
static Result vi_vsync(sf_req *r) {
    vi_session *s = r->state;
    if (!s->vsync) { s->vsync = hle_new_bound_event(&s->vsync); dm_vi_vsync_event(&s->vsync); }
    return (r->out_copy = hle_dup_readable_handle(s->vsync)) ? RES_OK : SF_R(1, 105);
}
SF_IFACE(vi_display, "vi:display", OBJECT(100, vi_binder), FAILS(101, 103, VI_DENIED), CALL(1000, vi_list), CALL(1010, vi_open), CALL(1011, vi_open_default), OK(1020), OK(1101),
         CALL(1102, vi_resolution), CALL(2020, vi_open_layer), OK(2021), CALL(2030, vi_stray_layer), OK(2031), OK(2101), CALL(2102, vi_convert_scaling), FAILS(2450, 2451, VI_FAILED),
         CALL(2460, vi_indirect_memory), CALL(5202, vi_vsync), FAILS(5203, 5203, VI_UNSUPPORTED));
static void vi_close(void *state) {
    vi_session *s = state;
    if (s->vsync) { hle_drop_bound_event(&s->vsync); hle_close_event_handle(s->vsync); }
    free(s);
}
static Result vi_service(sf_req *r) {
    vi_session *s = calloc(1, sizeof *s);
    if (!s) return RES_FAIL;
    s->iface = &vi_display;
    r->out_move = sf_state_session(s, vi_close);
    return RES_OK;
}
SF_IFACE(vi_root, "vi:u", CALL(0, vi_service), CALL(1, vi_service));
SF_TABLE_SERVICE("vi:u", vi_root);
