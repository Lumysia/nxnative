// lp2p:app, the console as an access point for a game's own accessory ([LDN services](https://switchbrew.org/wiki/LDN_services), "lp2p:app"): the client is part of the game, not of the SDK,
// so the service is all it meets. The group is created, named and described as the console does it, and no accessory is ever near: nobody joins, no scan finds one and no frame arrives.
// The group's own address is the loopback one, so the game can listen on it
#include "dm.h"
#include "sf_table.h"
#include <pthread.h>
#include <unistd.h>

uint64_t dm_ldn_communication_id(void);   // hle_ldn.c: the game's local communication ID
// The documentation names no result of lp2p's own; these are those of ldn, whose process serves it
enum { LP2P_BAD_STATE = SF_R(203, 32), LP2P_NOT_FOUND = SF_R(203, 65), LP2P_BAD_ARGUMENT = SF_R(203, 96) };
enum { LP2P_ADVERTISE = 0x80, LP2P_FRAME = 0x400 };
typedef struct {
    uint8_t key[0x10];
    uint64_t communication_id;
    uint8_t id[6];
    char name[0x21];
    int8_t nflags, flags[0x40];
    uint8_t platform, members, unk82, unk83;
    uint16_t frequency; int16_t channel;
    uint8_t mode, performance, security, key_index, unk8c, priority, stealth, unk8f, unk90[0x130], psk_size, psk[0x3f];
} lp2p_group;
_Static_assert(sizeof(lp2p_group) == 0x200 && offsetof(lp2p_group, platform) == 0x80 && offsetof(lp2p_group, psk_size) == 0x1c0, "GroupInfo");

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct {
    int role;   // 0 none, 1 the group's owner
    lp2p_group group;
    uint8_t advertise[LP2P_ADVERTISE]; uint16_t advertise_size;
    uint8_t mac[6];
    uint32_t change, change_write, join, join_write;
} g_lp2p;

// The name's last character makes the sum of all of them a multiple of 43
static int lp2p_name_letter(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-'; }
static uint32_t lp2p_name_sum(const char *s, size_t n) { uint32_t sum = 0; while (n--) sum += (uint8_t)*s++; return sum; }
static int lp2p_name_complete(const char *s) {   // up to 20 characters, '_', 10 hexadecimal digits and the check character
    size_t n = 0;
    while (n < 20 && lp2p_name_letter(s[n])) n++;
    if (s[n] != '_' || strnlen(s, 0x21) != n + 12) return 0;
    for (size_t i = n + 1; i < n + 11; i++) if (!strchr("0123456789ABCDEFabcdef", s[i])) return 0;
    return lp2p_name_sum(s, n + 12) % 43 == 0;
}
static int lp2p_name(lp2p_group *g) {   // 0: not a name
    if (lp2p_name_complete(g->name)) return 1;
    size_t n = 0;
    while (n < 20 && lp2p_name_letter(g->name[n])) n++;
    if (!n || g->name[n]) return 0;
    snprintf(g->name + n, sizeof g->name - n, "_%02X%02X%02X%02X%02X", g->id[3], g->id[4], g->id[5], 1, 0);
    static const char check[] = "VUTSRQPONMLKJIHGFEDCBAkjihgfedcba543210ZYXW";
    g->name[n + 11] = check[lp2p_name_sum(g->name, n + 11) % 43];
    g->name[n + 12] = 0;
    return 1;
}
static void lp2p_events(void) {
    g_lp2p.change = hle_new_event(&g_lp2p.change_write);
    g_lp2p.join = hle_new_event(&g_lp2p.join_write);
    arc4random_buf(g_lp2p.mac, sizeof g_lp2p.mac);
    g_lp2p.mac[0] = (g_lp2p.mac[0] & 0xfc) | 2;   // locally administered, one station
}
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static int lp2p_role(void) {
    pthread_mutex_lock(&g_mu);
    int role = g_lp2p.role;
    pthread_mutex_unlock(&g_mu);
    return role;
}
static void lp2p_leave(void) {
    pthread_mutex_lock(&g_mu);
    int was = g_lp2p.role;
    g_lp2p.role = 0;
    memset(&g_lp2p.group, 0, sizeof g_lp2p.group);
    pthread_mutex_unlock(&g_mu);
    if (was) hle_signal_event_handle(g_lp2p.change_write);
}
static Result lp2p_complete(sf_req *r, lp2p_group *g) {   // the group a request describes, with what the console fills in
    sf_span from = sf_in(r, 0);
    if (from.size < sizeof *g) return LP2P_BAD_ARGUMENT;
    memcpy(g, from.p, sizeof *g);
    if (g->platform != 1 || g->members > 8 || g->nflags < 0) return LP2P_BAD_ARGUMENT;
    static const uint8_t none[0x10];
    if (!memcmp(g->key, none, sizeof g->key)) arc4random_buf(g->key, sizeof g->key);
    if (!g->communication_id) g->communication_id = dm_ldn_communication_id();
    memcpy(g->id, g_lp2p.mac, sizeof g->id);
    g->name[sizeof g->name - 1] = 0;
    if (!lp2p_name(g)) return LP2P_BAD_ARGUMENT;
    if (!g->frequency) g->frequency = 24;
    if (!g->channel) g->channel = g->frequency == 50 ? 36 : 1;
    if (!g->security) { g->security = 2; g->key_index = 1; }
    if (!g->unk8f) g->unk8f = 0x20;
    return RES_OK;
}
static Result lp2p_create(sf_req *r) {
    lp2p_group g;
    Result res = lp2p_complete(r, &g);
    if (res) return res;
    pthread_mutex_lock(&g_mu);
    if (g_lp2p.role) res = LP2P_BAD_STATE;
    else { g_lp2p.group = g; g_lp2p.role = 1; }
    pthread_mutex_unlock(&g_mu);
    if (res) return res;
    LOG("lp2p:app: the game opened a group for its accessory; the host has none, so nobody joins");
    hle_signal_event_handle(g_lp2p.change_write);
    return RES_OK;
}
static Result lp2p_destroy(sf_req *r) { (void)r; lp2p_leave(); return RES_OK; }
static Result lp2p_set_advertise(sf_req *r) {
    sf_span from = sf_in(r, 0);
    if (from.size > LP2P_ADVERTISE) return LP2P_BAD_ARGUMENT;
    pthread_mutex_lock(&g_mu);
    memcpy(g_lp2p.advertise, from.p, from.size);
    g_lp2p.advertise_size = (uint16_t)from.size;
    pthread_mutex_unlock(&g_mu);
    return RES_OK;
}
static Result lp2p_send(sf_req *r) {
    if (sf_in(r, 0).size > LP2P_FRAME) return LP2P_BAD_ARGUMENT;
    return lp2p_role() ? RES_OK : LP2P_BAD_STATE;   // sent to whoever is near
}
static Result lp2p_receive(sf_req *r) {   // flag bit 0: do not wait; else until the group ends
    uint32_t flags; args(r, &flags, sizeof flags);
    while (!(flags & 1) && lp2p_role() && !dm_dormant()) usleep(20000);
    return LP2P_BAD_STATE;
}
static Result lp2p_event(sf_req *r) { return (r->out_copy = hle_dup_readable_handle(r->cmd == 328 ? g_lp2p.join : g_lp2p.change)) ? RES_OK : SF_R(1, 105); }
static Result lp2p_get_role(sf_req *r) { return put(r, &(uint8_t){(uint8_t)lp2p_role()}, 1); }
static Result lp2p_get_advertise(sf_req *r) {   // 280 is a member's; 281 anyone's
    if (r->cmd == 280) return LP2P_BAD_STATE;
    sf_span to = sf_out(r, 0);
    pthread_mutex_lock(&g_mu);
    uint16_t size[2] = {g_lp2p.advertise_size, g_lp2p.advertise_size};
    if (size[0] > to.size) size[0] = (uint16_t)to.size;
    if (size[0]) { dm_guest_write_prepare(to.p, to.size); memcpy(to.p, g_lp2p.advertise, size[0]); }
    pthread_mutex_unlock(&g_mu);
    return put(r, size, sizeof size);
}
static Result lp2p_get_group(sf_req *r) {
    pthread_mutex_lock(&g_mu);
    lp2p_group g = g_lp2p.group;
    int role = g_lp2p.role;
    pthread_mutex_unlock(&g_mu);
    return role ? sf_fill(sf_out(r, 0), &g, sizeof g) : LP2P_BAD_STATE;
}
static void lp2p_sockaddr(uint8_t *to, uint32_t address) {
    to[0] = 16; to[1] = 2;
    for (int i = 0; i < 4; i++) to[4 + i] = (uint8_t)(address >> (24 - 8 * i));
}
enum { LP2P_ADDRESS = 0x7f000001, LP2P_MASK = 0xffffff00 };
static Result lp2p_owner(sf_req *r) {   // NodeInfo: a socket address, the station's address at +0x24
    if (!lp2p_role()) return LP2P_BAD_STATE;
    uint8_t node[0x80] = {0};
    lp2p_sockaddr(node, LP2P_ADDRESS);
    memcpy(node + 0x24, g_lp2p.mac, sizeof g_lp2p.mac);
    return put(r, node, sizeof node);
}
static Result lp2p_ip(sf_req *r) {
    if (!lp2p_role()) return LP2P_BAD_STATE;
    uint8_t config[0x100] = {0};
    lp2p_sockaddr(config + 0x20, LP2P_ADDRESS);
    lp2p_sockaddr(config + 0x40, LP2P_MASK);
    lp2p_sockaddr(config + 0x60, LP2P_ADDRESS);
    return sf_fill(sf_out(r, 0), config, sizeof config);
}
static Result lp2p_members(sf_req *r) { return lp2p_role() ? put_u32(r, 0) : LP2P_BAD_STATE; }
// The state of the console's side: the first firmware with lp2p asks the service itself, later ones the monitor. 296 joins another console's group
#define LP2P_STATE CALL(256, lp2p_event), OK(264), CALL(272, lp2p_get_role), CALL(280, lp2p_get_advertise), CALL(281, lp2p_get_advertise), CALL(288, lp2p_get_group), \
    FAILS(296, 296, LP2P_NOT_FOUND), CALL(304, lp2p_owner), CALL(312, lp2p_ip), OK(320), CALL(328, lp2p_event), CALL(336, lp2p_members)
SF_IFACE(lp2p_network, "lp2p:network", OK(0), LP2P_STATE, OK(512), CALL(768, lp2p_create), CALL(776, lp2p_destroy), CALL(784, lp2p_set_advertise), CALL(1536, lp2p_send),
         CALL(1544, lp2p_receive), OK(1552), OK(1560));
SF_IFACE(lp2p_monitor, "lp2p:monitor", OK(0), LP2P_STATE);

typedef struct { const sf_iface *iface; } lp2p_session;
static void lp2p_close(void *state) { lp2p_leave(); free(state); }   // a client that goes away takes its group with it
static Result lp2p_new(sf_req *r) {
    pthread_once(&g_once, lp2p_events);
    lp2p_session *s = calloc(1, sizeof *s);
    if (!s) return RES_FAIL;
    s->iface = r->cmd ? &lp2p_monitor : &lp2p_network;
    r->out_move = sf_state_session(s, r->cmd ? free : lp2p_close);
    return RES_OK;
}
SF_IFACE(lp2p_creator, "lp2p:app", CALL(0, lp2p_new), CALL(8, lp2p_new));
SF_TABLE_SERVICE("lp2p:app", lp2p_creator);
