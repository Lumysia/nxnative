// Controllers of people who play along from afar (dm_hid_guest; hle_hid.c includes it where its own statics are in scope)
// A guest is a player with a controller, on the lowest player from 2 up that no controller here holds. A controller that connects here gets its usual player back: the guest moves on with
// the next state, or stops playing where every player has a controller here. Guests press through the scripted path, so a controller here never overwrites them and DM_REC leaves them out. In a one-player game they feed player 1, as every controller does
static int g_guest_player[DM_GUESTS];   // the player's index, 0: not playing; under g_guest_mu
static pthread_mutex_t g_guest_mu = PTHREAD_MUTEX_INITIALIZER;
static int guest_place(int guest) {
    uint32_t taken = 1u | atomic_load(&g_front_players);
    for (int g = 0; g < DM_GUESTS; g++) if (g != guest && g_guest_player[g]) taken |= 1u << g_guest_player[g];
    int at = g_guest_player[guest];
    if (at && !(taken >> at & 1)) return at;
    for (int p = 1; p < DM_PLAYERS; p++) if (!(taken >> p & 1)) return p;
    return 0;
}
static void guest_leave(int guest) {
    int p = g_guest_player[guest];
    if (p <= 0 || p >= DM_PLAYERS) return;
    g_guest_player[guest] = 0;
    script_set_player(p, 0, 0, 0, 0, 0);
    atomic_fetch_and(&g_script_players, ~(1u << p));
    dm_pad_players(atomic_load(&g_front_players));
    LOG("hid: guest %d left player %d", guest + 1, p + 1);
}
int dm_hid_guest(int guest, int plays, uint64_t buttons, int32_t lx, int32_t ly, int32_t rx, int32_t ry) {
    if (guest < 0 || guest >= DM_GUESTS) return 0;
    pthread_mutex_lock(&g_guest_mu);
    int p = plays ? guest_place(guest) : 0;
    if (p != g_guest_player[guest]) {
        guest_leave(guest);
        if (p) {
            g_guest_player[guest] = p;
            atomic_fetch_or(&g_script_players, 1u << p);
            dm_pad_players(atomic_load(&g_front_players));
            LOG("hid: guest %d is player %d", guest + 1, p + 1);
        }
    }
    if (p) script_set_player(p, buttons & 0xffff, lx, ly, rx, ry);
    pthread_mutex_unlock(&g_guest_mu);
    return p ? p + 1 : 0;
}
