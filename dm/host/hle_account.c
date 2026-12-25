// nn::account: durable local profiles, process-local open sessions, and the native user selector.
// Online accounts remain unavailable. DM_USER selects the preselected user (1..8, default the lowest registered); DM_USER_UIDS gives users UIDs that follow the person (hle_account_users.c);
// DM_NICK overrides user 1's nickname (otherwise stored nickname or Player / Player N).
#include "hle.h"
#include "online.h"
#include "front.h"
#include "account_users.h"
#include "sf_table.h"
#include <stdatomic.h>

typedef struct { uint64_t v[2]; } Uid;
typedef struct { uint64_t v[3]; } UserHandle;
_Static_assert(sizeof(Uid) == 16 && sizeof(UserHandle) == 24, "account ABI");
static Uid user_uid(int i) { Uid uid; dm_user_uid(i, uid.v); return uid; }
#define RES_ACC_CANCELED (124u | 1u << 9)

// The SDK's third handle word owns a session. Give each open a unique token:
// copied/stale/foreign handles must not close a different open of the same UID.
// GetUserId remains a plain copy, including handles constructed by games themselves.
typedef struct account_session { struct account_session *next; uint64_t token; int user; } account_session;
static pthread_mutex_t g_account_lock = PTHREAD_MUTEX_INITIALIZER;
static account_session *g_account_sessions;
static uint64_t g_account_token = UINT64_C(0x5553455200000000);
static int g_last_user = -1;
static unsigned g_pushed_users;   // bitmask snapshotted by PushOpenUsers for the next program (oe::ExecuteProgram)
static int g_open_popped;         // incoming DM_OPEN_USERS handoff is consumed at most once per process
static unsigned opened_users(void) {   // g_account_lock held
    unsigned mask = 0;
    for (account_session *s = g_account_sessions; s; s = s->next) mask |= 1u << s->user;
    return mask;
}
static unsigned parse_open_users(const char *text) {
    if (!text || !*text) return 0;
    unsigned mask = 0;
    for (const char *p = text; *p; p++) {
        unsigned d;
        if (*p >= '0' && *p <= '9') d = (unsigned)(*p - '0');
        else if (*p >= 'a' && *p <= 'f') d = (unsigned)(*p - 'a' + 10);
        else if (*p >= 'A' && *p <= 'F') d = (unsigned)(*p - 'A' + 10);
        else return 0;
        mask = (mask << 4) | d;
        if (mask >= (1u << DM_USERS)) return 0;
    }
    return mask;
}
unsigned dm_account_pushed_users(void) {
    pthread_mutex_lock(&g_account_lock);
    unsigned mask = g_pushed_users;
    pthread_mutex_unlock(&g_account_lock);
    return mask;
}
static int list_users(Uid *out, int max, unsigned mask) {
    int n = 0;
    for (int i = 0; out && i < DM_USERS && n < max; i++) if (mask & (1u << i)) out[n++] = user_uid(i);
    return n;
}
static void user_nickname(char *nick, int i) { dm_account_nickname(i, nick, 33); }
static Result open_user(UserHandle *h, const Uid *uid) {
    int i = dm_account_user(uid); if (i < 0) return RES_FAIL;
    account_session *s = calloc(1, sizeof *s); if (!s) return RES_FAIL;
    pthread_mutex_lock(&g_account_lock);
    s->user = i; s->token = ++g_account_token; s->next = g_account_sessions; g_account_sessions = s;
    h->v[0] = uid->v[0]; h->v[1] = uid->v[1]; h->v[2] = s->token; g_last_user = i;
    pthread_mutex_unlock(&g_account_lock); return RES_OK;
}
HLE_FORCE("_ZN2nn7account10InitializeEv", "connects to the local account service, and the SDK's own client to acc:u0", void, h_acc_Init, void) { (void)dm_account_users(); dm_sdk_open("_ZN2nn7account10InitializeEv"); }
HLE_FORCE("_ZN2nn7account13ListOpenUsersEPiPNS0_3UidEi", "only users with a live account session", Result, h_acc_ListOpen, int *n, Uid *out, int max) {
    pthread_mutex_lock(&g_account_lock); *n = list_users(out, max, opened_users()); pthread_mutex_unlock(&g_account_lock); return RES_OK;
}
HLE_FORCE("_ZN2nn7account12ListAllUsersEPiPNS0_3UidEi", "registered local users, including closed users", Result, h_acc_ListAll, int *n, Uid *out, int max) {
    unsigned mask = dm_account_users(); *n = list_users(out, max, mask); return mask ? RES_OK : RES_FAIL;
}

// Public UserSelectionSettings ABI (libnx's PselUserSelectionSettings): eight
// excluded UIDs, skip-enabled, network-required, show-skip, additional-select,
// unqualified-selectable. Selection alone never opens a user. Only an explicit
// Add user choice registers one; controller counts are not account-selection intent.
static unsigned excluded_users(const uint8_t *s) {
    unsigned mask = 0;
    for (int k = 0; s && k < DM_USERS; k++) { int i = dm_uid_user(s + 16 * k); if (i >= 0) mask |= 1u << i; }
    return mask;
}
static int selector_noninteractive(void) {
    const char *keys = getenv("DM_KEYS"), *ctl = getenv("DM_CTL");
    return !front_metal_layer() || (keys && *keys) || (ctl && *ctl);
}
// Non-interactive runs (no window, or scripted DM_KEYS / DM_CTL) cannot answer a modal picker.
// Pick an already-registered eligible user without ever creating a new profile on disk:
// prefer DM_USER if unopened, else the first unopened eligible user, else DM_USER if eligible,
// else the first eligible user (cancel if none).
static int select_user_noninteractive(const front_user *choices, int n) {
    if (n <= 0) return FRONT_USER_CANCEL;
    int pre = dm_account_preselected_user();
    int pre_open = -1, first_closed = -1;
    for (int i = 0; i < n; i++) {
        if (choices[i].slot == pre) {
            if (!choices[i].open) return pre;
            pre_open = pre;
        }
        if (!choices[i].open && first_closed < 0) first_closed = choices[i].slot;
    }
    if (first_closed >= 0) return first_closed;
    return pre_open >= 0 ? pre_open : choices[0].slot;
}
static pthread_mutex_t g_selector_lock = PTHREAD_MUTEX_INITIALIZER;
static Result select_user(Uid *out, const uint8_t *settings, int creator) {
    unsigned users = dm_account_users(); if (!users) return RES_FAIL;
    unsigned excluded = excluded_users(settings), eligible = creator ? 0 : users & ~excluded;
    // No local profile has a Nintendo Account. Never silently return one when
    // qualification is required and the game forbids unqualified users.
    if (settings && settings[0x81] && !settings[0x84]) return RES_FAIL;
    if (!creator && settings && settings[0x80] && !settings[0x83] && !excluded &&
        !(users & (users - 1)) && !settings[0x81]) { *out = user_uid(__builtin_ctz(users)); return RES_OK; }
    int fresh = -1;
    for (int i = 0; i < DM_USERS; i++) if (!((users | excluded) & (1u << i))) { fresh = i; break; }
    front_user choices[DM_USERS]; int n = 0;
    pthread_mutex_lock(&g_account_lock); unsigned opened = opened_users(); pthread_mutex_unlock(&g_account_lock);
    for (int i = 0; i < DM_USERS; i++) if (eligible & (1u << i)) {
        choices[n].slot = i; choices[n].open = !!(opened & (1u << i)); user_nickname(choices[n].nickname, i); n++;
    }
    int skip = settings && settings[0x82];
    if (!n && fresh < 0 && !skip) return RES_ACC_CANCELED;
    int auto_sel = selector_noninteractive();
    int choice = auto_sel ? select_user_noninteractive(choices, n)
                          : front_user_select(choices, n, fresh >= 0, skip);
    if (choice == FRONT_USER_SKIP && skip) { *out = (Uid){{0, 0}}; return RES_OK; }
    if (choice == FRONT_USER_CREATE && fresh >= 0) {
        if (dm_account_create_user(fresh)) return RES_FAIL;
        choice = fresh;
    } else if (choice < 0 || choice >= DM_USERS || !(eligible & (1u << choice))) return RES_ACC_CANCELED;
    *out = user_uid(choice); LOG("account user selector: user %d selected%s", choice + 1, auto_sel ? " (auto)" : ""); return RES_OK;
}
static Result show_selector(Uid *out, const void *settings, int creator) {
    // A dialog is a blocking applet: peers must still run while the player chooses.
    // Serialize only selectors; games can open/close/enumerate accounts meanwhile.
    dm_thread_native_wait(1); pthread_mutex_lock(&g_selector_lock);
    Result r = select_user(out, settings, creator);
    pthread_mutex_unlock(&g_selector_lock); dm_thread_native_wait(0); return r;
}
HLE_FORCE("_ZN2nn7account16ShowUserSelectorEPNS0_3UidERKNS0_21UserSelectionSettingsE", "native user choice, respecting excluded UIDs and skip settings", Result, h_acc_ShowSel, Uid *out, const void *settings) {
    DM_APPLET("user selector"); return show_selector(out, settings, 0);
}
// Open users handed over by the previous program through oe::ExecuteProgram (DM_OPEN_USERS).
// PopOpenUsers consumes the handoff once and opens fresh sessions in this process (never copying
// tokens from the previous process). PushOpenUsers snapshots open users in memory; oe::ExecuteProgram
// emits DM_OPEN_USERS into the next process's environment without mutating this process's environ.
HLE_FORCE("_ZN2nn7account12PopOpenUsersEPiPNS0_10UserHandleEi", "consume users handed over by the previous program", void, h_acc_PopOpen, int *n, UserHandle *out, int max) {
    unsigned mask = 0;
    pthread_mutex_lock(&g_account_lock);
    if (!g_open_popped) {
        g_open_popped = 1;
        mask = parse_open_users(getenv("DM_OPEN_USERS"));
    }
    pthread_mutex_unlock(&g_account_lock);
    int count = 0;
    for (int i = 0; out && i < DM_USERS && count < max; i++) if (mask & (1u << i)) {
        Uid uid = user_uid(i);
        if (open_user(out + count, &uid) == RES_OK) count++;
    }
    if (n) *n = count;
}
HLE_FORCE("_ZN2nn7account13PushOpenUsersEv", "snapshot current open users for the next program", void, h_acc_PushOpen, void) {
    pthread_mutex_lock(&g_account_lock);
    g_pushed_users = opened_users();
    pthread_mutex_unlock(&g_account_lock);
}
HLE_FORCE("_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE", "open a session for the launch user (returns bool)", unsigned, h_acc_TryOpenPre, UserHandle *h) {
    Uid uid = user_uid(dm_account_preselected_user());
    return open_user(h, &uid) == RES_OK;
}
// SDK 6 uses the Result; newer SDKs ignore it. Preserve that shared ABI.
HLE_FORCE("_ZN2nn7account19OpenPreselectedUserEPNS0_10UserHandleE", "open a session for the launch user", Result, h_acc_OpenPre, UserHandle *h) {
    Uid uid = user_uid(dm_account_preselected_user());
    return open_user(h, &uid);
}
HLE_FORCE("_ZN2nn7account17GetLastOpenedUserEPNS0_3UidE", "the most recently opened user (the launch user initially)", Result, h_acc_LastOpened, Uid *out) {
    pthread_mutex_lock(&g_account_lock);
    int u = g_last_user;
    pthread_mutex_unlock(&g_account_lock);
    if (u < 0) u = dm_account_preselected_user();
    *out = user_uid(u);
    return RES_OK;
}
HLE_FORCE("_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE", "open a session for a registered local user", Result, h_acc_OpenUser, UserHandle *h, const Uid *uid) { return open_user(h, uid); }
HLE_FORCE("_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", "gets the Uid from any handle, as the SDK accessor does", Result, h_acc_GetUserId, Uid *out, const UserHandle *h) {
    // FC 27 sdk+0x1c0040 copies the first 16 bytes without inspecting the session
    // word. The game's own handles (third word 2 or 8) must continue to work.
    out->v[0] = h->v[0]; out->v[1] = h->v[1]; return RES_OK;
}
HLE_FORCE("_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE", "stored nickname or Player / Player N (DM_NICK overrides user 1)", Result, h_acc_GetNick, char *nick, const Uid *uid) {
    int i = dm_account_user(uid); if (i < 0) return RES_FAIL;
    user_nickname(nick, i);
    const char *online = NULL;
    const char *room = i == dm_account_preselected_user() ? getenv("DM_ROOM_NICK") : NULL;   // the playing profile's name (the launcher keeps it to 32 bytes)
    if (room && *room && dm_account_nick_valid(room)) online = room;
    if (online) { memset(nick, 0, 33); snprintf(nick, 33, "%s", online); }
    return RES_OK;
}

// ---------- Online accounts: cut ----------
// The host has only local accounts. Return the result of cancelling the SDK account applet,
// ResultCancelledByUser (2124-0001). See "The network account check is cancelled offline" in docs/reference/services.md.
static uint64_t nsa_id(const UserHandle *h) {
    int slot = dm_uid_user(h);
    uint64_t v = dm_account_identity() ^ (uint64_t)(slot > 0 ? slot : 0);
    return v ? v : 1;
}
HLE_FORCE("_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE", "network account check: available with the player's online identity, applet cancellation for a local-only player", Result, h_acc_EnsureNsa, const UserHandle *h) { (void)h; return dm_account_identity() ? RES_OK : RES_ACC_CANCELED; }
HLE_FORCE("_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE", "network service account: the player's, with their online identity", Result, h_acc_GetNsaId, void *id, const UserHandle *h) {
    if (dm_account_identity() && id) { uint64_t v = nsa_id(h); memcpy(id, &v, sizeof v); return RES_OK; }
    return RES_FAIL;
}
HLE_FORCE("_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE", "network service account token, out of scope; cut", Result, h_acc_LoadTok, uint64_t *n, char *buf, uint64_t sz, const UserHandle *h) {
    if (dm_online_enabled()) return dm_online_id_token(nsa_id(h), dm_uid_hi(), n, buf, sz) ? RES_FAIL : RES_OK;
    if (n) *n = 0; return RES_FAIL;
}
// The membership notice applet: with an online identity there is no membership to ask for, so the applet returns at once
HLE_FORCE("_ZN2nn7account40ShowLicenseRequirementsForNetworkServiceERKNS0_10UserHandleE", "online membership notice applet; nothing to show with an online identity, cut otherwise", Result, h_acc_ShowLic, const UserHandle *h) {
    (void)h; return dm_account_identity() ? RES_OK : RES_FAIL;
}
HLE_FORCE("_ZN2nn7account40ShowLicenseRequirementsForNetworkServiceERKNS0_10UserHandleERKNS_3err9ErrorCodeE", "online membership notice applet for an error; as without one", Result, h_acc_ShowLicErr, const UserHandle *h, const void *err) {
    (void)err; return h_acc_ShowLic(h);
}
// The Nintendo Account's cached profile (birthday, country): no Nintendo Account is linked on the host, so loading fails and the game skips its getters (Big Brain Academy: Brain vs. Brain, main+0xab8bc)
HLE_FORCE("_ZN2nn7account29LoadCachedNintendoAccountInfoEPNS0_25CachedNintendoAccountInfoERKNS0_10UserHandleEPvm", "cached Nintendo Account info: none linked, fails", Result, h_acc_LoadNaInfo,
          void *info, const UserHandle *h, void *buf, uint64_t sz) { (void)info; (void)h; (void)buf; (void)sz; return RES_FAIL; }

// AsyncContext / NintendoAccountAuthorizationRequestContext: no request is sent, the completion event fires immediately, and the result is always failure.
// AsyncContext is built by the SDK's own constructor, which is not taken over: it writes the class's vtable and nulls the IPC object pointer at +0x18, and sends
// nothing (SDK 19.3.11: sdk+0x1ad6c8). No interface below sets that pointer, so the SDK's destructor, reached through the vtable, finds no session to close.
// The object is polymorphic: Pokémon Friends' C# binding deletes it from nn.account.AsyncContext's finalizer through the virtual deleting destructor, inlined
// in main (main+0x5b64f0), which the D1Ev takeover below never sees. A host constructor that wrote no memory left the allocator's bytes in the vtable word,
// and that call jumped through them (docs/reference/services.md, "An account AsyncContext needs its SDK constructor").
// NintendoAccountAuthorizationRequestContext has no vtable: its constructor writes no memory, and its contents are read and written only by the interfaces below.
HLE_FORCE("_ZN2nn7account44EnsureNetworkServiceAccountIdTokenCacheAsyncEPNS0_12AsyncContextERKNS0_10UserHandleE", "network service account token, out of scope; cut", Result, h_acc_EnsureTokAsync, void *ctx, const UserHandle *h) { (void)ctx; (void)h; return dm_online_enabled() ? RES_OK : RES_FAIL; }
// The Nintendo Switch Online licence check (Pokémon Scarlet and Violet, before Internet play). The SDK's LoadNetworkServiceLicenseInfoAsync reads the handle's third
// word as its account service object and calls through it, and the third word is our session token: it faulted at sdk+0xa354. The context is an
// AsyncContext whose IPC object stays null, so its kind getter, which calls through that object, is taken over too. Online, the user holds the licence (kind 1).
HLE_FORCE("_ZN2nn7account34LoadNetworkServiceLicenseInfoAsyncEPNS0_37AsyncNetworkServiceLicenseInfoContextERKNS0_10UserHandleE", "online licence check; licensed online, fails otherwise", Result, h_acc_LicenseAsync, void *ctx, const UserHandle *h) {
    (void)ctx; (void)h; return dm_online_enabled() ? RES_OK : RES_FAIL;
}
HLE_FORCE("_ZN2nn7account37AsyncNetworkServiceLicenseInfoContext28GetNetworkServiceLicenseKindEv", "online licence kind: 1 (licensed) online, 0 otherwise", uint32_t, h_acc_LicenseKind, void *self) {
    (void)self; return dm_online_enabled() ? 1u : 0u;
}
HLE_FORCE("_ZN2nn7account12AsyncContext14GetSystemEventEPNS_2os11SystemEventE", "async completion event; fires immediately", Result, h_acc_AcGetEv, void *self, void *ev) { (void)self; hle_signal_system_event(ev); return RES_OK; }
HLE_FORCE("_ZN2nn7account12AsyncContext9GetResultEv", "async result; networking is cut, always fails", Result, h_acc_AcGetRes, void *self) { (void)self; return dm_online_enabled() ? RES_OK : RES_FAIL; }
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContextC1Ev", "Nintendo Account authorization, out of scope; the constructor writes no memory", void, h_acc_NaCtor, void *self) { (void)self; }
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContextD1Ev", "Nintendo Account authorization, out of scope", void, h_acc_NaDtor, void *self) { (void)self; }
HLE_FORCE("_ZN2nn7account41CreateNintendoAccountAuthorizationRequestEPNS0_42NintendoAccountAuthorizationRequestContextERKNS0_10UserHandleERKNS0_45NintendoAccountAuthorizationRequestParametersEPvm",
          "Nintendo Account authorization, out of scope; cut", Result, h_acc_NaCreate, void *ctx, const UserHandle *h, const void *prm, void *buf, uint64_t sz) {
    (void)ctx; (void)h; (void)prm; (void)buf; (void)sz; return RES_FAIL;
}
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContext14GetSystemEventEPNS_2os11SystemEventE", "authorization completion event; fires immediately", Result, h_acc_NaGetEv, void *self, void *ev) { (void)self; hle_signal_system_event(ev); return RES_OK; }
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContext34GetResultWithInteractionIfRequiredEv", "authorization result; always fails", Result, h_acc_NaGetRes, void *self) { (void)self; return RES_FAIL; }
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContext10GetIdTokenEPmPcm", "authorization token; always fails", Result, h_acc_NaGetTok, void *self, uint64_t *n, char *buf, uint64_t sz) {
    (void)self; (void)buf; (void)sz; if (n) *n = 0; return RES_FAIL;
}
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContext20GetAuthorizationCodeEPmPcm", "authorization code; always fails", Result, h_acc_NaGetCode, void *self, uint64_t *n, char *buf, uint64_t sz) {
    (void)self; (void)buf; (void)sz; if (n) *n = 0; return RES_FAIL;
}
HLE_FORCE("_ZN2nn7account42NintendoAccountAuthorizationRequestContext8GetStateEPmPcm", "authorization state string; always fails", Result, h_acc_NaGetState, void *self, uint64_t *n, char *buf, uint64_t sz) {
    (void)self; (void)buf; (void)sz; if (n) *n = 0; return RES_FAIL;
}

// ---------- Account interfaces used by newer SDKs: user enumeration / existence / profile image, the remaining AsyncContext members ----------
HLE_FORCE("_ZN2nn7account12GetUserCountEPi", "number of registered local users", Result, h_acc_UserCount, int *n) {
    unsigned mask = dm_account_users(); *n = __builtin_popcount(mask); return mask ? RES_OK : RES_FAIL;
}
HLE_FORCE("_ZN2nn7account18ListQualifiedUsersEPiPNS0_3UidEi", "local users qualified for offline play", Result, h_acc_ListQual, int *n, Uid *out, int max) { return h_acc_ListAll(n, out, max); }
HLE_FORCE("_ZN2nn7account16GetUserExistenceEPbRKNS0_3UidE", "whether the UID is registered", Result, h_acc_Exists, uint8_t *out, const Uid *uid) { *out = dm_account_user(uid) >= 0; return RES_OK; }
HLE_FORCE("_ZN2nn7account15ShowUserCreatorEv", "native user creation, persisted before returning", Result, h_acc_ShowCreator, void) { DM_APPLET("user creator"); Uid uid; return show_selector(&uid, NULL, 1); }
// Every user on a console has a profile image, a 256x256 JPEG, and games decode it without checking the Result: Burnout Paradise Remastered handed the empty buffer of a failed load to
// nn::image::JpegDecoder, which asserted (GitHub issue #1118). The local user's is a plain 256x256 baseline JPEG (670 bytes); the size is the image's, the copy what the buffer holds
static const char k_profile_jpeg[] =
    "\xff\xd8\xff\xe0\x00\x10\x4a\x46\x49\x46\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00\xff\xdb\x00\x43\x00\x08\x06\x06\x07\x06\x05\x08\x07\x07\x07\x09\x09\x08\x0a\x0c"
    "\x14\x0d\x0c\x0b\x0b\x0c\x19\x12\x13\x0f\x14\x1d\x1a\x1f\x1e\x1d\x1a\x1c\x1c\x20\x24\x2e\x27\x20\x22\x2c\x23\x1c\x1c\x28\x37\x29\x2c\x30\x31\x34\x34\x34\x1f\x27"
    "\x39\x3d\x38\x32\x3c\x2e\x33\x34\x32\xff\xdb\x00\x43\x01\x09\x09\x09\x0c\x0b\x0c\x18\x0d\x0d\x18\x32\x21\x1c\x21\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32"
    "\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\x32\xff\xc0"
    "\x00\x11\x08\x01\x00\x01\x00\x03\x01\x22\x00\x02\x11\x01\x03\x11\x01\xff\xc4\x00\x15\x00\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x05"
    "\xff\xc4\x00\x14\x10\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\xc4\x00\x15\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x05\xff\xc4\x00\x14\x11\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\xda\x00\x0c\x03\x01\x00\x02\x11\x03\x11\x00\x3f"
    "\x00\x8e\x02\xe2\x50\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x3f\xff\xd9";
// In a room the launcher gives user 1 the player's picture as a 256x256 JPEG (DM_ROOM_PICTURE), so the other players see who they play with; a file that is
// not a JPEG or is over 128 KiB (a console's limit for a profile image) keeps the plain one. Read once.
static uint8_t *g_room_picture;
static size_t g_room_picture_size;
static void read_room_picture(void) {
    const char *path = getenv("DM_ROOM_PICTURE");
    FILE *f = path && *path ? fopen(path, "rb") : NULL;
    if (!f) return;
    uint8_t *buf = malloc(131072 + 1);
    size_t got = buf ? fread(buf, 1, 131072 + 1, f) : 0;
    fclose(f);
    if (buf && got >= 4 && got <= 131072 && buf[0] == 0xff && buf[1] == 0xd8 && buf[got - 2] == 0xff && buf[got - 1] == 0xd9) { g_room_picture = buf; g_room_picture_size = got; }
    else { free(buf); LOG("[RED] account: DM_ROOM_PICTURE %s is not a JPEG of at most 128 KiB, the plain profile image stays", path); }
}
static const uint8_t *room_picture(size_t *len) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, read_room_picture);
    *len = g_room_picture_size;
    return g_room_picture;
}
HLE_FORCE("_ZN2nn7account16LoadProfileImageEPmPvmRKNS0_3UidE", "user profile image: the local user's, a plain 256x256 JPEG", Result, h_acc_LoadImage, uint64_t *n, void *buf, uint64_t sz, const Uid *uid) {
    const uint8_t *image = (const uint8_t *)k_profile_jpeg; uint64_t len = sizeof k_profile_jpeg - 1;
    size_t room_len = 0; const uint8_t *room = dm_account_user(uid) == dm_account_preselected_user() ? room_picture(&room_len) : NULL;
    if (room) { image = room; len = room_len; }
    if (buf) memcpy(buf, image, sz < len ? sz : len);
    if (n) *n = len; return RES_OK;
}
// The save-data thumbnail is what the system's data management screen shows next to a save (The Great Ace Attorney Chronicles, SDK 10); the host has no such screen and keeps none
HLE_FORCE("_ZN2nn7account27StoreSaveDataThumbnailImageERKNS0_3UidEPKvm", "save-data thumbnail for the system's data management screen; the host keeps none", Result, h_acc_StoreThumb, const Uid *uid, const void *img, uint64_t n) {
    (void)uid; (void)img; (void)n; return RES_OK;
}
HLE_FORCE("_ZN2nn7account28DeleteSaveDataThumbnailImageERKNS0_3UidE", "save-data thumbnail; the host keeps none", Result, h_acc_DeleteThumb, const Uid *uid) { (void)uid; return RES_OK; }
HLE_FORCE("_ZN2nn7account32IsNetworkServiceAccountAvailableEPbRKNS0_10UserHandleE", "network service account: available with the player's online identity", Result, h_acc_NsaAvail, uint8_t *out, const UserHandle *h) { (void)h; *out = (uint8_t)(dm_account_identity() != 0);
    static _Atomic int told;
    if (*out && !atomic_exchange(&told, 1)) LOG("account: the network service account is the player's online identity");
    return RES_OK;
}
HLE_FORCE("_ZN2nn7account9CloseUserERKNS0_10UserHandleE", "close exactly this session; other opens remain live", void, h_acc_CloseUser, const UserHandle *h) {
    if (!h) return;
    int user = dm_uid_user(h);
    pthread_mutex_lock(&g_account_lock);
    account_session **p = &g_account_sessions;
    while (*p && ((*p)->token != h->v[2] || (*p)->user != user)) p = &(*p)->next;
    if (*p) { account_session *s = *p; *p = s->next; free(s); }
    pthread_mutex_unlock(&g_account_lock);
}
HLE_FORCE("_ZN2nn7account12AsyncContext6CancelEv", "async context cancel; no request", Result, h_acc_AcCancel, void *self) { (void)self; return RES_OK; }
HLE_FORCE("_ZN2nn7account12AsyncContext7HasDoneEPb", "async context: always done", Result, h_acc_AcHasDone, void *self, uint8_t *done) { (void)self; *done = 1; return RES_OK; }
HLE_FORCE("_ZN2nn7account12AsyncContextD1Ev", "async context destructor; no session to close", void, h_acc_AcDtor, void *self) { (void)self; }
HLE_FORCE("_ZN2nn7account12AsyncContextaSEOS1_", "async context move assignment; the object holds no host state", void *, h_acc_AcMove, void *self, void *other) { (void)other; return self; }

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
