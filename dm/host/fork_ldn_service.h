// The wireless switch, and ldn:u by name (hle_ldn.c includes it where its own statics are in scope)
// The console's wireless switch, as nifm and the system settings report it: on where local wireless runs (DM_NETWORK=lan or vlan), else off as in airplane mode.
HLE_FORCE("_ZN2nn4nifm30IsWirelessCommunicationEnabledEv", "wireless communication: on under DM_NETWORK=lan or vlan, else off (airplane mode)", unsigned, h_nifm_WirelessOn, void) {
    return dm_net_local_play() ? 1u : 0u;
}
HLE_FORCE("_ZN2nn8settings6system20IsWirelessLanEnabledEv", "wireless LAN setting: on under DM_NETWORK=lan or vlan, else off (airplane mode)", unsigned, h_set_WlanOn, void) {
    return dm_net_local_play() ? 1u : 0u;
}
// The console leaves local play on its own, before the process ends (front_gpu_lost on iOS) or when its room is gone and the game plays on (DM_VLAN_OFFLINE): the access
// point's or the station's thread stops and closes its sockets, as DestroyNetwork and Disconnect do, so the other consoles see it leave instead of going quiet until they
// time out. The state event fires, the game reads None, and from then on every call answers wireless off, as a console switched to airplane mode
static void ldn_leave(ldn_ctx *ctx, const char *why) {
    dm_host_mutex_lock(&ctx->mu);
    int st = ctx->state;
    void *ev = ctx->state_ev;
    pthread_mutex_unlock(&ctx->mu);
    if (st == LDN_NONE) return;
    ldn_fini(ctx);
    if (ev) hle_signal_system_event(ev);
    LOG("local wireless: left (%s; it was %s)", why, st == LDN_AP_CREATED ? "hosting a network" : st == LDN_STA_CONNECTED ? "in a network" : "not in a network");
}
void dm_ldn_leave(const char *why) { ldn_leave(&g_ldn, why); }
// The session's end: the other consoles see this one leave, and the access point's or station's thread and sockets are given back. At DM_END_WAKE, so a guest thread waiting in a
// connect or a scan returns before the guest threads are paused; again at DM_END_STOP, for a network the game began in between (leaving one that is left does nothing)
static void ldn_wake(void) { ldn_leave(&g_ldn, "the session ended"); }
static void ldn_end(void) { ldn_leave(&g_ldn, "the session ended"); }
static void ldn_end_with_session(void) { dm_end_on(DM_END_WAKE, "local wireless", ldn_wake); dm_end_on(DM_END_STOP, "local wireless", ldn_end); }

// The SDK's own client asks ldn:u for the same (ldn_sv_open below), and is what its functions the host does not take over use: the radio's settings, action frames, older overloads
static atomic_int g_ldn_own;
static Result ldn_own_open(void) {
    Result (*own)(void) = (Result (*)(void))dm_sdk_own("_ZN2nn3ldn10InitializeEv");
    Result r = own ? own() : ldn_init(&g_ldn);
    atomic_store(&g_ldn_own, own && !r);
    static atomic_int told;
    if (dm_net_local_play() && !atomic_exchange(&told, 1)) LOG("ldn: Initialize for local play (%s): 0x%x", dm_net_vlan() ? "vlan" : "lan", (unsigned)r);
    return r;
}
static void ldn_own_close(void) {
    void (*own)(void) = (void (*)(void))dm_sdk_own("_ZN2nn3ldn8FinalizeEv");
    if (atomic_exchange(&g_ldn_own, 0) && own) own();
    ldn_fini(&g_ldn);
}

// ---------- ldn:u by name ----------
// For a client of its own ([LDN services](https://switchbrew.org/wiki/LDN_services)): the same console in the same room as the nn::ldn functions above
typedef struct { const sf_iface *iface; int opened; } ldn_client_session;
static uint8_t g_ldn_sv_ev;   // the key the service's state event is bound to (hle_new_bound_event)
static uint32_t g_ldn_sv_read;
static pthread_once_t g_ldn_sv_once = PTHREAD_ONCE_INIT;
static void ldn_sv_event(void) { g_ldn_sv_read = hle_new_bound_event(&g_ldn_sv_ev); }

static Result ldn_sv_state(sf_req *r) { return put_u32(r, (uint32_t)h_ldn_State()); }
static Result ldn_sv_info(sf_req *r) {   // 1, and 101 with each node's changes
    ldn_netinfo info; ldn_node_update changes[8] = {0};
    sf_span nodes = r->cmd == 101 ? sf_out(r, 1) : (sf_span){0};
    int n = (int)(nodes.size / sizeof *changes);
    Result res = ldn_get_netinfo(&g_ldn, &info, r->cmd == 101 ? changes : NULL, n > 8 ? 8 : n);
    if (!res && n) res = sf_fill(nodes, changes, (size_t)(n > 8 ? 8 : n) * sizeof *changes);
    return res ? res : sf_fill(sf_out(r, 0), &info, sizeof info);
}
static Result ldn_sv_address(sf_req *r) { uint32_t a[2] = {0}; Result res = h_ldn_Ip(&a[0], &a[1]); return res ? res : put(r, a, sizeof a); }
static Result ldn_sv_reason(sf_req *r) { return put(r, &(int16_t){(int16_t)h_ldn_DiscReason()}, 2); }
static Result ldn_sv_security(sf_req *r) { ldn_secprm p; Result res = h_ldn_SecPrm(&p); return res ? res : put(r, &p, sizeof p); }
static Result ldn_sv_config(sf_req *r) { ldn_netcfg c; Result res = h_ldn_NetCfg(&c); return res ? res : put(r, &c, sizeof c); }
static Result ldn_sv_attach(sf_req *r) {
    pthread_once(&g_ldn_sv_once, ldn_sv_event);
    h_ldn_Attach(&g_ldn_sv_ev);
    return (r->out_copy = hle_dup_readable_handle(g_ldn_sv_read)) ? RES_OK : SF_R(1, 105);
}
static Result ldn_sv_scan(sf_req *r) {
    struct { int16_t channel, pad[3]; ldn_filter filter; } in; args(r, &in, sizeof in);
    sf_span to = sf_out(r, 0);
    int found = 0, room = (int)(to.size / sizeof(ldn_netinfo));
    if (room) dm_guest_write_prepare(to.p, to.size);
    Result res = ldn_scan(&g_ldn, (void *)to.p, &found, room, &in.filter, r->cmd == 103);
    return res ? res : put(r, &(int16_t){(int16_t)found}, 2);
}
static Result ldn_sv_create(sf_req *r) {
    struct { ldn_seccfg sec; ldn_usercfg user; uint32_t pad; ldn_netcfg cfg; } in; args(r, &in, sizeof in);
    return h_ldn_Create(&in.cfg, &in.sec, &in.user);
}
static Result ldn_sv_create_private(sf_req *r) {
    struct { ldn_seccfg sec; uint8_t prm[sizeof(ldn_secprm)]; ldn_usercfg user; uint32_t pad; ldn_netcfg cfg; } in; args(r, &in, sizeof in);
    ldn_secprm prm; memcpy(&prm, in.prm, sizeof prm);
    return h_ldn_CreateP(&in.cfg, &in.sec, &prm, &in.user, 0, NULL);
}
static Result ldn_sv_connect(sf_req *r) {
    struct { ldn_seccfg sec; ldn_usercfg user; int32_t version, option; } in; args(r, &in, sizeof in);
    sf_span from = sf_in(r, 0);
    ldn_netinfo info;
    if (from.size < sizeof info) return LDN_RES_INVALID_ARG;
    memcpy(&info, from.p, sizeof info);
    return h_ldn_Connect(&info, &in.sec, &in.user, in.version, in.option);
}
static Result ldn_sv_connect_private(sf_req *r) {
    struct { ldn_seccfg sec; uint8_t prm[sizeof(ldn_secprm)]; ldn_usercfg user; int32_t version, option; uint32_t pad; ldn_netcfg cfg; } in; args(r, &in, sizeof in);
    ldn_secprm prm; memcpy(&prm, in.prm, sizeof prm);
    return h_ldn_ConnectP(&in.cfg, &in.sec, &prm, &in.user, in.version, in.option);
}
static uint32_t ldn_sv_word(const sf_req *r) { uint32_t v; args(r, &v, sizeof v); return v; }
static Result ldn_sv_restrict(sf_req *r) { return h_ldn_WirelessControllerRestriction((int)ldn_sv_word(r)); }
static Result ldn_sv_protocol(sf_req *r) { return h_ldn_SetProtocol(ldn_sv_word(r)); }
static Result ldn_sv_open_ap(sf_req *r) { (void)r; return h_ldn_OpenAp(); }
static Result ldn_sv_close_ap(sf_req *r) { (void)r; return h_ldn_CloseAp(); }
static Result ldn_sv_destroy(sf_req *r) { (void)r; return h_ldn_Destroy(); }
static Result ldn_sv_reject(sf_req *r) { return h_ldn_Reject(ldn_sv_word(r)); }
static Result ldn_sv_advertise(sf_req *r) { sf_span d = sf_in(r, 0); return h_ldn_Adv(d.p, d.size); }
static Result ldn_sv_policy(sf_req *r) { return h_ldn_Policy((int)(ldn_sv_word(r) & 0xff)); }
static Result ldn_sv_filter(sf_req *r) { uint64_t mac = 0; args(r, &mac, sizeof(ldn_mac)); return h_ldn_Filter(mac); }
static Result ldn_sv_clear_filter(sf_req *r) { (void)r; return h_ldn_ClearFilter(); }
static Result ldn_sv_open_station(sf_req *r) { (void)r; return h_ldn_OpenSta(); }
static Result ldn_sv_close_station(sf_req *r) { (void)r; return h_ldn_CloseSta(); }
static Result ldn_sv_disconnect(sf_req *r) { (void)r; return h_ldn_Disc(); }
static Result ldn_sv_open(sf_req *r) { Result res = ldn_init(&g_ldn); if (!res) ((ldn_client_session *)r->state)->opened = 1; return res; }
static Result ldn_sv_finish(sf_req *r) { ldn_fini(&g_ldn); ((ldn_client_session *)r->state)->opened = 0; return RES_OK; }
// The radio's own settings (audio policy, operation mode, home channel, transmission power): taken, since the LAN carries the room
static Result ldn_sv_radio(sf_req *r) { (void)r; return h_nifm_WirelessOn() ? RES_OK : LDN_RES_WIRELESS_OFF; }
// Action frames are raw radio frames between consoles that share no room, which ldn_mitm's protocol has nothing for
static Result ldn_sv_frames(sf_req *r) {
    if (!h_nifm_WirelessOn()) return LDN_RES_WIRELESS_OFF;
    static atomic_int once;
    if (!atomic_exchange(&once, 1)) LOG("[RED] ldn:u: command %u uses action frames, which local play over the LAN does not carry; answered with 0x%x", r->cmd, (unsigned)LDN_RES_INVALID_STATE);
    return LDN_RES_INVALID_STATE;
}
SF_IFACE(ldn_communication, "ldn:user", CALL(0, ldn_sv_state), CALL(1, ldn_sv_info), CALL(2, ldn_sv_address), CALL(3, ldn_sv_reason), CALL(4, ldn_sv_security), CALL(5, ldn_sv_config),
         CALL(100, ldn_sv_attach), CALL(101, ldn_sv_info), CALL(102, ldn_sv_scan), CALL(103, ldn_sv_scan), CALL(104, ldn_sv_restrict), CALL(105, ldn_sv_radio), CALL(106, ldn_sv_protocol),
         CALL(200, ldn_sv_open_ap), CALL(201, ldn_sv_close_ap), CALL(202, ldn_sv_create), CALL(203, ldn_sv_create_private), CALL(204, ldn_sv_destroy), CALL(205, ldn_sv_reject),
         CALL(206, ldn_sv_advertise), CALL(207, ldn_sv_policy), CALL(208, ldn_sv_filter), CALL(209, ldn_sv_clear_filter),
         CALL(300, ldn_sv_open_station), CALL(301, ldn_sv_close_station), CALL(302, ldn_sv_connect), CALL(303, ldn_sv_connect_private), CALL(304, ldn_sv_disconnect),
         CALL(400, ldn_sv_open), CALL(401, ldn_sv_finish), CALL(402, ldn_sv_open), CALL(403, ldn_sv_radio),
         CALL(500, ldn_sv_frames), CALL(501, ldn_sv_frames), CALL(502, ldn_sv_frames), CALL(503, ldn_sv_frames), CALL(505, ldn_sv_radio), CALL(600, ldn_sv_radio), CALL(601, ldn_sv_radio));
SF_IFACE(ldn_monitor, "ldn:process", OK(0));
static void ldn_sv_close(void *state) { ldn_client_session *s = state; if (s->opened) ldn_fini(&g_ldn); free(s); }   // a client that goes away leaves its room
static Result ldn_sv_new(sf_req *r) {
    ldn_client_session *s = calloc(1, sizeof *s);
    if (!s) return RES_FAIL;
    s->iface = &ldn_communication;
    r->out_move = sf_state_session(s, ldn_sv_close);
    return RES_OK;
}
SF_IFACE(ldn_creator, "ldn:u", CALL(0, ldn_sv_new), OBJECT(1, ldn_monitor));
SF_TABLE_SERVICE("ldn:u", ldn_creator);
uint64_t dm_ldn_communication_id(void);   // hle_lp2p_sv.c
uint64_t dm_ldn_communication_id(void) { return ldn_resolve_lcid(&g_ldn, UINT64_MAX); }

#pragma pop_macro("RES_FAIL")
#undef setsockopt
#undef bind
#undef listen
#undef close
#undef accept
#undef connect
#undef recvfrom
#undef sendto
#undef sendmsg
#undef dm_net_lan_isolated
#undef dm_net_ipconfig
#undef dm_net_lan_peer_interface
#undef dm_net_lan_peer_addresses
