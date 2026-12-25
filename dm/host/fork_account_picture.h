// The player's picture in a room (hle_account.c includes it where its own statics are in scope)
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
