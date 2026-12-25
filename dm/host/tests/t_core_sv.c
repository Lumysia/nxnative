// acc:u0 and time:u by name (hle_account.c, hle_time.c): HIPC requests on host sessions, answered by the code behind the function hooks
#include "../hle_account.c"
#include "../hle_time.c"
#include "../hle_sf.c"
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, what); } } while (0)
#include "sf_request.h"

static const hle_readonly_shmem *g_shared;
uint32_t hle_new_event(uint32_t *write_end) { if (write_end) *write_end = 0x2001; return 0x1001; }
int hle_signal_event_handle(uint32_t h) { (void)h; return 1; }
uint32_t hle_new_readonly_shmem(const hle_readonly_shmem *memory) { g_shared = memory; return 0x3001; }
void hle_bind_system_event(void *ev, int autoclear) { (void)ev; (void)autoclear; }
void hle_signal_system_event(void *g) { (void)g; }
void dm_guest_write_prepare(void *a, size_t n) { (void)a; (void)n; }
void *guest_sym(const char *name) { (void)name; return NULL; }
uint64_t guest_ns(void) { return clock_gettime_nsec_np(CLOCK_MONOTONIC); }
void dm_applet_enter(const char *name) { (void)name; }
void dm_applet_leave(void) {}
int dm_guest_as_contains(uintptr_t a) { (void)a; return 0; }
void dm_thread_native_wait(int entering) { (void)entering; }
void *front_metal_layer(void) { return NULL; }
int front_user_select(const front_user *users, int n, int create, int skip) { (void)users; (void)n; (void)create; (void)skip; return FRONT_USER_CANCEL; }

static void account(void) {
    uint32_t h = open_service("acc:u0");
    Uid users[10] = {0}, none = {0};
    CHECK(!ask_(h, 100, IN(0, 0), NONE, NONE).result && ask_(h, 0, NONE, NONE, NONE).w[0] == 1, "one user is registered");
    CHECK(!ask_(h, 2, NONE, NONE, BUFS({users, sizeof users})).result && users[0].v[0] && !users[1].v[0], "and listed, the other places empty");
    int32_t uid[4], bad[4] = {1, 2, 3, 4};
    memcpy(uid, &users[0], 16);
    CHECK(ask_(h, 1, uid, 16, NONE, NONE).w[0] == 1 && ask_(h, 1, bad, 16, NONE, NONE).w[0] == 0, "GetUserExistence");
    answer r = ask_(h, 51, IN(0), NONE, NONE);
    CHECK(!memcmp(r.w, uid, 16), "the only user needs no selection");
    CHECK(ask_(h, 5, bad, 16, NONE, NONE).result == ACC_NO_USER, "an unknown user has no profile");
    uint32_t profile = ask_(h, 5, uid, 16, NONE, NONE).move;
    uint8_t data[0x80];
    memset(data, 0xff, sizeof data);
    r = ask_(profile, 0, NONE, NONE, BUFS({data, sizeof data}));
    CHECK(!r.result && !memcmp(r.w, uid, 16) && !strcmp((char *)&r.w[6], "Player") && !data[0], "a profile has the user's name");
    uint32_t size = (uint32_t)ask_(profile, 10, NONE, NONE, NONE).w[0];
    uint8_t image[4096];
    r = ask_(profile, 11, NONE, NONE, BUFS({image, sizeof image}));
    CHECK(size > 100 && (uint32_t)r.w[0] == size && image[0] == 0xff && image[1] == 0xd8, "and picture");
    h_sf_Close(profile);
    CHECK(!ask_(h, 3, NONE, NONE, BUFS({users, sizeof users})).result && !memcmp(users, &none, 16), "nobody is open");
    uint32_t manager = ask_(h, 101, uid, 16, NONE, NONE).move;
    ask_(h, 3, NONE, NONE, BUFS({users, sizeof users}));
    CHECK(manager && !memcmp(users, uid, 16), "a manager keeps its user open");
    CHECK(ask_(manager, 0, NONE, NONE, NONE).result == RES_ACC_CANCELED && ask_(manager, 1, NONE, NONE, NONE).result, "without an online identity there is no network account");
    uint32_t async = ask_(manager, 2, NONE, NONE, NONE).move;
    CHECK(ask_(async, 0, NONE, NONE, NONE).copy[0] && ask_(async, 2, NONE, NONE, NONE).w[0] == 1 && ask_(async, 3, NONE, NONE, NONE).result, "its token request is over and failed");
    h_sf_Close(async); h_sf_Close(manager);
    ask_(h, 3, NONE, NONE, BUFS({users, sizeof users}));
    CHECK(!memcmp(users, &none, 16), "closing the manager closes the user");
    h_sf_Close(h);
}

static int64_t w64(const answer *r, int at) { int64_t v; memcpy(&v, r->w + at, 8); return v; }
static void clocks(void) {
    uint32_t h = open_service("time:u"), user = ask_(h, 0, NONE, NONE, NONE).move, steady = ask_(h, 2, NONE, NONE, NONE).move, zone = ask_(h, 3, NONE, NONE, NONE).move;
    answer r = ask_(user, 0, NONE, NONE, NONE);
    int64_t now = time(NULL);
    CHECK(llabs(w64(&r, 0) - now) <= 1, "the user clock is the host's");
    CHECK(ask_(user, 1, IN(0, 0), NONE, NONE).result == TIME_DENIED, "an application may not set it");
    r = ask_(user, 2, NONE, NONE, NONE);
    int64_t offset = w64(&r, 0);
    answer point = ask_(steady, 0, NONE, NONE, NONE);
    CHECK(llabs(offset + w64(&point, 0) - now) <= 2 && !memcmp(point.w + 2, r.w + 4, 16), "its context is on the steady clock");
    uint8_t context[0x20], snap[2][0xd0];
    memcpy(context, r.w, sizeof context);
    r = ask_(h, 300, context, sizeof context, NONE, NONE);
    CHECK(!r.result && llabs(w64(&r, 0) + (int64_t)(guest_ns() / 1000000000) - now) <= 2, "and gives a base for the time since the start");
    CHECK(ask_(h, 20, NONE, NONE, NONE).copy[0] && g_shared && g_shared->size == 0x1000, "the shared memory is a page");
    int64_t add, base;
    memcpy(&add, (const uint8_t *)g_shared->bytes + 8, 8); memcpy(&base, (const uint8_t *)g_shared->bytes + 0x40, 8);
    CHECK(llabs(((int64_t)guest_ns() + add) / 1000000000 + base - now) <= 2 && !memcmp((const uint8_t *)g_shared->bytes + 0x10, point.w + 2, 16), "that tells the same time from the counter alone");
    for (int k = 0; k < 2; k++) CHECK(!ask_(h, 400, IN(k), NONE, BUFS({snap[k], 0xd0})).result && snap[k][0xcd] == k, "GetClockSnapshot");
    for (unsigned cmd = 500; cmd <= 501; cmd++) { r = ask_(h, cmd, NONE, BUFS({snap[0], 0xd0}, {snap[1], 0xd0}), NONE); CHECK(!r.result && w64(&r, 0) >= 0 && w64(&r, 0) <= 1000000000, "two snapshots at once are together"); }
    r = ask_(zone, 0, NONE, NONE, NONE);
    CHECK(!strcmp((char *)r.w, "Asia/Tokyo"), "the device's zone");
    int count = ask_(zone, 2, NONE, NONE, NONE).w[0];
    static char names[1000][LOCATION_NAME_SIZE];
    CHECK(count > 300 && ask_(zone, 3, IN(0), NONE, BUFS({names, sizeof names})).w[0] == count && !strcmp(names[0], "UTC"), "the zones are listed");

    // The rule of another zone than the device's: New York around its 2026 changes, both ways
    static tz_rule rule;
    char name[LOCATION_NAME_SIZE] = "America/New_York";
    CHECK(!ask_(zone, 4, name, sizeof name, NONE, BUFS({&rule, sizeof rule})).result && rule.changes > 100, "a zone's rule");
    const struct { int64_t at; CalendarTime calendar; const char *zone; int32_t offset, dst; } cases[] = {
        {1772953199, {2026, 3, 8, 1, 59, 59, 0}, "EST", -18000, 0}, {1772953200, {2026, 3, 8, 3, 0, 0, 0}, "EDT", -14400, 1},
        {1793512799, {2026, 11, 1, 1, 59, 59, 0}, "EDT", -14400, 1}, {1793512800, {2026, 11, 1, 1, 0, 0, 0}, "EST", -18000, 0},
        {-1000000000, {1938, 4, 24, 18, 13, 20, 0}, "EDT", -14400, 1}, {2540000000, {2050, 6, 27, 23, 33, 20, 0}, "EDT", -14400, 1}};
    for (size_t k = 0; k < sizeof cases / sizeof *cases; k++) {
        r = ask_(zone, 100, &cases[k].at, 8, BUFS({&rule, sizeof rule}), NONE);
        CalendarAdditionalInfo info;
        memcpy(&info, r.w + 2, sizeof info);
        CHECK(!r.result && !memcmp(r.w, &cases[k].calendar, 7) && !strcmp(info.tzname, cases[k].zone) && info.offset == cases[k].offset && (int32_t)info.dst == cases[k].dst, "ToCalendarTime follows the rule");
        CalendarTime ct; int64_t back[2] = {0};
        CHECK(h_time_ToCalendarTimeRule(&ct, &info, &cases[k].at, &rule) == RES_OK && !memcmp(&ct, &cases[k].calendar, 7), "as the function does");
        r = ask_(zone, 201, &cases[k].calendar, 8, BUFS({&rule, sizeof rule}), BUFS({back, sizeof back}));
        CHECK(!r.result && (back[0] == cases[k].at || (r.w[0] == 2 && back[1] == cases[k].at)), "and ToPosixTime is its inverse");
    }
    int64_t twice[2], once[2] = {0};
    int n = 0;
    CHECK(h_time_ToPosixTimeRule(&n, twice, 2, &(CalendarTime){2026, 11, 1, 1, 30, 0, 0}, &rule) == RES_OK && n == 2 && twice[1] - twice[0] == 3600, "an hour that comes twice has two answers");
    CHECK(h_time_ToPosixTimeRule(&n, once, 2, &(CalendarTime){2026, 3, 8, 2, 30, 0, 0}, &rule) == RES_OK && n == 1 && once[0] == 1772955000, "one that is skipped has the next hour's");
    char unknown[LOCATION_NAME_SIZE] = "Nowhere/Town";
    CHECK(ask_(zone, 4, unknown, sizeof unknown, NONE, BUFS({&rule, sizeof rule})).result == TIME_NO_ZONE, "an unknown zone is an error to the service's client");
    h_time_LoadRule(&rule, unknown);
    CalendarTime tokyo;
    CHECK(h_time_ToCalendarTimeRule(&tokyo, NULL, &(int64_t){0}, &rule) == RES_OK && tokyo.hour == 9, "and the device's zone to the function's");
    memset(&rule, 0xff, sizeof rule);
    CHECK(h_time_ToCalendarTimeRule(&tokyo, NULL, &(int64_t){0}, &rule) == RES_OK && tokyo.hour == 9, "memory that is no rule is the device's zone");
    for (int id = 0; id < 6; id++) CHECK(ask_(h, (unsigned)id, NONE, NONE, NONE).move, "every clock opens");
    h_sf_Close(zone); h_sf_Close(steady); h_sf_Close(user); h_sf_Close(h);
}

int main(void) {
    alarm(20);
    char dir[] = "/tmp/t_core_sv.XXXXXX";
    if (!mkdtemp(dir)) return 2;
    setenv("DM_SAVE_DIR", dir, 1); setenv("TZ", "Asia/Tokyo", 1); tzset();
    CHECK(check_tables() == 2, "the services have tables");
    account();
    clocks();
    rmdir(dir);
    printf("t_core_sv: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
