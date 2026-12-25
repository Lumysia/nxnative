// ldn:u (hle_ldn.c, with wireless off and in a room on the loopback), lp2p:app (hle_lp2p_sv.c), vi:u (hle_vi_sv.c) and nvdrv (hle_nvdrv.c) by name
#include "../hle_ldn.c"
#include "../hle_sf.c"
#include "../hle_lp2p_sv.c"
#include "../hle_vi_sv.c"
#include "../hle_nvdrv.c"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, what); } } while (0)
#include "sf_request.h"

__thread _Atomic int dm_host_work;
static dm_net_mode_t g_test_mode = DM_NET_OFF;
void dm_thread_native_wait(int entering) { (void)entering; }
dm_net_mode_t dm_net_mode(void) { return g_test_mode; }
int dm_net_room_gone(void) { return 0; }
int dm_net_enabled(void) { return g_test_mode != DM_NET_OFF; }
int dm_net_ipconfig(uint32_t *address, uint32_t *mask) { (void)address; (void)mask; return -1; }
unsigned dm_net_lan_peer_interface(uint32_t addr) { return (ntohl(addr) >> 24) == 127 ? 1 : 0; }
size_t dm_net_lan_peer_addresses(uint32_t *out, size_t cap) { (void)out; (void)cap; return 0; }
void dm_net_set_ldn_peers(dm_ldn_peers_fn fn) { (void)fn; }
void dm_guest_write_prepare(void *a, size_t n) { (void)a; (void)n; }

// Events: a bound one per key, plain ones by number; the read ends given out are counted
static void *g_key[4];
static _Atomic int g_bound[4], g_plain[16];
static int g_events, g_open;
static int key_of(const void *key) { for (int i = 0; i < 4; i++) if (g_key[i] == key) return i; return -1; }
uint32_t hle_new_bound_event(void *key) { int i = key_of(NULL); CHECK(i >= 0, "an event is free"); if (i < 0) return 0; g_key[i] = key; g_open++; return 0x100u + (uint32_t)i; }
void hle_drop_bound_event(void *key) { int i = key_of(key); CHECK(i >= 0, "a bound event is dropped"); if (i >= 0) g_key[i] = NULL; }
void hle_close_event_handle(uint32_t h) { CHECK(h >= 0x100 && h < 0x104, "a bound event's read end is closed"); g_open--; }
uint32_t hle_new_event(uint32_t *write_end) { int i = ++g_events; if (write_end) *write_end = 0x300u + (uint32_t)i; return 0x200u + (uint32_t)i; }
int hle_signal_event_handle(uint32_t h) { CHECK(h > 0x300 && h < 0x310, "a write end is signaled"); atomic_fetch_add(&g_plain[h & 15], 1); return 1; }
uint32_t hle_dup_readable_handle(uint32_t h) { return h >= 0x100 && h < 0x300 ? h | 0x1000 : 0; }
void hle_bind_system_event(void *g, int autoclear) { (void)autoclear; CHECK(key_of(g) >= 0, "the state event is the one the service made"); }
void hle_signal_system_event(void *g) { int i = key_of(g); if (g && i >= 0) atomic_fetch_add(&g_bound[i], 1); }

static int g_opmode, g_ounce;
static void *g_vsync;
int dm_opmode(void) { return g_opmode; }
int dm_sdk_ounce(void) { return g_ounce; }
int dm_vi_docked_res(int *w, int *h) { *w = 2560; *h = 1440; return 1; }
void dm_vi_vsync_event(void *ev) { g_vsync = ev; }

static Result call(uint32_t h, unsigned cmd) { return ask_(h, cmd, NONE, NONE, NONE).result; }
static int closed(uint32_t h) { h_sf_Close(h); return 1; }
int dm_dormant(void) { return 0; }
static int32_t word(uint32_t h, unsigned cmd) { answer r = ask_(h, cmd, NONE, NONE, NONE); CHECK(!r.result, "a query succeeds"); return r.w[0]; }

static void wireless_off(void) {
    uint32_t root = open_service("ldn:u"), h = ask_(root, 0, NONE, NONE, NONE).move, monitor = ask_(root, 1, NONE, NONE, NONE).move;
    CHECK(h && monitor && !ask_(monitor, 0, IN(0, 0), NONE, NONE).result, "ldn:u gives its service and its process monitor");
    CHECK(ask_(h, 402, IN(4, 0, 0, 0), NONE, NONE).result == LDN_RES_WIRELESS_OFF && ask_(h, 400, IN(0, 0), NONE, NONE).result == LDN_RES_WIRELESS_OFF, "Initialize says wireless is off");
    CHECK(word(h, 0) == 0, "the state is None");
    static ldn_netinfo found[2];
    uint8_t scan[0x68] = {0};
    CHECK(ask_(h, 102, scan, sizeof scan, NONE, BUFS({found, sizeof found})).result == LDN_RES_WIRELESS_OFF, "Scan says it too");
    CHECK(call(h, 200) == LDN_RES_WIRELESS_OFF && call(h, 300) == LDN_RES_WIRELESS_OFF && call(h, 500) == LDN_RES_WIRELESS_OFF && ask_(h, 403, IN(1), NONE, NONE).result == LDN_RES_WIRELESS_OFF,
          "and every other call");
    CHECK(ask_(h, 100, NONE, NONE, NONE).copy[0], "the state event is there");
    CHECK(!call(h, 401), "Finalize");
}

static void wireless_room(void) {
    g_test_mode = DM_NET_LAN;
    g_ldn.test_loopback = 1;
    g_ldn.test_local_ip_n = htonl(INADDR_LOOPBACK); g_ldn.test_mask_n = htonl(0xff000000u); g_ldn.test_scan_ip_n = htonl(INADDR_LOOPBACK);
    g_ldn.test_scan_ms = 20; g_ldn.test_default_lcid = 0x0100000000001234ull;
    uint32_t h = ask_(open_service("ldn:u"), 0, NONE, NONE, NONE).move;
    CHECK(!ask_(h, 402, IN(4, 0, 0, 0), NONE, NONE).result && word(h, 0) == LDN_INIT, "Initialize");
    CHECK(ask_(h, 402, IN(4, 0, 0, 0), NONE, NONE).result == LDN_RES_INVALID_STATE, "once");
    CHECK(!ask_(h, 106, IN(1), NONE, NONE).result && ask_(h, 106, IN(9), NONE, NONE).result == LDN_RES_INVALID_ARG, "SetProtocol");
    CHECK(!ask_(h, 104, IN(1), NONE, NONE).result && !ask_(h, 105, IN(1), NONE, NONE).result && !ask_(h, 403, IN(1), NONE, NONE).result, "the policies are taken");
    CHECK(ask_(h, 100, NONE, NONE, NONE).copy[0], "the state event");
    int slot = key_of(&g_ldn_sv_ev), before = slot < 0 ? 0 : atomic_load(&g_bound[slot]);
    CHECK(slot >= 0 && !call(h, 200) && word(h, 0) == LDN_AP && atomic_load(&g_bound[slot]) > before, "OpenAccessPoint signals it");
    const uint8_t data[] = {1, 2, 3, 4, 5};
    CHECK(!ask_(h, 206, NONE, BUFS({(void *)(uintptr_t)data, sizeof data}), NONE).result, "SetAdvertiseData");
    CHECK(!ask_(h, 207, IN(0), NONE, NONE).result && !ask_(h, 208, IN(0x44332211, 0x6655), NONE, NONE).result, "the accept policy and a filter entry");
    CHECK(g_ldn.accept_filter_count == 1 && g_ldn.accept_filter[0].raw[0] == 0x11 && g_ldn.accept_filter[0].raw[5] == 0x66 && !call(h, 209) && !g_ldn.accept_filter_count, "the entry's bytes, and cleared");
    struct { ldn_seccfg sec; ldn_usercfg user; uint32_t pad; ldn_netcfg cfg; } create = {{1, 16, "0123456789abcdef"}, {.user_name = "Host"}, 0, {.intent = {.lcid = UINT64_MAX, .scene_id = 7}, .node_count_max = 4, .lc_version = 3}};
    CHECK(sizeof create == 0x98 && !ask_(h, 202, &create, sizeof create, NONE, NONE).result && word(h, 0) == LDN_AP_CREATED, "CreateNetwork");
    static ldn_netinfo info; ldn_node_update changes[8];
    CHECK(!ask_(h, 1, NONE, NONE, BUFS({&info, sizeof info})).result && info.id.intent.lcid == 0x0100000000001234ull && info.id.intent.scene_id == 7 && info.ldn.node_count == 1
          && info.ldn.node_count_max == 4 && !strcmp(info.ldn.nodes[0].user_name, "Host") && info.ldn.adv_size == 5 && !memcmp(info.ldn.adv, data, 5), "GetNetworkInfo describes the room");
    CHECK(!ask_(h, 101, NONE, NONE, BUFS({&info, sizeof info}, {changes, sizeof changes})).result && !changes[1].state_change, "GetNetworkInfoAndHistory");
    answer r = ask_(h, 2, NONE, NONE, NONE);
    CHECK(!r.result && (uint32_t)r.w[0] == INADDR_LOOPBACK && (uint32_t)r.w[1] == 0xff000000u, "GetIpv4Address");
    r = ask_(h, 4, NONE, NONE, NONE);
    CHECK(!r.result && !memcmp(r.w, info.ldn.security_param, 16) && !memcmp(r.w + 4, &info.id.session, 16), "GetSecurityParameter");
    r = ask_(h, 5, NONE, NONE, NONE);
    ldn_netcfg config; memcpy(&config, r.w, sizeof config);
    CHECK(!r.result && config.intent.scene_id == 7 && config.node_count_max == 4, "GetNetworkConfig");
    CHECK((int16_t)word(h, 3) == 0, "GetDisconnectReason");
    CHECK(call(h, 500) == LDN_RES_INVALID_STATE && !ask_(h, 505, IN(1), NONE, NONE).result && !call(h, 601), "no action frames; the radio's settings are taken");
    CHECK(!ask_(h, 205, IN(0x01020304), NONE, NONE).result, "Reject of nobody");
    CHECK(!call(h, 204) && word(h, 0) == LDN_AP && !call(h, 201) && word(h, 0) == LDN_INIT, "DestroyNetwork and CloseAccessPoint");
    CHECK(!call(h, 300) && word(h, 0) == LDN_STA, "OpenStation");
    struct { ldn_seccfg sec; ldn_usercfg user; int32_t version, option; } join = {.user = {.user_name = "Guest"}, .version = 3};
    CHECK(sizeof join == 0x7c && ask_(h, 302, &join, sizeof join, NONE, NONE).result == LDN_RES_INVALID_ARG, "Connect needs a network");
    memset(&info, 0, sizeof info);
    CHECK(ask_(h, 302, &join, sizeof join, BUFS({&info, sizeof info}), NONE).result == LDN_RES_CONNECT_FAILED, "Connect to an empty one fails");
    CHECK(call(h, 304) == LDN_RES_INVALID_STATE && !call(h, 301), "Disconnect outside a network, CloseStation");
    CHECK(!call(h, 300) && closed(h) && ldn_get_state(&g_ldn) == LDN_NONE, "a client that goes away leaves");
    g_test_mode = DM_NET_OFF; g_ldn.test_loopback = 0;
}

static _Atomic int g_received;
static void *receive(void *h) { uint8_t frame[0x400]; answer r = ask_((uint32_t)(uintptr_t)h, 1544, IN(0), NONE, BUFS({frame, sizeof frame})); g_received = r.result == LP2P_BAD_STATE ? 1 : -1; return NULL; }
static void accessory(void) {
    uint32_t root = open_service("lp2p:app"), h = ask_(root, 0, IN(1, 0, 0, 0), NONE, NONE).move, m = ask_(root, 8, IN(0, 0), NONE, NONE).move;
    CHECK(h && m && !call(h, 0) && !call(m, 0), "the network service and its monitor");
    uint32_t change = ask_(m, 256, NONE, NONE, NONE).copy[0], joined = ask_(m, 328, NONE, NONE, NONE).copy[0];
    CHECK(change && joined && change != joined, "their events");
    CHECK(word(m, 272) == 0 && call(m, 288) == LP2P_BAD_STATE && call(m, 336) == LP2P_BAD_STATE && call(m, 304) == LP2P_BAD_STATE && !call(m, 264), "no group yet");
    static uint8_t results[2][0x300];
    lp2p_group want = {.nflags = 1, .flags = {1}, .platform = 1, .members = 4, .unk82 = 2, .mode = 1, .performance = 3, .priority = 90, .psk_size = 0x20}, got;
    CHECK(!ask_(h, 512, NONE, BUFS({&want, sizeof want}), BUFS({results, sizeof results})).w[0], "Scan finds nobody");
    CHECK(ask_(h, 768, NONE, BUFS({&want, sizeof want}), NONE).result == LP2P_BAD_ARGUMENT, "a group needs a name");
    strcpy(want.name, "Kart-1");
    int signals = atomic_load(&g_plain[g_lp2p.change_write & 15]);
    CHECK(!ask_(h, 768, NONE, BUFS({&want, sizeof want}), NONE).result && word(m, 272) == 1 && atomic_load(&g_plain[g_lp2p.change_write & 15]) == signals + 1, "CreateGroup makes the console its owner");
    CHECK(ask_(h, 768, NONE, BUFS({&want, sizeof want}), NONE).result == LP2P_BAD_STATE, "one group at a time");
    CHECK(!ask_(m, 288, NONE, NONE, BUFS({&got, sizeof got})).result, "GetGroupInfo");
    CHECK(strlen(got.name) == 6 + 12 && !strncmp(got.name, "Kart-1_", 7) && lp2p_name_complete(got.name) && got.frequency == 24 && got.channel == 1 && got.security == 2 && got.communication_id
          && !memcmp(got.id, g_lp2p.mac, 6) && got.members == 4 && got.priority == 90, "with what the console fills in");
    lp2p_group again = got;
    CHECK(lp2p_name(&again) && !strcmp(again.name, got.name), "a complete name stays");
    again.name[3] ^= 1;
    CHECK(!lp2p_name(&again), "a wrong check character is no name");
    answer r = ask_(m, 304, NONE, NONE, NONE);
    CHECK(!r.result && r.w[0] == 0x0210 && r.w[1] == 0x0100007f && !memcmp((uint8_t *)r.w + 0x24, g_lp2p.mac, 6), "GetGroupOwner");
    uint8_t ip[0x100];
    CHECK(!ask_(m, 312, NONE, NONE, BUFS({ip, sizeof ip})).result && ip[0x24] == 127 && ip[0x44] == 255 && ip[0x47] == 0, "GetIpConfig");
    uint8_t data[0x81] = {9, 8, 7}, back[0x80] = {0};
    CHECK(ask_(h, 784, NONE, BUFS({data, 0x81}), NONE).result == LP2P_BAD_ARGUMENT && !ask_(h, 784, NONE, BUFS({data, 3}), NONE).result, "SetAdvertiseData up to 0x80 bytes");
    CHECK(ask_(m, 281, NONE, NONE, BUFS({back, sizeof back})).w[0] == 0x30003 && back[0] == 9 && call(m, 280) == LP2P_BAD_STATE, "and back; a member's only for a member");
    CHECK(!ask_(m, 336, NONE, NONE, BUFS({results, sizeof results})).w[0] && !atomic_load(&g_plain[g_lp2p.join_write & 15]), "nobody joins");
    CHECK(!ask_(h, 1536, IN(-1, 0xffff, 0, 0x10018, 0), BUFS({data, 3}), NONE).result && ask_(h, 1544, IN(1), NONE, BUFS({back, sizeof back})).result == LP2P_BAD_STATE, "a frame goes out, none is there");
    pthread_t t;
    pthread_create(&t, NULL, receive, (void *)(uintptr_t)h);
    usleep(50000);
    CHECK(!g_received && !call(m, 272), "waiting for a frame waits");
    lp2p_leave();
    pthread_join(t, NULL);
    CHECK(g_received == 1 && word(m, 272) == 0, "until the group ends");
    CHECK(!ask_(h, 768, NONE, BUFS({&want, sizeof want}), NONE).result && !call(h, 776) && word(m, 272) == 0 && !call(h, 776), "DestroyGroup, again without one");
    CHECK(!ask_(h, 768, NONE, BUFS({&want, sizeof want}), NONE).result && closed(h) && word(m, 272) == 0, "a client that goes away takes the group with it");
}

static void display(void) {
    uint32_t h = ask_(open_service("vi:u"), 0, IN(0), NONE, NONE).move, relay = ask_(h, 100, NONE, NONE, NONE).move;
    CHECK(h && relay && call(h, 101) == VI_DENIED && call(h, 102) == VI_DENIED, "an application gets the display and the relay only");
    char name[0x40] = "Default", other[0x40] = "External";
    CHECK(ask_(h, 1010, name, sizeof name, NONE, NONE).w[0] == VI_DISPLAY && ask_(h, 1010, other, sizeof other, NONE, NONE).result == VI_FAILED, "one display");
    uint8_t info[0x60];
    CHECK(ask_(h, 1000, NONE, NONE, BUFS({info, sizeof info})).w[0] == 1 && !strcmp((char *)info, "Default") && info[0x40] == 1 && info[0x48] == 1 && *(int64_t *)(void *)(info + 0x50) == 1920, "listed");
    CHECK(ask_(h, 1102, IN(1, 0), NONE, NONE).w[0] == 1280, "handheld");
    g_opmode = 1; CHECK(ask_(h, 1102, IN(1, 0), NONE, NONE).w[2] == 1080, "docked");
    g_ounce = 1; CHECK(ask_(h, 1102, IN(1, 0), NONE, NONE).w[0] == 2560, "docked, the TV of a Switch 2");
    struct { char name[0x40]; uint64_t layer, user; } open = {"Default", DM_VI_LAYER_ID, DM_APPLET_RESOURCE_USER_ID};
    uint32_t window[0x40];
    answer r = ask_(h, 2020, &open, sizeof open, NONE, BUFS({window, sizeof window}));
    CHECK(!r.result && r.w[0] >= (int)(window[0] + window[1]) && window[window[1] / 4 + 2] == VI_BINDER && !strcmp((char *)&window[window[1] / 4 + 6], "dispdrv"), "OpenLayer gives the window's parcel");
    r = ask_(h, 2030, IN(0, 0, 1, 0), NONE, BUFS({window, sizeof window}));
    CHECK(!r.result && r.w[0] == DM_VI_LAYER_ID && r.w[2] == 0x3c, "a stray layer");
    CHECK(ask_(relay, 0, IN(1, 10, 0), NONE, NONE).result == VI_FAILED && ask_(relay, 3, IN(1, 10, 0), NONE, NONE).result == VI_FAILED && !ask_(relay, 1, IN(1, 1, 0), NONE, NONE).result, "its queue refuses");
    CHECK(ask_(h, 2102, IN(2), NONE, NONE).w[0] == 1 && ask_(h, 2102, IN(5), NONE, NONE).result == VI_UNSUPPORTED && !ask_(h, 2101, IN(2, 0, 1, 0), NONE, NONE).result, "scaling modes");
    r = ask_(h, 2460, IN(1280, 0, 720, 0), NONE, NONE);
    CHECK(!r.result && r.w[0] == ((1280 * 720 * 4 + 0xfff) & ~0xfff) && r.w[2] == 0x1000, "the memory of an indirect layer");
    int open_before = g_open;
    r = ask_(h, 5202, IN(1, 0), NONE, NONE);
    CHECK(r.copy[0] && g_vsync && r.copy[0] == ask_(h, 5202, IN(1, 0), NONE, NONE).copy[0] && g_open == open_before + 1, "one vsync event for a session");
    CHECK(closed(h) && g_open == open_before && key_of(g_vsync) < 0, "closed with it");
}

static void driver(void) {
    uint32_t h = open_service("nvdrv");
    char path[] = "/dev/nvhost-ctrl";
    CHECK(!ask_(h, 3, IN(0x100000), NONE, NONE).w[0], "Initialize");
    answer r = ask_(h, 0, NONE, BUFS({path, sizeof path - 1}), NONE);
    CHECK(!r.result && r.w[0] == -1 && r.w[1] == NV_ERR, "no device opens");
    uint8_t arg[16] = {0};
    CHECK(ask_(h, 1, IN(-1, 0), BUFS({arg, 16}), BUFS({arg, 16})).w[0] == NV_ERR && ask_(h, 11, IN(-1, 0), NONE, NONE).w[0] == NV_ERR && ask_(h, 12, IN(-1, 0), NONE, NONE).w[0] == NV_ERR, "nor takes a control");
    CHECK(ask_(h, 4, IN(-1, 0), NONE, NONE).w[0] == NV_ERR && !ask_(h, 2, IN(-1), NONE, NONE).result && !ask_(h, 8, IN(0x80, 0), NONE, NONE).result, "events, Close, SetAruid");
}

int main(void) {
    CHECK(check_tables() == 4, "the tables of this test");
    wireless_off();
    wireless_room();
    accessory();
    display();
    driver();
    printf("t_device_sv: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
