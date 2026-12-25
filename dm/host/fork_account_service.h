// acc:u0 by name (hle_account.c includes it where its own statics are in scope)
// ---------- acc:u0, for clients that open the service themselves: the functions above, as its commands (https://switchbrew.org/wiki/Account_services) ----------
enum { ACC_NO_USER = SF_R(124, 100), ACC_NO_LICENCE_KIND = SF_R(124, 400) };
typedef struct { const sf_iface *iface; UserHandle user; } acc_object;   // a profile, or a manager, which keeps its user open as a UserHandle does
static void acc_put_nickname(char out[32], const Uid *uid) {
    char nick[33] = {0};
    h_acc_GetNick(nick, uid);
    memcpy(out, nick, 32);
}
static Result acc_put_users(sf_req *r, int n, const Uid users[10]) {   // a fixed array, empty places zero
    (void)n;
    return sf_fill(sf_out(r, 0), users, 10 * sizeof *users);
}
static Result acc_user_count(sf_req *r) { int n = 0; h_acc_UserCount(&n); return put_u32(r, (uint32_t)n); }
static Result acc_user_exists(sf_req *r) { Uid uid; args(r, &uid, sizeof uid); return put_u32(r, dm_account_user(&uid) >= 0); }
static Result acc_all_users(sf_req *r) { Uid users[10] = {0}; int n = 0; h_acc_ListAll(&n, users, 10); return acc_put_users(r, n, users); }
static Result acc_open_users(sf_req *r) { Uid users[10] = {0}; int n = 0; h_acc_ListOpen(&n, users, 10); return acc_put_users(r, n, users); }
static Result acc_no_users(sf_req *r) { Uid users[10] = {0}; return acc_put_users(r, 0, users); }
static Result acc_last_user(sf_req *r) { Uid uid = {0}; h_acc_LastOpened(&uid); return put(r, &uid, sizeof uid); }
static Result acc_only_user(sf_req *r) {   // the user when there is no choice to make, else none
    Uid users[2] = {0}, none = {0};
    int n = 0;
    h_acc_ListAll(&n, users, 2);
    return put(r, n == 1 ? &users[0] : &none, sizeof none);
}
static Result acc_profile_base(sf_req *r) {   // {Uid, when it was edited, the nickname}
    const acc_object *o = r->state;
    struct { Uid uid; uint64_t edited; char nick[32]; } base = {.uid = {{o->user.v[0], o->user.v[1]}}, .edited = 1546300800};
    acc_put_nickname(base.nick, &base.uid);
    return put(r, &base, sizeof base);
}
static Result acc_profile(sf_req *r) { sf_span data = sf_out(r, 0); if (data.size) sf_fill(data, "", 0); return acc_profile_base(r); }   // its user data (the icon's Mii and colour) is zero
static Result acc_image(sf_req *r) {
    const acc_object *o = r->state;
    sf_span to = r->cmd == 11 ? sf_out(r, 0) : (sf_span){0};
    uint64_t size = 0;
    if (to.size) dm_guest_write_prepare(to.p, to.size);
    Result result = h_acc_LoadImage(&size, to.size ? to.p : NULL, to.size, (const Uid *)&o->user);
    if (r->cmd == 11 && size > to.size) size = to.size;
    return result ? result : put_u32(r, (uint32_t)size);
}
static Result acc_digest(sf_req *r) {   // changes with what the profile shows
    struct { Uid uid; char nick[32]; } shown = {0};
    args(r, &shown.uid, sizeof shown.uid);
    if (dm_account_user(&shown.uid) < 0) return ACC_NO_USER;
    acc_put_nickname(shown.nick, &shown.uid);
    uint64_t digest[2] = {UINT64_C(0xcbf29ce484222325), UINT64_C(0x84222325cbf29ce4)};
    for (size_t k = 0; k < sizeof shown; k++) digest[k & 1] = (digest[k & 1] ^ ((const uint8_t *)&shown)[k]) * UINT64_C(0x100000001b3);
    return put(r, digest, sizeof digest);
}
SF_IFACE(acc_profile_commands, "acc:profile", CALL(0, acc_profile), CALL(1, acc_profile_base), CALL(10, acc_image), CALL(11, acc_image));

// Requests are over when they are made: they succeed with the player's online identity, and fail as the functions above without one
static Result acc_async_result(sf_req *r) { (void)r; return h_acc_AcGetRes(NULL); }
static Result acc_licence_kind(sf_req *r) { return dm_online_enabled() ? put_u32(r, h_acc_LicenseKind(NULL)) : ACC_NO_LICENCE_KIND; }
SF_IFACE(acc_async, "acc:async", CALL(0, finished), OK(1), CALL(2, one), CALL(3, acc_async_result), CALL(100, acc_licence_kind));

static Result acc_available(sf_req *r) { return h_acc_EnsureNsa(&((acc_object *)r->state)->user); }
static Result acc_network_id(sf_req *r) {
    uint64_t id = 0;
    Result result = h_acc_GetNsaId(&id, &((acc_object *)r->state)->user);
    return result ? result : put_u64(r, id);
}
static Result acc_token(sf_req *r) {
    sf_span to = sf_out(r, 0);
    uint64_t size = 0;
    if (to.size) dm_guest_write_prepare(to.p, to.size);
    Result result = h_acc_LoadTok(&size, (char *)to.p, to.size, &((acc_object *)r->state)->user);
    return result ? result : put_u32(r, (uint32_t)size);
}
SF_IFACE(acc_guest_login, "acc:guest", FAILS(0, 21, RES_ACC_CANCELED));
SF_IFACE(acc_manager_commands, "acc:manager",
    CALL(0, acc_available), CALL(1, acc_network_id), OBJECT(2, acc_async), CALL(3, acc_token), CALL(4, acc_token), FAILS(130, 130, RES_FAIL), FAILS(150, 150, RES_FAIL), OK(160),
    OBJECT(170, acc_async));
static void acc_profile_close(void *state) { free(state); }
static void acc_manager_close(void *state) { h_acc_CloseUser(&((acc_object *)state)->user); free(state); }
static Result acc_get_profile(sf_req *r) {
    acc_object *o = calloc(1, sizeof *o);
    if (!o) die("account: out of memory for a profile");
    o->iface = &acc_profile_commands;
    args(r, &o->user, sizeof(Uid));
    if (dm_account_user(&o->user) < 0) { free(o); return ACC_NO_USER; }
    r->out_move = sf_state_session(o, acc_profile_close);
    return RES_OK;
}
static Result acc_get_manager(sf_req *r) {
    Uid uid;
    acc_object *o = calloc(1, sizeof *o);
    if (!o) die("account: out of memory for a manager");
    o->iface = &acc_manager_commands;
    args(r, &uid, sizeof uid);
    if (open_user(&o->user, &uid)) { free(o); return ACC_NO_USER; }
    r->out_move = sf_state_session(o, acc_manager_close);
    return RES_OK;
}
SF_IFACE(acc_session, "acc:session", OK(999));
SF_IFACE(acc_application, "acc:u0",
    CALL(0, acc_user_count), CALL(1, acc_user_exists), CALL(2, acc_all_users), CALL(3, acc_open_users), CALL(4, acc_last_user), CALL(5, acc_get_profile), CALL(6, acc_digest),
    OK(50), CALL(51, acc_only_user), CALL(52, acc_only_user), CALL(60, acc_no_users), OBJECT(99, acc_session), OK(100), CALL(101, acc_get_manager), OBJECT_RANGE(102, 103, acc_async),
    OKS(110, 111), OBJECT(120, acc_guest_login), CALL(130, acc_get_manager), CALL(131, acc_no_users), OK(140), CALL(141, acc_all_users), OK(150), OK(160));
SF_TABLE_SERVICE("acc:u0", acc_application);
