// The bundle that holds the host (session_events.c includes it where its own statics are in scope)
// The bundle that holds the host: the app's own, or a game framework (DmGame.framework) an app loaded, whose Info.plist names the game and the build
static CFBundleRef g_host_bundle;
static void host_bundle_find(void) {
    Dl_info i; char dir[PATH_MAX];
    if (dladdr((const void *)dm_host_bundle, &i) && i.dli_fname && snprintf(dir, sizeof dir, "%s", i.dli_fname) < (int)sizeof dir) {
        char *slash = strrchr(dir, '/'); size_t n = slash ? (size_t)(slash - dir) : 0;
        if (slash && n >= 10 && !strncmp(slash - 10, ".framework", 10)) {
            *slash = 0;
            CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)dir, (CFIndex)strlen(dir), true);
            if (u) { g_host_bundle = CFBundleCreate(NULL, u); CFRelease(u); }
        }
    }
    if (!g_host_bundle) g_host_bundle = CFBundleGetMainBundle();
}
CFBundleRef dm_host_bundle(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, host_bundle_find);
    return g_host_bundle;
}
