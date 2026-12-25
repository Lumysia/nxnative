// appletOE, the applet manager as an application sees it. The host takes over the nn::oe and nn::applet functions games are known to call, and nn::oe::Initialize with them, so the SDK never opened
// its session: any other function of nn::oe, nn::applet, nn::pl or nn::notification read a null interface and aborted. The first such function now opens the session through the SDK's own
// client, and the interfaces answer from the tables below ([Applet Manager services](https://switchbrew.org/wiki/Applet_Manager_services)). A command whose function the host takes over is mostly
// not here: it is a red line if a client sends it
#include <stdatomic.h>
#include "dm.h"
#include "sf_table.h"

enum { AM_NO_DATA = SF_R(128, 2), AM_NO_MESSAGES = SF_R(128, 3) };

static Result zero64(sf_req *r) { return put_u64(r, 0); }
static Result full_volume(sf_req *r) { float f = 1.0f; return put(r, &f, sizeof f); }

// Every lock is free: the application is alone
SF_IFACE(am_lock, "am:lock", CALL(1, one), OK(2), CALL(3, finished), OK(4));
static Result am_mode(sf_req *r) { return put(r, &(uint8_t){(uint8_t)dm_opmode()}, 1); }
static Result am_performance_mode(sf_req *r) { return put_u32(r, (uint32_t)dm_opmode()); }
static Result am_tick(sf_req *r) { return put_u64(r, guest_ticks()); }
SF_IFACE(am_gpu, "am:gpu", CALL(100, zero64), CALL(101, zero64), NEVER(102), OK(103));   // no GPU error to handle
SF_IFACE(am_common, "am:common",
    NEVER(0), FAILS(1, 1, AM_NO_MESSAGES), CALL(2, one), OKS(3, 4), CALL(5, am_mode), CALL(6, am_performance_mode), OKS(7, 8), CALL(9, one), OKS(10, 12), CALL(13, finished), OK(14),
    OBJECT(30, am_lock), OBJECT(31, am_lock), OBJECT(32, am_lock), OK(40), OKS(50, 55), OK(59), NEVER(61), OK(62), NEVER(63), OK(64), OKS(66, 68), OK(80), OK(90), OK(100), OBJECT(110, am_gpu), OK(120), OK(130),
    OKS(400, 401), OKS(500, 501), CALL(502, one), OK(503), OK(600), OKS(650, 651), CALL(910, am_tick), OKS(1000, 1002), OK(2000));
static Result am_layer(sf_req *r) { return put_u64(r, DM_VI_LAYER_ID); }   // the application's one layer (hle_vi_sv.c)
// No ambient light sensor, no time suspended; the screen shot and layer settings have nothing to act on
SF_IFACE(am_self, "am:self",
    OKS(1, 4), CALL(9, finished), OKS(10, 16), OKS(18, 20), CALL(40, am_layer), OK(46), OKS(50, 51), OKS(60, 73), OK(80), OK(90), NEVER(91), OK(100), OK(110), OK(130), OKS(2100, 2402));
static Result am_user_id(sf_req *r) { return put_u64(r, DM_APPLET_RESOURCE_USER_ID); }
SF_IFACE(am_window, "am:window", CALL(1, am_user_id), CALL(2, zero64), OKS(10, 12), OKS(20, 21));
SF_IFACE(am_audio, "am:audio", OK(0), CALL(1, full_volume), CALL(2, full_volume), OKS(3, 4));
SF_IFACE(am_display, "am:display", OK(1), OK(4), OKS(8, 9), OKS(20, 21), OK(28));
SF_IFACE(am_winding, "am:winding", OK(0), FAILS(11, 11, AM_NO_DATA), OK(23));

// ---------- Storages ----------
// What an application hands to a library applet or to the next program: a block the service keeps (10), a transfer memory of its own (11) or a handle to pass on (12)
enum { AM_CANCELED = SF_R(128, 22), AM_BAD_RANGE = SF_R(128, 503) };
typedef struct { atomic_int refs; uint8_t *bytes; int64_t size; uint32_t handle; int owned, read_only; } am_block;
typedef struct { const sf_iface *iface; am_block *block; } am_storage;
static void am_storage_close(void *state) {
    am_storage *s = state;
    if (atomic_fetch_sub(&s->block->refs, 1) == 1) { if (s->block->owned) free(s->block->bytes); free(s->block); }
    free(s);
}
static Result am_storage_new(sf_req *r, const sf_iface *iface, am_block *b) {
    am_storage *s = malloc(sizeof *s);
    if (!s) return AM_BAD_RANGE;
    *s = (am_storage){iface, b};
    atomic_fetch_add(&b->refs, 1);
    r->out_move = sf_state_session(s, am_storage_close);
    return RES_OK;
}
static am_block *am_storage_block(const sf_req *r) { return ((am_storage *)r->state)->block; }
static Result am_block_size(sf_req *r) { return put_u64(r, (uint64_t)am_storage_block(r)->size); }
static Result am_block_handle(sf_req *r) { am_block *b = am_storage_block(r); r->out_copy = b->handle; return put_u64(r, (uint64_t)b->size); }
static Result am_block_copy(sf_req *r) {   // 10 writes, 11 reads
    am_block *b = am_storage_block(r);
    int64_t at; args(r, &at, sizeof at);
    sf_span s = r->cmd == 10 ? sf_in(r, 0) : sf_out(r, 0);
    if (at < 0 || at > b->size || s.size > (uint64_t)(b->size - at) || (r->cmd == 10 && b->read_only)) return AM_BAD_RANGE;
    if (r->cmd == 10) { if (!b->owned) dm_guest_write_prepare(b->bytes + at, s.size); memcpy(b->bytes + at, s.p, s.size); }
    else { dm_guest_write_prepare(s.p, s.size); memcpy(s.p, b->bytes + at, s.size); }
    return RES_OK;
}
SF_IFACE(am_data, "am:data", CALL(0, am_block_size), CALL(10, am_block_copy), CALL(11, am_block_copy));
SF_IFACE(am_handle, "am:handle", CALL(0, am_block_size), CALL(1, am_block_handle));
static Result am_storage_open(sf_req *r) {   // 0 for a block or a transfer memory, 1 for a handle
    am_block *b = am_storage_block(r);
    return !b->bytes != (r->cmd == 1) ? AM_BAD_RANGE : am_storage_new(r, r->cmd ? &am_handle : &am_data, b);
}
SF_IFACE(am_storage_iface, "am:storage", CALL(0, am_storage_open), CALL(1, am_storage_open));
static Result am_new_storage(sf_req *r) {
    struct { uint8_t writable, pad[7]; int64_t size; } memory; args(r, &memory, sizeof memory);
    int64_t size; args(r, &size, sizeof size);
    am_block b = {.handle = r->ncopy ? r->copy[0] : 0};
    if (r->cmd == 10) {
        if (size < 0 || !(b.bytes = calloc(1, size ? (size_t)size : 1))) return AM_BAD_RANGE;
        b.size = size; b.owned = 1;
    } else if (r->cmd == 11) {
        hle_transfer_memory shared;
        if (!hle_get_transfer_memory(b.handle, &shared) || memory.size < 0 || (uint64_t)memory.size > shared.size) return AM_BAD_RANGE;
        b.bytes = (uint8_t *)shared.address; b.size = memory.size; b.read_only = !memory.writable;
    } else b.size = size;
    am_block *kept = malloc(sizeof *kept);
    if (!kept) { if (b.owned) free(b.bytes); return AM_BAD_RANGE; }
    *kept = b;
    Result res = am_storage_new(r, &am_storage_iface, kept);
    if (res) { if (b.owned) free(b.bytes); free(kept); }
    return res;
}

// ---------- Library applets ----------
// A game, or a function of the SDK the host does not take over, that starts a system applet by its ID. The host has none of the system's screens here (the keyboard, the web pages, the user
// selector and the others it has are taken over at their own functions), so the applet opens, takes what it is given and is closed by the player at once: the SDK reads that as canceled
typedef struct { const sf_iface *iface; uint32_t id, mode, event; int started; } am_applet;
static void am_applet_close(void *state) {
    am_applet *a = state;
    hle_drop_bound_event(&a->event);
    hle_close_event_handle(a->event);
    free(a);
}
static Result am_applet_event(sf_req *r) { return (r->out_copy = hle_dup_readable_handle(((am_applet *)r->state)->event)) ? RES_OK : SF_R(1, 105); }
static Result am_applet_completed(sf_req *r) { return put(r, &(uint8_t){(uint8_t)((am_applet *)r->state)->started}, 1); }
static Result am_applet_start(sf_req *r) {   // 10; 20 and 25 end it, which it has already
    am_applet *a = r->state;
    if (r->cmd == 10) LOG("[RED] am: the game starts library applet %#x itself, which the host does not have; it closes as if the player had canceled it", a->id);
    a->started = 1;
    hle_signal_system_event(&a->event);
    return RES_OK;
}
static Result am_applet_info(sf_req *r) { const am_applet *a = r->state; return put(r, &a->id, 8); }
SF_IFACE(am_accessor, "am:applet",
    CALL(0, am_applet_event), CALL(1, am_applet_completed), CALL(10, am_applet_start), CALL(20, am_applet_start), CALL(25, am_applet_start), FAILS(30, 30, AM_CANCELED), OK(50), OK(60), OKS(80, 81),
    OK(90), OK(100), FAILS(101, 101, AM_NO_DATA), OKS(102, 103), FAILS(104, 104, AM_NO_DATA), NEVER(105), NEVER(106), CALL(120, am_applet_info), OK(150), CALL(160, zero64), OK(170));
static Result am_new_applet(sf_req *r) {
    am_applet *a = calloc(1, sizeof *a);
    if (!a) return RES_FAIL;
    args(r, &a->id, 8);
    a->iface = &am_accessor;
    if (!(a->event = hle_new_bound_event(&a->event))) { free(a); return SF_R(1, 105); }
    r->out_move = sf_state_session(a, am_applet_close);
    return RES_OK;
}
SF_IFACE(am_applets, "am:applets", CALL(0, am_new_applet), OK(1), OK(2), CALL(3, am_new_applet), CALL(10, am_new_storage), CALL(11, am_new_storage), CALL(12, am_new_storage));

// ---------- The application's own functions ----------
void dm_oe_execute(int index, const void *param, size_t n);   // hle_oe.c: these end this program and do not return
void dm_oe_restart(const void *param, size_t n);
void dm_oe_relaunch(void);
static struct { uint8_t bytes[0x1000]; size_t size; } g_am_channel;   // what the next program is given (UnpopToUserChannel)
static Result am_channel(sf_req *r) {   // 121 empties it, 122 fills it
    const am_storage *s = r->cmd == 122 ? r->in_objects[0] : NULL;
    if (r->cmd == 122 && (!s || s->iface != &am_storage_iface || !s->block->bytes || (uint64_t)s->block->size > sizeof g_am_channel.bytes)) return AM_BAD_RANGE;
    g_am_channel.size = s ? (size_t)s->block->size : 0;
    if (s) memcpy(g_am_channel.bytes, s->block->bytes, g_am_channel.size);
    return RES_OK;
}
static Result am_execute(sf_req *r) {   // kind 0 names a program of this application, 2 is this one again
    struct { uint32_t kind, pad; uint64_t value; } in; args(r, &in, sizeof in);
    if (in.kind == 0) dm_oe_execute((int)in.value, g_am_channel.bytes, g_am_channel.size);
    else if (in.kind == 2) dm_oe_restart(g_am_channel.bytes, g_am_channel.size);
    LOG("[RED] am: ExecuteProgram of kind %u (%#llx), which the host cannot start", in.kind, (unsigned long long)in.value);
    return RES_FAIL;
}
static Result am_launch(sf_req *r) {   // an application by its ID: 0 or its own is this one again; the system would leave this one for any other
    uint64_t id; args(r, &id, sizeof id);
    if (!id || id == DM_GAME_PROGRAM_ID) dm_oe_relaunch();
    LOG("[RED] am: the game asks for application %016llx, which the host cannot start; this one ends, as it would on the console", (unsigned long long)id);
    dm_host_shutdown("am: another application was asked for");
    return RES_OK;
}
static Result am_no_program(sf_req *r) { return put_u32(r, UINT32_MAX); }
// The game owns a full licence (36, 37), is the only program (123), runs on a healthy GPU (130), gets no invitation or notification (140 to 151) and the health warning is over (160)
SF_IFACE(am_functions, "am:app",
    FAILS(1, 1, AM_NO_DATA), CALL(10, am_launch), CALL(11, am_launch), CALL(12, am_launch), CALL(13, am_launch), CALL(14, am_launch), CALL(15, am_launch), OK(22), OKS(28, 34), OK(36), NEVER(37), CALL(40, one), OK(60), OKS(65, 68), OK(90), OKS(100, 102), OKS(110, 113), CALL(120, am_execute), CALL(121, am_channel), CALL(122, am_channel), CALL(123, am_no_program), OK(124), NEVER(130), OK(131),
    NEVER(140), FAILS(141, 141, AM_NO_DATA), NEVER(150), FAILS(151, 151, AM_NO_DATA), CALL(160, finished), OK(170), OKS(180, 181), OK(190), OK(200), OK(220), OK(230), OK(330), OK(500), OK(1001));
SF_IFACE(am_performance, "am:perf", OKS(0, 1));
SF_IFACE(am_scaling, "am:scale", OKS(0, 10));
SF_IFACE(am_debug, "am:debug", OK(0), OKS(10, 20));
SF_IFACE(am_application, "am:proxy", OBJECT(0, am_common), OBJECT(1, am_self), OBJECT(2, am_window), OBJECT(3, am_audio), OBJECT(4, am_display), OBJECT(10, am_winding), OBJECT(11, am_applets),
    OBJECT(20, am_functions), OBJECT(40, am_performance), OBJECT(60, am_scaling), OBJECT(1000, am_debug));
SF_IFACE(am_proxies, "appletOE", OBJECT(0, am_application), OBJECT(10, am_application));
SF_TABLE_SERVICE("appletOE", am_proxies);

// The interface a getter returns, from the SDK's own getter once its client is connected
static void *am_interface(const char *getter) {
    if (g_is_arm32) return NULL;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static int opened;
    pthread_mutex_lock(&mu);
    if (!opened) {
        opened = 1;
        unsigned (*open)(void) = guest_sym("_ZN2nn2am31InitializeApplicationInterfacesEv");
        if (!open || !(open() & 1)) LOG("[RED] am: the SDK's applet manager client did not open (%s)", getter);
    }
    pthread_mutex_unlock(&mu);
    void *(*get)(void) = guest_sym(getter);
    return get ? get() : NULL;
}
#define AM_GETTER(mangled, cname) \
    HLE_FORCE(mangled, "applet manager interface: opened on first use and answered by hle_am_sv.c's tables", void *, cname, void) { return am_interface(mangled); }
AM_GETTER("_ZN2nn2am19GetApplicationProxyEv", h_am_Proxy)
AM_GETTER("_ZN2nn2am20GetCommonStateGetterEv", h_am_Common)
AM_GETTER("_ZN2nn2am17GetSelfControllerEv", h_am_Self)
AM_GETTER("_ZN2nn2am19GetWindowControllerEv", h_am_Window)
AM_GETTER("_ZN2nn2am18GetAudioControllerEv", h_am_Audio)
AM_GETTER("_ZN2nn2am20GetDisplayControllerEv", h_am_Display)
AM_GETTER("_ZN2nn2am27GetProcessWindingControllerEv", h_am_Winding)
AM_GETTER("_ZN2nn2am23GetLibraryAppletCreatorEv", h_am_Applets)
AM_GETTER("_ZN2nn2am23GetApplicationFunctionsEv", h_am_Functions)
AM_GETTER("_ZN2nn2am17GetDebugFunctionsEv", h_am_Debug)

HLE_FORCE("_ZN2nn2oe15ExitApplicationEv", "the game ends itself: the host's graceful exit", void, h_oe_Exit, void) { LOG("oe::ExitApplication"); dm_host_shutdown("oe::ExitApplication"); }
