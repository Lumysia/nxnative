// The save store's locks at a session's end (save_sync.h, save_store_release_all), without game files. A front end that starts the next game in the same process (the iPhone app)
// loads a new image with its own lock table, so the previous session's persistent lock, still open in the dormant image, made the next game's mount fail as "in use by another
// process". The test stands in for that image with a second open file description of the same lock file, which is what flock sees as another owner.
//   (1) a mount's lock is held, and the session's end is registered for it, once
//   (2) another open file description cannot take the lock while the session runs
//   (3) the registered end gives the lock back: another description takes it, then lets go, and this process takes it again
//   (4) a temporary token released after the end is harmless
//   (5) a released store can be taken again at once while other threads spawn children, which hold copies of the descriptors until their exec
#include "save_sync.h"
#include "session_end.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(c, label) do { checks++; if (!(c)) { failures++; fprintf(stderr, "FAIL: %s\n", label); } } while (0)

static int registered, registered_stage = -1;
static void (*registered_fn)(void);
void dm_end_on(int stage, const char *what, void (*fn)(void)) {
    (void)what;
    registered++;
    registered_stage = stage;
    registered_fn = fn;
}

static int other_owner_can_take(const char *lock) {
    int fd = open(lock, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    int ok = flock(fd, LOCK_EX | LOCK_NB) == 0;
    close(fd);
    return ok;
}

enum { SPAWNERS = 2, SPAWNS = 400 };
extern char **environ;
static atomic_int spawning = SPAWNERS, spawn_errors;
static void *spawn_children(void *arg) {
    (void)arg;
    char *argv[] = { "true", NULL };
    for (int i = 0; i < SPAWNS; i++) {
        pid_t child;
        if (posix_spawn(&child, "/usr/bin/true", NULL, NULL, argv, environ)) { atomic_fetch_add(&spawn_errors, 1); break; }
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    }
    atomic_fetch_sub(&spawning, 1);
    return NULL;
}

static int refused_while_spawning(const char *save, long *holds) {
    pthread_t spawners[SPAWNERS];
    int refused = 0;
    for (int i = 0; i < SPAWNERS; i++) if (pthread_create(&spawners[i], NULL, spawn_children, NULL)) return -1;
    for (*holds = 0; atomic_load(&spawning); ++*holds) {
        uint64_t token = 0;
        if (save_store_acquire_temp(save, &token) != SS_LOCK_OK) refused++;
        else if (*holds & 1) save_store_release(token);
        else save_store_release_all();
    }
    for (int i = 0; i < SPAWNERS; i++) pthread_join(spawners[i], NULL);
    return refused;
}

int main(void) {
    char root[PATH_MAX], save[PATH_MAX], lock[PATH_MAX];
    const char *tmp = getenv("TMPDIR");
    snprintf(root, sizeof root, "%s/dm-save-store-locks-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(root)) return 1;
    snprintf(save, sizeof save, "%s/save", root);
    snprintf(lock, sizeof lock, "%s.lock", save);

    CHECK(save_store_acquire(save) == SS_LOCK_OK, "the mount takes the lock");
    CHECK(save_store_acquire(save) == SS_LOCK_OK, "a second mount in the same image reuses it");
    CHECK(registered == 1 && registered_stage == DM_END_RELEASE && registered_fn == save_store_release_all, "the end is registered once, at the release stage");
    CHECK(other_owner_can_take(lock) == 0, "another owner is refused while the session runs");

    uint64_t token = 0;
    CHECK(save_store_acquire_temp(save, &token) == SS_LOCK_OK && token, "a temporary hold on the same store");
    registered_fn();
    CHECK(other_owner_can_take(lock) == 1, "after the end another owner takes the lock");
    save_store_release(token);
    CHECK(other_owner_can_take(lock) == 1, "a token released after the end changes nothing");

    CHECK(save_store_acquire(save) == SS_LOCK_OK, "this process takes the store again");
    CHECK(other_owner_can_take(lock) == 0, "and holds it");
    save_store_release_all();
    CHECK(other_owner_can_take(lock) == 1, "released by hand as well");

    long holds = 0;
    int refused = refused_while_spawning(save, &holds);
    if (refused) fprintf(stderr, "refused %d of %ld\n", refused, holds);
    CHECK(refused == 0 && holds > 0, "a released store is free at once while children are spawned");
    CHECK(atomic_load(&spawn_errors) == 0, "the children were spawned");

    unlink(lock);
    rmdir(root);
    printf("save store locks: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
