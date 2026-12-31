// The tests of what this fork adds to hle_hid.c; t_hid.c includes them where its helpers are in scope, and runs them last
static void other_styles(void) {
    uint8_t gc[2 * NPAD_GC_STATE]; NpadState nes[3]; uint32_t id = 0;
    memset(gc, 0xff, sizeof gc); memset(nes, 0xff, sizeof nes);
    CHECK(h_hid_StatesGc(gc, 2, &id) == 2 && h_hid_StatesLark(nes, 2, &id) == 2 && h_hid_StatesGc(gc, 0, &id) == 0, "states of styles the host offers no controller in");
    int left = 0; for (int s = 0; s < 2; s++) for (int k = 8; k < NPAD_GC_STATE; k++) left |= gc[s * NPAD_GC_STATE + k];
    CHECK(!left && !nes[1].attributes && !nes[1].buttons && *(uint8_t *)&nes[2] == 0xff, "read as not connected, within the caller's array");
}

static void t_guests(void) {
    g_mode = 1; ids((uint32_t[]){0, 1, 2, 3}, 4); h_hid_SetStyles(0xffffffffu); dm_pad_players(1);
    dm_joy_attach(0, 0); dm_joy_set(0, 0, 0, 0, 0); dm_joy_set(0, 1, 0, 0, 0); dm_pad_set_player(0, 0, 0, 0, 0, 0); npad_of(0, STYLE_FULLKEY);   // player 1 lets go of the test before
    CHECK(dm_hid_guest(0, 1, DM_BTN_A, 300, 0, 0, 0) == 2 && dm_hid_guest(3, 1, DM_BTN_X, 0, 0, 0, 0) == 3, "guests are the next players");
    CHECK(buttons_of(1, STYLE_FULLKEY) == DM_BTN_A && buttons_of(2, STYLE_FULLKEY) == DM_BTN_X && npad_of(0, STYLE_FULLKEY).buttons == 0, "each guest presses on a player of its own");
    dm_pad_players(3);
    CHECK(dm_hid_guest(0, 1, DM_BTN_B, 0, 0, 0, 0) == 4, "a controller connected here takes its player back");
    CHECK(buttons_of(1, STYLE_FULLKEY) == 0 && buttons_of(3, STYLE_FULLKEY) == DM_BTN_B, "the guest leaves nothing pressed behind");
    CHECK(dm_hid_guest(3, 1, DM_BTN_X, 0, 0, 0, 0) == 3, "the other guest stays where it is");
    CHECK(!dm_hid_guest(0, 0, 0, 0, 0, 0, 0) && !npad_of(3, STYLE_FULLKEY).attributes, "a guest who left has no controller");
    dm_pad_players(0xff);
    CHECK(!dm_hid_guest(5, 1, 0, 0, 0, 0, 0), "no place while every player has a controller here");
    CHECK(!dm_hid_guest(3, 1, DM_BTN_X, 0, 0, 0, 0) && buttons_of(2, STYLE_FULLKEY) == 0, "a guest whose player got a controller here, with none left, presses nothing");
    dm_pad_players(3);
    CHECK(dm_hid_guest(3, 1, DM_BTN_X, 0, 0, 0, 0) == 3, "and plays again once there is a place");
    CHECK(!dm_hid_guest(DM_GUESTS, 1, 0, 0, 0, 0, 0), "an unknown guest");
    dm_hid_guest(3, 0, 0, 0, 0, 0, 0); dm_pad_players(1);
}

static void t_fork_hid(void) {
    other_styles();
    t_guests();
    printf("hid players of this fork: %d checks so far, %d failed\n", checks, fails);
}
