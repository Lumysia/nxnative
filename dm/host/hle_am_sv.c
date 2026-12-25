// appletOE, the applet manager as an application sees it. The host takes over the nn::oe and nn::applet functions games are known to call, and nn::oe::Initialize with them, so the SDK never opened
// its session: any other function of nn::oe, nn::applet, nn::pl or nn::notification read a null interface and aborted. The first such function now opens the session through the SDK's own
// client, and the interfaces answer from the tables below ([Applet Manager services](https://switchbrew.org/wiki/Applet_Manager_services)). A command whose function the host takes over is mostly
// not here: it is a red line if a client sends it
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
SF_IFACE(am_common, "am:common",
    NEVER(0), FAILS(1, 1, AM_NO_MESSAGES), CALL(2, one), OKS(3, 4), CALL(5, am_mode), CALL(6, am_performance_mode), OKS(7, 8), CALL(9, one), OKS(10, 12), CALL(13, finished), OK(14),
    OBJECT(30, am_lock), OBJECT(31, am_lock), OBJECT(32, am_lock), OK(40), OKS(50, 55), OK(59), NEVER(61), OK(62), NEVER(63), OK(64), OKS(66, 68), OK(80), OK(90), OK(100), OK(120), OK(130),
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
SF_IFACE(am_applets, "am:applets", OK(1), OK(2));
static Result am_no_program(sf_req *r) { return put_u32(r, UINT32_MAX); }
// The game owns a full licence (36, 37), is the only program (123), runs on a healthy GPU (130), gets no invitation or notification (140 to 151) and the health warning is over (160)
SF_IFACE(am_functions, "am:app",
    FAILS(1, 1, AM_NO_DATA), OK(22), OKS(28, 34), OK(36), NEVER(37), CALL(40, one), OK(60), OKS(65, 68), OK(90), OKS(100, 102), OKS(110, 113), CALL(123, am_no_program), OK(124), NEVER(130), OK(131),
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
