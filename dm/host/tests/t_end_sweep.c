// The end of a session in an app that goes on (dm_host_end, hle_lifecycle.c; the sweep, hle_dormant.c). The app is a library of its own here, busy inside dyld, malloc and
// pthread. The end holds exactly the session's threads and leaves the app's running, also when a session thread stays inside another library past the end's deadline,
// and when an earlier session's thread, suspended in its own copy of the engine, has this session's code further up its stack (its guest stack's memory is this session's now)
#ifdef END_SWEEP_APP
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>
_Atomic unsigned long app_rounds[4];
_Atomic int app_let_go;
static void *finds_images(void *a) { for (;;) { Dl_info i; dladdr(a, &i); app_rounds[0]++; } return NULL; }
static void *opens_images(void *a) { (void)a; for (;;) { void *h = dlopen("/usr/lib/libbz2.1.0.dylib", RTLD_NOW | RTLD_LOCAL); if (h) dlclose(h); app_rounds[1]++; } return NULL; }
static void *nothing(void *a) { return a; }
static void *starts_threads(void *a) { (void)a; for (;;) { pthread_t t; if (!pthread_create(&t, NULL, nothing, NULL)) pthread_join(t, NULL); app_rounds[2]++; } return NULL; }
static void *allocates(void *a) { (void)a; for (size_t n = 16;; n = n * 3 % 65521 + 16) { void *volatile p = malloc(n); free(p); app_rounds[3]++; } return NULL; }
void app_start(void) {
    void *(*work[])(void *) = {finds_images, opens_images, starts_threads, allocates};
    for (int i = 0; i < 4; i++) { pthread_t t; if (pthread_create(&t, NULL, work[i], (void *)&app_rounds[0])) abort(); }
}
int app_library_call(void) { while (!app_let_go) usleep(10000); return 1; }
#else
#include "../hle_dormant.c"
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
extern char **environ;
extern _Atomic unsigned long app_rounds[4];
extern _Atomic int app_let_go;
void app_start(void);
int app_library_call(void);
module_t *module_of(const void *p) { (void)p; return NULL; }
int dm_threads_park(uint64_t deadline_ns, int report) { (void)deadline_ns; (void)report; return 0; }
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
void dm_memstat_log(const char *when) { (void)when; }
void dm_guest_memory_release(void) {}
void hlecount_flush(void) {}
void dm_rec_finish(void) {}
void dm_cheats_exit(void) {}
void dm_audio_suspend(int on) { (void)on; }
void dm_gfx_quit_begin(void) {}
void dm_gfx_suspend(int on) { (void)on; }
void dm_gfx_quit(int ms) { (void)ms; }

enum { SESSION_THREADS = 8, DEADLINE_S = 14, LIMIT_S = 25, OK = 10, EARLY, WRONG_THREADS, APP_STOPPED, HUNG };   // OK is not 0: an exit of the engine's own is
static dispatch_semaphore_t g_never;
static _Atomic int g_ended;
static void *session_thread(void *a) {
    pthread_setname_np(a ? "stuck session thread" : "session thread");
    if (a && !app_library_call()) return NULL;
    dispatch_semaphore_wait(g_never, DISPATCH_TIME_FOREVER);
    return NULL;
}
static int (*g_ended_copy)(void);   // a library of this program's own file name, as each session's copy of the framework has
static void *earlier_thread(void *a) { (void)a; int r = g_ended_copy(); return r ? NULL : a; }
static void earlier_session(const char *self) {
    char path[4096]; const char *slash = strrchr(self, '/');
    snprintf(path, sizeof path, "%.*s/ended/t_end_sweep", slash ? (int)(slash - self) : 1, slash ? self : ".");
    void *copy = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!copy || !(g_ended_copy = (int (*)(void))dlsym(copy, "app_library_call"))) { fprintf(stderr, "%s\n", dlerror()); abort(); }
    pthread_t t; if (pthread_create(&t, NULL, earlier_thread, NULL)) abort();
    usleep(50000);
    if (thread_suspend(pthread_mach_thread_np(t)) != KERN_SUCCESS) abort();
}
static void ended(void *a) { (void)a; g_ended = 1; }
static void *end_thread(void *a) { (void)a; dm_host_end("the test", ended, NULL); return NULL; }
static void one_end(const char *self, const char *kind) {
    int stuck = !strcmp(kind, "stuck");
    if (!strcmp(kind, "again")) earlier_session(self);
    g_never = dispatch_semaphore_create(0);
    pthread_t t;
    for (int i = 0; i < SESSION_THREADS; i++) if (pthread_create(&t, NULL, session_thread, stuck && !i ? &t : NULL)) abort();
    app_start();
    usleep(20000);
    if (pthread_create(&t, NULL, end_thread, NULL)) abort();
    if (stuck) {
        sleep(DEADLINE_S);
        if (g_ended) _exit(EARLY);
        app_let_go = 1;
    }
    while (!g_ended) usleep(10000);
    if (g_nheld != SESSION_THREADS) _exit(WRONG_THREADS);
    unsigned long before[4];
    for (int i = 0; i < 4; i++) before[i] = app_rounds[i];
    usleep(200000);
    for (int i = 0; i < 4; i++) if (app_rounds[i] == before[i]) _exit(APP_STOPPED);
    _exit(OK);
}
static int run(const char *self, const char *kind) {
    char *args[] = {(char *)self, (char *)kind, NULL};
    pid_t pid; int status;
    if (posix_spawn(&pid, self, NULL, NULL, args, environ)) abort();
    for (int ms = 0; ms < LIMIT_S * 1000; ms += 10) {
        if (waitpid(pid, &status, WNOHANG) == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        usleep(10000);
    }
    kill(pid, SIGKILL); waitpid(pid, &status, 0);
    return HUNG;
}
int main(int argc, char **argv) {
    if (argc > 1) one_end(argv[0], argv[1]);
    static const char *const kinds[] = {"plain", "stuck", "again"};
    int bad = 0;
    for (int i = 0; i < 3; i++) {
        int rc = run(argv[0], kinds[i]);
        if (rc == OK) continue;
        bad++;
        fprintf(stderr, "FAIL: %s: %s (%d)\n", kinds[i], rc == 0 ? "the end took the app with it" : rc == EARLY ? "the end was done with a thread still running" :
                rc == WRONG_THREADS ? "the wrong threads were held" : rc == APP_STOPPED ? "an app thread stopped" : rc == HUNG ? "the end hung" : "crashed", rc);
    }
    if (!bad) printf("t_end_sweep: ok\n");
    return bad != 0;
}
#endif
