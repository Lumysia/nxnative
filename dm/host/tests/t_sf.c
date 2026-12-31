// Host service sessions (hle_sf.c) without a guest: a CMIF request on a served service (olsc:u; mnpp:app with its PID / Uid and input buffer; notif:a as a domain) succeeds with zeroed output and no special header; the camera context of the Switch 2
// (nn::camera::sdk::CreateCameraContext) is a host session with no camera: Initialize's command 3 and Finalize's 4 succeed, 21 copies an event's read end to the client in the special header,
// and the device commands (QueryDeviceConnection's 29, any other) fail with 0x7c4, "no camera device" (Star Fox's camera module and its game code read it so; the earlier 0xdc4 read as "no camera support")
#include "../hle.h"
#undef HLE_FORCE
#define HLE_FORCE(mangled, why, ret, cname, ...) static ret cname(__VA_ARGS__)
#include "../hle_sf.c"
#include "../hle_irs.c"
#include "../hle_hid_sv.c"
#include "../hle_bt_sv.c"
#include "../hle_npns_sv.c"
#include "../hle_app_sv.c"
#include "../hle_am_sv.c"

static int checks, fails, events, write_preps;
static int test_sdk_major = 16;
static uintptr_t test_guest_lo, test_guest_hi, test_mod_addr;
static uint64_t test_resolve_in, test_resolve_size, test_resolve_out;
static int test_resolve_calls, test_resolve_rc;
int dm_sdk_major(void) { return test_sdk_major; }
int dm_guest_as_contains(uintptr_t a) { return test_guest_lo && a >= test_guest_lo && a < test_guest_hi; }
int dm_guest_as_resolve_36(uint64_t a36, uint64_t size, uint64_t *out) {
    test_resolve_calls++;
    test_resolve_in = a36;
    test_resolve_size = size;
    if (test_resolve_rc < 0) { if (out) *out = 0; return -1; }
    if (test_resolve_rc > 0) { if (out) *out = test_resolve_out; return 1; }
    if (out) *out = a36;
    return 0;
}
module_t *module_of(const void *p) {
    static module_t fake_mod;
    return test_mod_addr && (uintptr_t)p == test_mod_addr ? &fake_mod : NULL;
}
#define CHECK(c, msg) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)
uint32_t hle_new_event(uint32_t *write_end) { events++; if (write_end) *write_end = 0x2000 + events; return 0x1000 + events; }
static const hle_readonly_shmem *shared;
static uint32_t signalled;
int hle_signal_event_handle(uint32_t h) { signalled = h; return 1; }
uint32_t hle_new_bound_event(void *key) { (void)key; return hle_new_event(NULL); }
void hle_drop_bound_event(void *key) { (void)key; }
uint32_t hle_dup_readable_handle(uint32_t h) { return h; }
void hle_close_event_handle(uint32_t h) { (void)h; }
void hle_signal_system_event(void *key) { signalled = 0x1000 + *(uint32_t *)key % 0x1000 + 0x1000; }
static uint8_t transfer[0x20];
int hle_get_transfer_memory(uint32_t handle, hle_transfer_memory *memory) {
    if (handle != 0x3001) return 0;
    *memory = (hle_transfer_memory){ .address = (uintptr_t)transfer, .size = sizeof transfer };
    return 1;
}
static uint64_t identity;
uint64_t dm_account_identity(void) { return identity; }
uint64_t dm_desired_language(void) { uint64_t v = 0; memcpy(&v, "en-US", 5); return v; }
uint64_t dm_language_code(int lang) { return (uint64_t)'l' | (uint64_t)('0' + lang) << 8; }
int dm_language_count(void) { return 3; }
int dm_region_code(void) { return 1; }
int dm_opmode(void) { return 1; }
uint64_t guest_ticks(void) { return 19200000; }
void *guest_sym(const char *name) { (void)name; return NULL; }
static int shutdowns;
void dm_host_shutdown(const char *why) { (void)why; shutdowns++; }
static struct { int calls, how; uint64_t index; uint8_t param[4]; size_t n; } started;   // hle_oe.c's ways to end this program and start one; here they return
static void started_as(int how, uint64_t index, const void *param, size_t n) { started.calls++; started.how = how; started.index = index; started.n = n; memcpy(started.param, param, n < 4 ? n : 4); }
void dm_oe_execute(int index, const void *param, size_t n) { started_as(1, (uint64_t)index, param, n); }
void dm_oe_restart(const void *param, size_t n) { started_as(2, 0, param, n); }
void dm_oe_relaunch(void) { started_as(3, 0, "", 0); }
uint32_t hle_new_readonly_shmem(const hle_readonly_shmem *memory) { shared = memory; return 0x2001; }
static uint8_t irs_work[2][0x13000];
static uint8_t jcms_work[0x4000];
void dm_guest_write_prepare(void *addr, size_t len) { (void)addr; (void)len; write_preps++; }
int hle_map_transfer_memory(hle_transfer_mapping *mapping, uint32_t handle, uint64_t size, uint32_t owner_perm) {
    if (handle == 0x2004 && size == sizeof jcms_work && owner_perm == 1) {
        *mapping = (hle_transfer_mapping){ .address = (uintptr_t)jcms_work, .size = size };
        return 1;
    }
    if (handle < 0x2002 || handle > 0x2003 || size != sizeof irs_work[0] || owner_perm) return 0;
    *mapping = (hle_transfer_mapping){ .address = (uintptr_t)irs_work[handle - 0x2002], .size = size };
    return 1;
}
void hle_unmap_transfer_memory(hle_transfer_mapping *mapping) { *mapping = (hle_transfer_mapping){0}; }

// A CMIF request for command cmd on a non-domain session (HIPC type 4, no special header, no descriptors): the data words from +8, "SFCI" at +0x10
static Result request(uint32_t h, uint32_t *m, unsigned cmd) {
    memset(m, 0xcc, 0x100);
    m[0] = 4; m[1] = 8;
    m[4] = 0x49434653; m[5] = 0; m[6] = cmd; m[7] = 0;
    return h_sf_Send(h, m, 0x100);
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int calls, closes, alive;
    int gate, entered, release;
} count_svc;

static Result count_answer(sf_req *q) {
    count_svc *s = (count_svc *)q->ctx;
    pthread_mutex_lock(&s->mu);
    int ok = s->alive;
    s->calls++;
    uint32_t seq = (uint32_t)s->calls;
    if (s->gate) {
        s->entered = 1;
        pthread_cond_broadcast(&s->cv);
        while (!s->release) pthread_cond_wait(&s->cv, &s->mu);
        ok &= s->alive;
    }
    pthread_mutex_unlock(&s->mu);
    memcpy(q->out, &seq, 4);
    q->out_len = 4;
    return ok ? RES_OK : RES_FAIL;
}

static void count_close(void *ctx) {
    count_svc *s = (count_svc *)ctx;
    pthread_mutex_lock(&s->mu);
    s->alive = 0;
    s->closes++;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

typedef struct {
    uint32_t h;
    uint32_t msg[64];
    Result res;
} inflight_req;

static void *inflight_worker(void *arg) {
    inflight_req *r = (inflight_req *)arg;
    r->res = request(r->h, r->msg, 7);
    return NULL;
}
// IRS commands send a PID and packed arguments. Image-transfer starts copy a handle and the state query receives a B buffer.
static Result irs_request(uint32_t h, unsigned cmd, uint32_t *m, const uint32_t *body, size_t size, uint32_t copy, void *buf, uint32_t capacity) {
    memset(m, 0, 0x100);
    m[0] = 4 | (buf ? 1u << 24 : 0);
    uint32_t *p = m + 2;
    *p++ = copy ? 3 : 1;
    *p++ = DM_APPLET_RESOURCE_USER_ID;
    *p++ = 0;
    if (copy) *p++ = copy;
    if (buf) {
        uint64_t address = (uintptr_t)buf;
        *p++ = capacity;
        *p++ = (uint32_t)address;
        *p++ = (uint32_t)(address >> 32 & 0xf) << 28 | (uint32_t)(address >> 36) << 2;
    }
    unsigned align = (unsigned)(-(p - m)) & 3;
    p += align;
    m[1] = (align + 4 + (unsigned)(size / 4)) | 1u << 31;
    p[0] = 0x49434653; p[2] = cmd;
    memcpy(p + 4, body, size);
    if (h_sf_Send(h, m, 0x100) || m[4] != 0x4f434653) return RES_FAIL;
    return m[6];
}
static Result irs_run_request(uint32_t h, unsigned cmd, uint32_t *m, const uint32_t *body, size_t size, uint32_t copy) {
    return irs_request(h, cmd, m, body, size, copy, NULL, 0);
}

static Result irs_cluster_request(uint32_t h, uint32_t *m, uint32_t camera, uint8_t gain) {
    uint32_t body[14] = { camera, 0, DM_APPLET_RESOURCE_USER_ID };
    uint32_t *config = body + 4;
    config[0] = 300000;                          // exposure time
    ((uint8_t *)config)[9] = gain;
    config[5] = 320 | 240u << 16;                // window width and height
    config[7] = 3; config[8] = 76800;           // minimum and maximum pixel count
    return irs_run_request(h, 307, m, body, sizeof body, 0);
}
static void irs_run_checks(uint32_t h, uint32_t *m) {
    const struct { unsigned cmd, size; } cases[] = {
        {306, 0x30}, {308, 0x30}, {310, 0x18}, {312, 0x18}, {316, 0x38}, {317, 0x18}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        unsigned cmd = cases[i].cmd, size = cases[i].size;
        unsigned transfer = cmd == 308 || cmd == 316;
        unsigned aruid = size == 0x18 ? 4 : 2;
        uint32_t body[14] = {0};
        body[aruid] = DM_APPLET_RESOURCE_USER_ID;
        uint8_t *config = (uint8_t *)(body + 4);
        if (size != 0x18) {
            body[4] = 300000; config[9] = 8;
        }
        if (cmd == 306) {
            body[9] = 320 | 240u << 16; config[0x1c] = 1;
        } else if (cmd == 312) {
            body[2] = 320 | 240u << 16;
        } else if (cmd == 310 || cmd == 317) {
            body[1] = body[2] = UINT32_MAX;   // opaque until the worker runs
        }
        if (transfer) body[cmd == 308 ? 10 : 12] = sizeof irs_work[0];
        uint32_t copy = transfer ? 0x2002 : 0;
        CHECK(irs_run_request(h, cmd, m, body, size, copy) == RES_OK, "valid IRS start succeeds with no camera");
        CHECK(irs_run_request(h, cmd, m, body, size - 4, copy) == 0x1ce0au, "short IRS start body rejected");
        body[0] = 9;
        CHECK(irs_run_request(h, cmd, m, body, size, copy) == 0x198cdu, "invalid camera rejected on each start");
        body[0] = 0;
        body[aruid] = DM_APPLET_RESOURCE_USER_ID + 1;
        CHECK(irs_run_request(h, cmd, m, body, size, copy) == 0x60au, "IRS rejects another applet's ID");
        body[aruid] = 0;
        CHECK(irs_run_request(h, cmd, m, body, size, copy) == RES_OK, "IRS accepts ARUID zero for the caller");
        if (transfer) {
            CHECK(irs_run_request(h, cmd, m, body, size, 0x2001) == 0x19acdu, "wrong copied handle fails transfer setup");
            CHECK(irs_run_request(h, cmd, m, body, size, 0) == 0x1ce0au, "missing copied handle is malformed");
        }
        if (cmd == 306) {
            body[9] = 7 | 6u << 16;
        } else if (cmd == 308) {
            config[0x14] = 5;
        } else if (cmd == 312) {
            body[2] = 240u << 16;
        } else if (cmd == 316) {
            config[0x14] = 0x80;
            CHECK(irs_run_request(h, cmd, m, body, size, copy) == RES_OK, "IRS decodes the original image format like firmware");
            config[0x14] = 0;
            config[0x15] = 4;
            config[0x16] = 301 & 0xff; config[0x17] = 301 >> 8;   // 20 px crop does not fit at x=301
        }
        if (cmd != 310 && cmd != 317)
            CHECK(irs_run_request(h, cmd, m, body, size, copy) == 0x19ccdu, "invalid processor configuration rejected");
    }
}

static void irs_control_checks(uint32_t h, uint32_t *m) {
    const unsigned cmds[] = {309, 313, 314, 315};
    uint32_t player[4] = {0, 0, DM_APPLET_RESOURCE_USER_ID}, handheld[4] = {8, 0, DM_APPLET_RESOURCE_USER_ID};
    uint8_t pixels[16], before[sizeof pixels];
    memset(pixels, 0xa5, sizeof pixels);
    memcpy(before, pixels, sizeof before);
    for (size_t i = 0; i < sizeof cmds / sizeof *cmds; ++i) {
        unsigned cmd = cmds[i];
        void *buf = cmd == 309 ? pixels : NULL;
        CHECK(irs_request(h, cmd, m, player, 12, 0, buf, sizeof pixels) == 0x1ce0au, "short IRS control body rejected");
        player[0] = 0x100;
        CHECK(irs_request(h, cmd, m, player, sizeof player, 0, buf, sizeof pixels) == 0x198cdu, "bad camera type rejected");
        player[0] = 0;
        player[2]++;
        CHECK(irs_request(h, cmd, m, player, sizeof player, 0, buf, sizeof pixels) == 0x60au, "other applet rejected");
        player[2]--;
    }
    CHECK(irs_run_request(h, 309, m, player, sizeof player, 0) == 0x1ce0au, "image query requires an output descriptor");
    CHECK(irs_request(h, 309, m, player, sizeof player, 0, pixels, sizeof pixels) == 0xf0cdu, "idle image query returns no image");
    CHECK(irs_run_request(h, 313, m, player, sizeof player, 0) == RES_OK, "idle suspend succeeds");

    player[1] = 3 | 11u << 16;
    CHECK(irs_run_request(h, 314, m, player, sizeof player, 0) == 0xdecdu, "first firmware check reports missing MCU");
    CHECK(irs_run_request(h, 314, m, player, sizeof player, 0) == RES_OK, "pending firmware check returns success");
    CHECK(irs_run_request(h, 314, m, handheld, sizeof handheld, 0) == 0xdecdu, "firmware check is per camera");
    player[1] = 3;
    CHECK(irs_run_request(h, 315, m, player, sizeof player, 0) == RES_OK && irs_cameras[0].function_level == 3,
          "IRS stores the requested function level for the camera");

    uint32_t image[14] = {0, 0, DM_APPLET_RESOURCE_USER_ID, 0, 300000, 0, 8u << 8};
    image[10] = sizeof irs_work[0];
    CHECK(irs_run_request(h, 308, m, image, 0x30, 0x2002) == RES_OK, "start image transfer for player one");
    image[0] = 8; image[10] = 0; image[12] = sizeof irs_work[0];
    CHECK(irs_run_request(h, 316, m, image, sizeof image, 0x2003) == RES_OK, "start extended transfer for handheld");
    CHECK(irs_request(h, 309, m, player, sizeof player, 0, pixels, sizeof pixels) == 0xf0cdu,
          "image query after start still returns no image");
    CHECK(irs_run_request(h, 313, m, player, sizeof player, 0) == RES_OK &&
          !irs_cameras[0].transfer.size && irs_cameras[8].transfer.size, "suspend releases only its camera's mapping");
    CHECK(irs_request(h, 309, m, player, sizeof player, 0, pixels, sizeof pixels) == 0xf0cdu &&
          !memcmp(pixels, before, sizeof pixels), "image queries leave the output buffer untouched");
    CHECK(irs_run_request(h, 313, m, handheld, sizeof handheld, 0) == RES_OK && !irs_cameras[8].transfer.size,
          "suspend also releases an extended transfer mapping");
    CHECK(irs_run_request(h, 316, m, image, sizeof image, 0x2003) == RES_OK, "restart after suspend");
    CHECK(irs_run_request(h, 318, m, handheld, sizeof handheld, 0) == RES_OK && !irs_cameras[8].transfer.size,
          "stop releases the extended transfer mapping");
    CHECK(irs_run_request(h, 316, m, image, sizeof image, 0x2003) == RES_OK, "restart after stop");
    CHECK(irs_run_request(h, 303, m, player + 2, 8, 0) == RES_OK && !irs_cameras[8].transfer.size,
          "deactivation releases remaining mappings");
    CHECK(irs_run_request(h, 314, m, player, sizeof player, 0) == 0xdecdu, "deactivation clears pending firmware checks");
}

static void hid_service_checks(uint32_t *m) {
    uint32_t hid = 0, unserved = 0;
    CHECK(h_sf_Connect(&hid, "hid") == RES_OK && hid, "hid has a direct service session");
    CHECK(h_sf_Connect(&unserved, "hid:sys") == 0xe15u && h_sf_Connect(&unserved, "hid:dbg") == 0xe15u,
          "other hid service names remain unserved");
    if (!hid) return;

    // CreateAppletResource (cmd 0) -> moved IAppletResource session -> GetSharedMemoryHandle (cmd 0)
    uint32_t aruid_body[2] = { DM_APPLET_RESOURCE_USER_ID, 0 };
    CHECK(irs_run_request(hid, 0, m, aruid_body, 4, 0) == 0x1ce0au, "hid CreateAppletResource rejects short body");
    aruid_body[0] = DM_APPLET_RESOURCE_USER_ID + 1;
    CHECK(irs_run_request(hid, 0, m, aruid_body, sizeof aruid_body, 0) == 0x60au, "hid CreateAppletResource rejects other applet");
    aruid_body[0] = DM_APPLET_RESOURCE_USER_ID;
    CHECK(irs_run_request(hid, 0, m, aruid_body, sizeof aruid_body, 0) == RES_OK, "hid CreateAppletResource succeeds");
    CHECK((m[1] >> 31) && m[2] == (1u << 5) && m[3] >= SF_H0, "hid CreateAppletResource returns one moved session");
    uint32_t ar = m[3];
    shared = NULL;
    CHECK(request(ar, m, 0) == RES_OK && m[6] == RES_OK && (m[1] >> 31) && m[2] == 2 && m[3] == 0x2001,
          "hid:ar GetSharedMemoryHandle returns one copied shared memory handle");
    CHECK(shared && shared->size == 0x40000, "hid shared memory has 0x40000-byte ABI size");
    if (shared) {
        const uint8_t *p = shared->bytes;
        int nonzero = 0;
        for (size_t i = 0; i < shared->size; ++i) nonzero |= p[i];
        CHECK(!nonzero, "hid shared memory is zeroed");
    }
    CHECK(request(ar, m, 99) == RES_OK && m[6] == 0xf601u, "hid:ar rejects unimplemented commands");
    h_sf_Close(ar);

    // InitializeJcms (0xc26), StartJcms (0xc28), StopJcms (0xc29), FinalizeJcms (0xc27)
    memset(jcms_work, 0xa5, sizeof jcms_work);
    uint32_t init_body[4] = { DM_APPLET_RESOURCE_USER_ID, 0, sizeof jcms_work, 0 };
    CHECK(irs_run_request(hid, 0xc26, m, init_body, 8, 0x2004) == 0x1ce0au, "hid InitializeJcms rejects short body");
    CHECK(irs_run_request(hid, 0xc26, m, init_body, sizeof init_body, 0) == 0x1ce0au, "hid InitializeJcms requires copied transfer handle");
    init_body[0] = DM_APPLET_RESOURCE_USER_ID + 1;
    CHECK(irs_run_request(hid, 0xc26, m, init_body, sizeof init_body, 0x2004) == 0x60au, "hid InitializeJcms rejects other applet");
    init_body[0] = DM_APPLET_RESOURCE_USER_ID;
    CHECK(irs_run_request(hid, 0xc26, m, init_body, sizeof init_body, 0x2002) == 0xe401u,
          "hid InitializeJcms rejects transfer handle with wrong permission or size");
    int preps_before = write_preps;
    CHECK(irs_run_request(hid, 0xc26, m, init_body, sizeof init_body, 0x2004) == RES_OK, "hid InitializeJcms maps ReadOnly transfer memory");
    CHECK(hid_jcms_transfer.address == (uintptr_t)jcms_work && hid_jcms_transfer.size == sizeof jcms_work,
          "hid InitializeJcms records transfer mapping");
    CHECK(write_preps == preps_before + 1, "hid InitializeJcms prepares guest write before zeroing");
    int nonzero = 0;
    for (size_t i = 0; i < sizeof jcms_work; ++i) nonzero |= jcms_work[i];
    CHECK(!nonzero, "hid InitializeJcms zeroes the transfer ring so GetJcmsStates reads count 0");

    uint32_t ctl_body[4] = { 0x0100, 0, DM_APPLET_RESOURCE_USER_ID, 0 };
    CHECK(irs_run_request(hid, 0xc28, m, ctl_body, 8, 0) == 0x1ce0au, "hid StartJcms rejects short body");
    ctl_body[2] = DM_APPLET_RESOURCE_USER_ID + 1;
    CHECK(irs_run_request(hid, 0xc28, m, ctl_body, sizeof ctl_body, 0) == 0x60au, "hid StartJcms rejects other applet");
    ctl_body[2] = DM_APPLET_RESOURCE_USER_ID;
    CHECK(irs_run_request(hid, 0xc28, m, ctl_body, sizeof ctl_body, 0) == RES_OK, "hid StartJcms succeeds");
    CHECK(irs_run_request(hid, 0xc29, m, ctl_body, sizeof ctl_body, 0) == RES_OK, "hid StopJcms succeeds");

    CHECK(irs_run_request(hid, 0xc27, m, aruid_body, 4, 0) == 0x1ce0au, "hid FinalizeJcms rejects short body");
    aruid_body[0] = DM_APPLET_RESOURCE_USER_ID + 1;
    CHECK(irs_run_request(hid, 0xc27, m, aruid_body, sizeof aruid_body, 0) == 0x60au, "hid FinalizeJcms rejects other applet");
    aruid_body[0] = 0;
    CHECK(irs_run_request(hid, 0xc27, m, aruid_body, sizeof aruid_body, 0) == RES_OK && !hid_jcms_transfer.size,
          "hid FinalizeJcms accepts ARUID zero and releases transfer mapping");

    CHECK(request(hid, m, 9999) == RES_OK && m[6] == SF_UNKNOWN_COMMAND, "hid has no such command");
    CHECK(request(hid, m, 401) == RES_OK && m[6] == RES_OK, "EnableUsbFullKeyController is accepted");
    CHECK(request(hid, m, 402) == RES_OK && m[6] == RES_OK && m[8] == 0, "no USB controller is connected");
    CHECK(request(hid, m, 500) == RES_OK && m[6] == HID_PALMA_INVALID_HANDLE, "no Poké Ball Plus is connected");

    h_sf_Close(hid);
}

static void bt_service_checks(uint32_t *m) {
    uint32_t bt = 0, btm = 0, unserved = 0;
    CHECK(h_sf_Connect(&bt, "bt") == RES_OK && bt, "bt has a direct service session");
    CHECK(h_sf_Connect(&btm, "btm:u") == RES_OK && btm, "btm:u has a direct service session");
    CHECK(h_sf_Connect(&unserved, "btm:sys") == 0xe15u && h_sf_Connect(&unserved, "btdrv") == 0xe15u,
          "other bluetooth service names remain unserved");
    if (bt) {
        int ev_before = events;
        CHECK(request(bt, m, 9) == RES_OK && m[6] == RES_OK, "bt RegisterBleEvent succeeds");
        CHECK((m[1] >> 31) && m[2] == 2 && m[3] == (uint32_t)(0x1000 + ev_before + 1),
              "bt RegisterBleEvent returns one copied event handle");
        CHECK(request(bt, m, 0) == RES_OK && m[6] == 0xf601u, "bt rejects unimplemented commands");
        h_sf_Close(bt);
    }
    if (!btm) return;

    CHECK(request(btm, m, 0) == RES_OK && m[6] == RES_OK, "btm:u GetCore succeeds");
    CHECK((m[1] >> 31) && m[2] == (1u << 5) && m[3] >= SF_H0, "btm:u GetCore returns one moved IBtmUserCore session");
    uint32_t core = m[3];
    CHECK(request(btm, m, 99) == RES_OK && m[6] == 0xf601u, "btm:u rejects unimplemented commands");
    h_sf_Close(btm);

    const unsigned ev_cmds[] = {0, 17, 21, 26, 33};
    int ev_before = events;
    for (size_t i = 0; i < sizeof ev_cmds / sizeof *ev_cmds; ++i) {
        CHECK(request(core, m, ev_cmds[i]) == RES_OK && m[6] == RES_OK, "btm:uc acquires BLE event");
        CHECK((m[1] >> 31) && m[2] == 2 && m[3] == (uint32_t)(0x1000 + ev_before + (int)i + 1),
              "btm:uc returns one copied event handle");
        CHECK((m[8] & 0xffu) == 1, "btm:uc sets acquired bool to true");
    }
    const unsigned ok_cmds[] = {4, 7, 9, 36, 37};
    for (size_t i = 0; i < sizeof ok_cmds / sizeof *ok_cmds; ++i)
        CHECK(request(core, m, ok_cmds[i]) == RES_OK && m[6] == RES_OK && !(m[1] >> 31), "btm:uc stop/register succeeds offline");
    const unsigned zero_cmds[] = {5, 10, 20};
    for (size_t i = 0; i < sizeof zero_cmds / sizeof *zero_cmds; ++i)
        CHECK(request(core, m, zero_cmds[i]) == RES_OK && m[6] == RES_OK && (m[8] & 0xffu) == 0, "btm:uc list query reports zero entries");
    const unsigned fail_cmds[] = {1, 2, 3, 6, 8, 18, 19};
    for (size_t i = 0; i < sizeof fail_cmds / sizeof *fail_cmds; ++i)
        CHECK(request(core, m, fail_cmds[i]) == RES_OK && m[6] == RES_FAIL, "btm:uc active radio command fails offline");
    CHECK(request(core, m, 34) == RES_OK && m[6] == 0xf601u, "btm:uc rejects unimplemented post-connect commands");
    h_sf_Close(core);
}
// CreateToken as the client sends it: the process ID in a special header, then the Uid and a reserved u64
static Result npns_token(uint32_t h, uint32_t *m, uint64_t player, char token[NPNS_TOKEN_CHARS]) {
    const uint64_t body[3] = { player, 2, 0 };
    Result res = irs_run_request(h, NPNS_CREATE_TOKEN, m, (const uint32_t *)body, sizeof body, 0);
    memcpy(token, m + 8, NPNS_TOKEN_CHARS);
    return res;
}
static void npns_service_checks(uint32_t *m) {
    uint32_t npns = 0, unserved = 0;
    CHECK(h_sf_Connect(&npns, "npns:u") == RES_OK && npns, "npns:u has a direct service session");
    CHECK(h_sf_Connect(&unserved, "npns:s") == 0xe15u && h_sf_Connect(&unserved, "npns:a") == 0xe15u, "the system's npns names remain unserved");
    if (!npns) return;

    const uint32_t reserved[2] = {0};
    CHECK(irs_run_request(npns, NPNS_LISTEN_TO_MY_APPLICATION_ID, m, reserved, sizeof reserved, 0) == RES_OK, "npns:u listens for the application");
    int before = events;
    CHECK(request(npns, m, NPNS_GET_RECEIVE_EVENT) == RES_OK && m[6] == RES_OK && m[1] >> 31 && m[2] == 2 && m[3] == (uint32_t)(0x1000 + before + 1),
          "npns:u returns one copied receive event");

    uint8_t notification[0x10a0], untouched[sizeof notification];
    memset(notification, 0xa5, sizeof notification); memcpy(untouched, notification, sizeof untouched);
    const uint32_t version[1] = {2};
    CHECK(irs_request(npns, NPNS_RECEIVE, m, version, sizeof version, 0, notification, sizeof notification) == 0x69au, "an empty queue ends the client's Receive loop");
    CHECK(!memcmp(notification, untouched, sizeof notification), "Receive leaves the caller's notification alone");

    char anna[NPNS_TOKEN_CHARS] = {0}, again[NPNS_TOKEN_CHARS] = {0}, ben[NPNS_TOKEN_CHARS] = {0};
    CHECK(npns_token(npns, m, 1, anna) == RES_OK && npns_token(npns, m, 1, again) == RES_OK && npns_token(npns, m, 7, ben) == RES_OK, "npns:u creates tokens");
    CHECK(!memchr(anna, 0, sizeof anna), "a token fills its 40 characters");
    CHECK(!memcmp(anna, again, sizeof anna) && memcmp(anna, ben, sizeof anna), "a token is the player's own and stays the same");
    CHECK(irs_run_request(npns, NPNS_CREATE_TOKEN, m, reserved, sizeof reserved, 0) == 0x1ce0au, "CreateToken rejects a short body");
    CHECK(request(npns, m, 103) == RES_OK && m[6] == 0xf601u, "npns:u rejects unimplemented commands");
    h_sf_Close(npns);
}
// The same on a domain session as the SDK's notif:a client sends it: the process ID in a special header when pid, one B descriptor (the buffer buf) when buf, the domain header for
// object 1 at the first 16-byte boundary after them, then "SFCI"
static Result domain_request(uint32_t h, uint32_t *m, unsigned cmd, int pid, void *buf, uint32_t size) {
    memset(m, 0xcc, 0x100);
    m[0] = 4 | (buf ? 1u << 24 : 0); m[1] = 16 | (pid ? 1u << 31 : 0);
    uint32_t *p = m + 2;
    if (pid) { *p++ = 1; *p++ = 0; *p++ = 0; }
    if (buf) { uint64_t a = (uint64_t)(uintptr_t)buf; *p++ = size; *p++ = (uint32_t)a; *p++ = (uint32_t)(a >> 32 & 0xf) << 28 | (uint32_t)(a >> 36 & 7) << 2; }
    size_t cm = ((size_t)((uint8_t *)p - (uint8_t *)m) + 15) & ~(size_t)15;
    uint32_t *d = (uint32_t *)((uint8_t *)m + cm);
    d[0] = 1 | 16u << 16; d[1] = 1; d[2] = d[3] = 0;   // domain header: send a message to object 1, 16 bytes of data
    d[4] = 0x49434653; d[5] = 0; d[6] = cmd; d[7] = 0;
    return h_sf_Send(h, m, 0x100);
}
// A request on object id of a domain, with a receive list of one buffer when recv: the response's result, its raw output at *out
static Result object_request(uint32_t h, uint32_t id, unsigned cmd, void *recv, uint16_t size, uint32_t **out) {
    static uint32_t m[0x40];
    memset(m, 0, sizeof m);
    m[0] = 4; m[1] = 12 | (recv ? 3u << 10 : 0);   // 2 alignment words, the domain header's 4, SFCI's 4, 2 words of arguments; a receive list of one entry has flag 3
    uint32_t *d = m + 4;
    d[0] = 1 | 24u << 16; d[1] = id;
    d[4] = 0x49434653; d[6] = cmd;
    if (recv) { uint64_t a = (uint64_t)(uintptr_t)recv; m[14] = (uint32_t)a; m[15] = (uint32_t)(a >> 32 & 0xffff) | (uint32_t)size << 16; }
    if (h_sf_Send(h, m, sizeof m) != RES_OK) return RES_FAIL;
    size_t cm = 4;
    if (m[1] >> 31) cm = m[2] >> 1 & 15 && m[2] >> 5 & 15 ? 8 : 4;
    *out = m + cm + 8;   // past the domain's header and SFCO
    return m[cm + 4] == 0x4f434653 ? m[cm + 6] : RES_FAIL;
}
// A request on an object with arguments, a buffer the service reads (send) or fills, and another object of the domain, which follows the raw data
static Result object_call(uint32_t h, uint32_t id, unsigned cmd, const void *in, size_t n, void *buf, uint32_t size, int send, uint32_t object, uint32_t **out) {
    static uint32_t m[0x40];
    memset(m, 0, sizeof m);
    unsigned nbuf = buf ? 1 : 0;
    m[0] = 4 | (nbuf << (send ? 20 : 24)); m[1] = 20;
    if (buf) { uint64_t a = (uint64_t)(uintptr_t)buf; m[2] = size; m[3] = (uint32_t)a; m[4] = (uint32_t)(a >> 32 & 0xf) << 28 | (uint32_t)(a >> 36 & 7) << 2; }
    uint32_t *d = m + (buf ? 8 : 4);
    d[0] = 1 | (object ? 1u << 8 : 0) | (uint32_t)(16 + n) << 16; d[1] = id;
    d[4] = 0x49434653; d[6] = cmd;
    if (n) memcpy(d + 8, in, n);
    if (object) memcpy((uint8_t *)(d + 8) + n, &object, 4);
    if (h_sf_Send(h, m, sizeof m) != RES_OK) return RES_FAIL;
    size_t cm = 4;
    if (m[1] >> 31) cm = m[2] >> 1 & 15 && m[2] >> 5 & 15 ? 8 : 4;
    *out = m + cm + 8;
    return m[cm + 4] == 0x4f434653 ? m[cm + 6] : RES_FAIL;
}
#include "sf_table_check.h"
// What appletOE gives an application that starts a library applet or another program itself: objects 2 the proxy, 3 the applet creator, 4 its own functions
static void am_checks(void) {
    uint32_t h = 0, creator = 0, *out = NULL;
    CHECK(h_sf_Connect(&h, "appletOE") == RES_OK && h_sf_ToDomain(&creator, h) == RES_OK && object_request(h, 1, 0, NULL, 0, &out) == RES_OK, "appletOE's proxy");
    CHECK(object_request(h, 2, 11, NULL, 0, &out) == RES_OK && out[0] == 3 && object_request(h, 2, 20, NULL, 0, &out) == RES_OK && out[0] == 4, "the applet creator and the application's functions");

    int64_t size = 8, at = 0; char text[8] = "param", back[8] = {0};
    CHECK(object_call(h, 3, 10, &size, 8, NULL, 0, 0, 0, &out) == RES_OK && out[0] == 5, "CreateStorage");
    CHECK(object_request(h, 5, 0, NULL, 0, &out) == RES_OK && out[0] == 6 && object_request(h, 5, 1, NULL, 0, &out) == AM_BAD_RANGE, "a storage of memory opens as data, not as a handle");
    CHECK(object_request(h, 6, 0, NULL, 0, &out) == RES_OK && out[0] == 8, "its size");
    CHECK(object_call(h, 6, 10, &at, 8, text, 8, 1, 0, &out) == RES_OK && object_call(h, 6, 11, &at, 8, back, 8, 0, 0, &out) == RES_OK && !strcmp(back, "param"), "what is written is read back");
    at = 1; CHECK(object_call(h, 6, 10, &at, 8, text, 8, 1, 0, &out) == AM_BAD_RANGE, "a write past the end is refused");
    at = -1; CHECK(object_call(h, 6, 11, &at, 8, back, 1, 0, 0, &out) == AM_BAD_RANGE, "so is a negative offset");
    size = -1; CHECK(object_call(h, 3, 10, &size, 8, NULL, 0, 0, 0, &out) == AM_BAD_RANGE, "and a negative size");

    // A library applet: it takes its arguments, and starting it ends it as canceled
    uint32_t applet[2] = {0x11, 0}; signalled = 0;
    CHECK(object_call(h, 3, 0, applet, 8, NULL, 0, 0, 0, &out) == RES_OK && out[0] == 7, "CreateLibraryApplet");
    CHECK(object_request(h, 7, 1, NULL, 0, &out) == RES_OK && !*(uint8_t *)out && !signalled, "it has not ended before it starts");
    CHECK(object_call(h, 7, 100, NULL, 0, NULL, 0, 0, 5, &out) == RES_OK, "PushInData takes a storage");
    CHECK(object_request(h, 7, 0, NULL, 0, &out) == RES_OK && object_request(h, 7, 10, NULL, 0, &out) == RES_OK && signalled == 0x2000u + (unsigned)events, "Start signals its state event");
    CHECK(object_request(h, 7, 1, NULL, 0, &out) == RES_OK && *(uint8_t *)out == 1 && object_request(h, 7, 30, NULL, 0, &out) == AM_CANCELED, "it has ended, canceled by the player");
    CHECK(object_request(h, 7, 101, NULL, 0, &out) == AM_NO_DATA, "and gives no data back");

    // Another program: the channel's storage is what it is given
    struct { uint32_t kind, pad; uint64_t value; } program = {0, 0, 2};
    CHECK(object_call(h, 4, 122, NULL, 0, NULL, 0, 0, 5, &out) == RES_OK, "UnpopToUserChannel");
    CHECK(object_call(h, 4, 122, NULL, 0, NULL, 0, 0, 7, &out) == AM_BAD_RANGE && object_request(h, 4, 122, NULL, 0, &out) == AM_BAD_RANGE, "takes a storage only");
    object_call(h, 4, 120, &program, sizeof program, NULL, 0, 0, 0, &out);
    CHECK(started.calls == 1 && started.how == 1 && started.index == 2 && started.n == 8 && !memcmp(started.param, "para", 4), "ExecuteProgram starts program 2 with it");
    CHECK(object_request(h, 4, 121, NULL, 0, &out) == RES_OK, "ClearUserChannel");
    program.kind = 2; object_call(h, 4, 120, &program, sizeof program, NULL, 0, 0, 0, &out);
    CHECK(started.calls == 2 && started.how == 2 && started.n == 0, "a restart, with nothing left to give");
    program.kind = 1; CHECK(object_call(h, 4, 120, &program, sizeof program, NULL, 0, 0, 0, &out) == RES_FAIL && started.calls == 2, "a program the host cannot start is refused");
    uint64_t other = 0x0100000000001234; int ended = shutdowns;
    CHECK(object_call(h, 4, 12, &other, 8, NULL, 0, 0, 0, &out) == RES_OK && started.calls == 2 && shutdowns == ended + 1, "another application ends this one");
    other = 0; object_call(h, 4, 12, &other, 8, NULL, 0, 0, 0, &out);
    CHECK(started.calls == 3 && started.how == 3, "no ID is this one again");
    h_sf_Close(h);
}
static void app_service_checks(uint32_t *m) {
    unsigned long n; const sf_service_ent *reg = sf_registered(&n); unsigned tables = 0;
    for (unsigned long k = 0; k < n; k++) {
        if (reg[k].iface) { tables++; check_table(reg[k].iface, 0); }
        for (unsigned long j = 0; j < k; j++) CHECK(strncmp(reg[j].name, reg[k].name, 8), "a service name is served once");
    }
    check_table(&hid_commands, 0);
    CHECK(tables >= 20, "the application services have tables");

    // friend:u as the SDK's nn::friends client talks to it: the creator in a domain, the service and its notifications as objects of that domain
    uint32_t h = 0, creator = 0, *out = NULL; int before = events;
    CHECK(h_sf_Connect(&h, "friend:u") == RES_OK && h_sf_ToDomain(&creator, h) == RES_OK && creator == 1, "friend:u converts to a domain");
    CHECK(object_request(h, 1, 0, NULL, 0, &out) == RES_OK && out[-8] == 1 && out[0] == 2, "CreateFriendService returns object 2 of the domain");
    CHECK(object_request(h, 1, 1, NULL, 0, &out) == RES_OK && out[0] == 3, "CreateNotificationService returns object 3");
    CHECK(events == before, "creating the services makes no event");

    // set and olsc:u: the values the SDK's wrappers read, and a backup request that ends without the servers
    uint32_t set = 0, first = 0; char codes[4][8] = {{0}}, name[0x80];
    CHECK(h_sf_Connect(&set, "set") == RES_OK && h_sf_ToDomain(&first, set) == RES_OK, "set opens");
    CHECK(object_request(set, 1, 0, NULL, 0, &out) == RES_OK && !memcmp(out, "en-US\0\0", 8), "GetLanguageCode");
    CHECK(object_request(set, 1, 5, codes, sizeof codes, &out) == RES_OK && out[0] == 3 && !strcmp(codes[2], "l2") && !codes[3][0], "GetAvailableLanguageCodes2 lists them");
    CHECK(object_request(set, 1, 6, NULL, 0, &out) == RES_OK && out[0] == 3, "GetAvailableLanguageCodeCount2");
    CHECK(object_request(set, 1, 4, NULL, 0, &out) == RES_OK && out[0] == 1, "GetRegionCode");
    h_sf_Close(set);
    CHECK(h_sf_Connect(&set, "set") == RES_OK && h_sf_ToDomain(&first, set) == RES_OK && domain_request(set, m, 11, 0, name, sizeof name) == RES_OK && !strcmp(name, "Nintendo Switch"), "GetDeviceNickName");
    h_sf_Close(set);
    CHECK(h_sf_Connect(&set, "olsc:u") == RES_OK && h_sf_ToDomain(&first, set) == RES_OK && object_request(set, 1, 27, NULL, 0, &out) == RES_OK && out[0] == 2, "a backup starts a request");
    CHECK(object_request(set, 2, 3, NULL, 0, &out) == RES_OK && events == before + 1 && object_request(set, 2, 0, NULL, 0, &out) == (110 | 300 << 9), "it ends at once, without the servers");
    h_sf_Close(set);
    before = events;
    identity = 0;
    CHECK(object_request(h, 2, 10120, NULL, 0, &out) == RES_OK && out[0] == 0, "no friend list without an identity");
    CHECK(object_request(h, 2, 10121, NULL, 0, &out) == NO_INTERNET, "and none to be fetched");
    identity = 7;
    CHECK(object_request(h, 2, 10120, NULL, 0, &out) == RES_OK && out[0] == 1, "a friend list with one");
    CHECK(object_request(h, 2, 10200, NULL, 0, &out) == NO_INTERNET, "what needs the servers says so");
    CHECK(object_request(h, 3, 2, NULL, 0, &out) == FRIENDS_QUEUE_EMPTY, "no friend notification is queued");
    CHECK(object_request(h, 3, 0, NULL, 0, &out) == RES_OK && events == before + 1, "the notification event exists");
    CHECK(object_request(h, 2, 65000, NULL, 0, &out) == SF_UNKNOWN_COMMAND, "a command no table has is unknown");
    CHECK(object_request(h, 9, 0, NULL, 0, &out) == SF_TARGET_NOT_FOUND, "an object that is not in the domain is not found");
    memset(m, 0, 0x100); m[0] = 4; m[1] = 8; m[4] = 2; m[5] = 3;   // the domain header's close message for object 3
    CHECK(h_sf_Send(h, m, 0x100) == RES_OK, "closing a domain object");
    CHECK(object_request(h, 3, 2, NULL, 0, &out) == SF_TARGET_NOT_FOUND, "a closed object is gone");
    CHECK(object_request(h, 1, 1, NULL, 0, &out) == RES_OK && out[0] == 3, "its ID is used again");
    uint32_t dup = 0;
    CHECK(h_sf_Dup(&dup, h) == RES_OK && object_request(dup, 2, 10120, NULL, 0, &out) == RES_OK, "a duplicate session sees the domain's objects");
    h_sf_Close(h);
    CHECK(object_request(dup, 2, 10120, NULL, 0, &out) == RES_OK, "the domain lives until its last session closes");
    h_sf_Close(dup);

    // Outside a domain an object is a session of its own, moved to the client
    CHECK(h_sf_Connect(&h, "pctl") == RES_OK && request(h, m, 0) == RES_OK && m[1] >> 31 && m[2] == 1u << 5 && m[6] == RES_OK, "pctl's service moves to the client");
    uint32_t service = m[3];
    CHECK(request(service, m, 1018) == RES_OK && m[6] == RES_OK && m[8] == 1, "free communication is available");
    before = events;
    CHECK(request(service, m, 1457) == RES_OK && m[2] == 1u << 1 && events == before + 1, "the play timer's event is a handle");
    h_sf_Close(service); h_sf_Close(h);

    // appletOE: the application proxy and its interfaces, as objects of one domain
    CHECK(h_sf_Connect(&h, "appletOE") == RES_OK && h_sf_ToDomain(&creator, h) == RES_OK, "appletOE converts to a domain");
    CHECK(object_request(h, 1, 0, NULL, 0, &out) == RES_OK && out[0] == 2, "OpenApplicationProxy returns the proxy");
    CHECK(object_request(h, 2, 0, NULL, 0, &out) == RES_OK && out[0] == 3 && object_request(h, 2, 20, NULL, 0, &out) == RES_OK && out[0] == 4, "its interfaces are objects 3 and 4");
    CHECK(object_request(h, 3, 1, NULL, 0, &out) == AM_NO_MESSAGES, "no applet message is waiting");
    CHECK(object_request(h, 3, 5, NULL, 0, &out) == RES_OK && *(uint8_t *)out == 1, "the console is docked");
    CHECK(object_request(h, 4, 1, NULL, 0, &out) == AM_NO_DATA && object_request(h, 4, 40, NULL, 0, &out) == RES_OK && *(uint8_t *)out == 1, "no launch parameter, and the game is running");
    CHECK(object_request(h, 4, 123, NULL, 0, &out) == RES_OK && out[0] == UINT32_MAX, "no program ran before this one");
    h_sf_Close(h);

    am_checks();

    // An operation that is over when it starts: its event is signalled and its result says why
    CHECK(h_sf_Connect(&h, "bcat:u") == RES_OK && h_sf_ToDomain(&creator, h) == RES_OK, "bcat:u converts to a domain");
    CHECK(object_request(h, 1, 0, NULL, 0, &out) == RES_OK && object_request(h, 2, 10100, NULL, 0, &out) == RES_OK && out[0] == 3, "a delivery cache sync is an object");
    signalled = 0;
    CHECK(object_request(h, 3, 0, NULL, 0, &out) == RES_OK && signalled == 0x2000u + (unsigned)events, "its event has fired");
    uint32_t progress[0x80]; memset(progress, 0xa5, sizeof progress);
    CHECK(object_request(h, 3, 1, progress, sizeof progress, &out) == RES_OK && progress[0] == 9 && progress[1] == NO_INTERNET && !progress[2], "the progress arrives through the receive list");
    h_sf_Close(h);
}
int main(void) {
    uint32_t m[0x40], h = 0;
    CHECK(h_sf_Connect(&h, "olsc:u") == RES_OK && h, "olsc:u is served");
    CHECK(request(h, m, 0) == RES_OK, "olsc:u request");
    CHECK(!(m[1] >> 31) && m[4] == 0x4f434653 && m[6] == RES_OK, "olsc:u: success, no special header, SFCO at +0x10");
    CHECK(h_sf_Connect(&h, "chat:u") == 0xe15u, "a service the host does not serve is not registered");

    uint32_t irs = 0;
    CHECK(h_sf_Connect(&irs, "irs") == RES_OK && irs, "IRS has a direct service session");
    if (irs) {
        memset(m, 0, sizeof m);
        m[0] = 4; m[1] = 9; m[4] = 0x49434653; m[6] = 311; m[8] = 0x20;
        CHECK(h_sf_Send(irs, m, sizeof m) == RES_OK && m[6] == RES_OK && m[8] == 8, "IRS handheld camera handle selects device eight");
        CHECK(request(irs, m, 302) == RES_OK && m[6] == RES_OK, "IRS activation succeeds");
        CHECK(request(irs, m, 304) == RES_OK && m[6] == RES_OK && m[3] == 0x2001 && m[1] >> 31 && m[2] == 2,
              "IRS returns one copied shared memory handle");
        CHECK(shared && shared->size == 0x8000, "IRS status manager has its ABI size");
        irs_control_checks(irs, m);
        irs_run_checks(irs, m);
        if (shared) {
            const uint32_t *words = shared->bytes;
            for (size_t camera = 0; camera < 9; ++camera) {
                size_t at = camera * 0xe30 / sizeof *words;
                CHECK(words[at] == 2 && words[at + 1] == 0 && words[at + 2] == 0 && words[at + 6] == 0,
                      "each camera is disconnected, stopped and has no samples");
            }
        }
        CHECK(irs_cluster_request(irs, m, 0, 1) == RES_OK, "IRS accepts minimum clustering gain without a camera");
        CHECK(irs_cluster_request(irs, m, 0xffff0008, 16) == RES_OK,
              "IRS accepts handheld, ignores reserved handle bytes and accepts maximum clustering gain");
        CHECK(irs_cluster_request(irs, m, 9, 8) == 0x198cdu, "IRS rejects an out-of-range clustering player index");
        CHECK(irs_cluster_request(irs, m, 0x100, 8) == 0x198cdu, "IRS rejects a nonzero clustering camera type");
        CHECK(irs_cluster_request(irs, m, 0, 0) == 0x19ccdu, "IRS rejects clustering gain below one");
        CHECK(irs_cluster_request(irs, m, 0, 17) == 0x19ccdu, "IRS rejects clustering gain above sixteen");
        CHECK(request(irs, m, 307) == RES_OK && m[6] == 0x1ce0au, "IRS rejects a truncated clustering configuration");
        h_sf_Close(irs);
    }
    hid_service_checks(m);

    uint32_t mn = 0, unserved = 0;
    CHECK(h_sf_Connect(&mn, "mnpp:app") == RES_OK && mn && mn != h, "mnpp:app is served");
    CHECK(h_sf_Connect(&unserved, "mnpp:sys") == 0xe15u && h_sf_Connect(&unserved, "mnpp:web") == 0xe15u, "other mnpp service names remain unserved");
    if (mn) {
        uint8_t empty[sizeof m - 0x20] = {0};
        // Initialize: PID in a special header, reserved u64 after SFCI; 3 alignment words + 4 CMIF words + 2 input words.
        memset(m, 0xcc, sizeof m);
        m[0] = 4; m[1] = 9 | 1u << 31;
        m[2] = 1; m[3] = 0x1234; m[4] = 0;   // PID descriptor, no copied or moved handles
        m[8] = 0x49434653; m[9] = 0; m[10] = 0; m[11] = 0;
        m[12] = m[13] = 0;
        CHECK(h_sf_Send(mn, m, sizeof m) == RES_OK, "mnpp:app Initialize with a PID and reserved u64");
        CHECK(m[0] == 0 && !(m[1] >> 31) && m[4] == 0x4f434653 && m[6] == RES_OK, "Initialize: success, no descriptors or handles");
        CHECK(!memcmp(m + 8, empty, sizeof empty), "Initialize returns no output data");

        // SubmitEvent: Uid after SFCI and a type-0x5 input buffer (one A descriptor); no output or retained event.
        uint8_t event[32], before[sizeof event];
        memset(event, 0xa5, sizeof event); memcpy(before, event, sizeof event);
        memset(m, 0xcc, sizeof m);
        uint64_t address = (uint64_t)(uintptr_t)event;
        m[0] = 4 | 1u << 20; m[1] = 11;   // 3 alignment words + 4 CMIF words + 4 Uid words
        m[2] = sizeof event; m[3] = (uint32_t)address;
        m[4] = (uint32_t)(address >> 32 & 0xf) << 28 | (uint32_t)(address >> 36 & 0x3fffff) << 2;
        m[8] = 0x49434653; m[9] = 0; m[10] = 1; m[11] = 0;
        m[12] = 1; m[13] = 2; m[14] = 3; m[15] = 4;
        CHECK(h_sf_Send(mn, m, sizeof m) == RES_OK, "mnpp:app SubmitEvent with a Uid and input buffer");
        CHECK(m[0] == 0 && !(m[1] >> 31) && m[4] == 0x4f434653 && m[6] == RES_OK, "SubmitEvent: success, no descriptors or handles");
        CHECK(!memcmp(m + 8, empty, sizeof empty), "SubmitEvent returns no output data");
        CHECK(!memcmp(event, before, sizeof event), "SubmitEvent leaves the input buffer untouched");
        h_sf_Close(mn);
    }

    // notif:a as nn::notification::ListAlarmSettings reaches it: connect, a domain, Initialize with the process ID, then List into the caller's array, which stays untouched
    uint32_t notif = 0, obj = 0; uint8_t alarms[8 * 0x40], before[sizeof alarms];
    memset(alarms, 0xa5, sizeof alarms); memcpy(before, alarms, sizeof alarms);
    CHECK(h_sf_Connect(&notif, "notif:a") == RES_OK && notif, "notif:a is served");
    CHECK(h_sf_ToDomain(&obj, notif) == RES_OK && obj == 1, "notif:a converts to a domain");
    CHECK(domain_request(notif, m, 1000, 1, NULL, 0) == RES_OK && m[8] == 0x4f434653 && m[10] == RES_OK, "notif:a Initialize with the process ID: success");
    CHECK(domain_request(notif, m, 520, 0, alarms, sizeof alarms) == RES_OK && m[8] == 0x4f434653 && m[10] == RES_OK, "notif:a ListAlarmSettings: success");
    CHECK(m[12] == 0, "no alarms listed");
    CHECK(!memcmp(alarms, before, sizeof alarms), "the caller's alarm array is not written");
    CHECK(domain_request(notif, m, 500, 0, alarms, 0x40) == RES_OK && m[10] == RES_OK && m[12] == 0, "notif:a RegisterAlarmSetting: success, ID 0");

    uint32_t cam = 0;
    CHECK(h_cam_Context(&cam) == RES_OK && cam, "the camera context is a host session");
    CHECK(request(cam, m, 3) == RES_OK && m[4] == 0x4f434653 && m[6] == RES_OK && !(m[1] >> 31), "initializing the camera library: success");
    CHECK(request(cam, m, 29) == RES_OK && m[6] == 0x7c4u && !(m[1] >> 31), "querying the device: 0x7c4, no camera device");
    CHECK(events == 0, "no event made for a failing command");
    CHECK(request(cam, m, 21) == RES_OK, "the camera's event");
    CHECK(m[1] >> 31 && (m[2] >> 1 & 15) == 1 && (m[2] & 1) == 0 && (m[2] >> 5 & 15) == 0, "special header: one copy handle, no process ID, no move handle");
    CHECK(m[3] == 0x1001 && events == 1, "the copied handle is the new event's read end");
    CHECK(m[4] == 0x4f434653 && m[6] == RES_OK, "SFCO stays at +0x10 after the special header and handle");
    CHECK((m[1] & 0x3ff) == (0x100 - 0x10) / 4, "the data words start after the handle");
    uint32_t dup = 0;
    CHECK(h_sf_Dup(&dup, cam) == RES_OK && dup && dup != cam, "a duplicate of the camera session");
    CHECK(request(dup, m, 5) == RES_OK && m[6] == 0x7c4u, "the duplicate answers as the camera");
    CHECK(request(dup, m, 4) == RES_OK && m[6] == RES_OK, "finalizing the camera library: success");
    h_sf_Close(dup); h_sf_Close(cam); h_sf_Close(h);
    bt_service_checks(m);
    npns_service_checks(m);
    app_service_checks(m);

    // Shared ownership across duplicate handles (closing in both orders), per-slot domain flags, and concurrent close during an in-flight request
    {
        // Order 1: duplicate then close original first; duplicate still responds and destructor runs once on final close
        count_svc s1 = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .alive = 1};
        uint32_t orig = sf_session("count1", count_answer, &s1, count_close), d1 = 0, d2 = 0, dom_obj = 0;
        CHECK(orig && h_sf_Dup(&d1, orig) == RES_OK && d1 && d1 != orig, "duplicate counting service (order 1)");
        CHECK(h_sf_DupEx(&d2, d1, 3) == RES_OK && d2 && d2 != orig && d2 != d1, "DuplicateSessionEx clones duplicate");
        CHECK(h_sf_ToDomain(&dom_obj, d2) == RES_OK && dom_obj == 1, "convert one duplicate to domain");
        h_sf_Close(orig);
        CHECK(s1.closes == 0 && s1.alive == 1, "closing original leaves shared owner alive");
        CHECK(request(orig, m, 1) == 0xe401u, "closed original handle is rejected");
        CHECK(request(d1, m, 1) == RES_OK && m[4] == 0x4f434653 && m[6] == RES_OK && m[8] == 1, "non-domain duplicate still responds after original closes");
        CHECK(domain_request(d2, m, 2, 0, NULL, 0) == RES_OK && m[8] == 0x4f434653 && m[10] == RES_OK && m[12] == 2, "domain duplicate keeps independent domain flag");
        h_sf_Close(d1);
        CHECK(s1.closes == 0 && s1.alive == 1, "closing second handle still keeps shared owner alive");
        CHECK(domain_request(d2, m, 3, 0, NULL, 0) == RES_OK && m[10] == RES_OK && m[12] == 3, "last remaining handle still responds");
        h_sf_Close(d2);
        CHECK(s1.closes == 1 && s1.alive == 0 && s1.calls == 3, "destructor runs exactly once after last handle closes (original-first)");

        // Order 2: duplicate then close duplicate first; original still responds and destructor runs once on final close
        count_svc s2 = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .alive = 1};
        orig = sf_session("count2", count_answer, &s2, count_close); d1 = 0;
        CHECK(orig && h_sf_Dup(&d1, orig) == RES_OK && d1 != orig, "duplicate counting service (order 2)");
        h_sf_Close(d1);
        CHECK(s2.closes == 0 && s2.alive == 1, "closing duplicate first leaves original alive");
        CHECK(request(orig, m, 1) == RES_OK && m[6] == RES_OK && m[8] == 1, "original responds after duplicate closes");
        h_sf_Close(orig);
        CHECK(s2.closes == 1 && s2.alive == 0 && s2.calls == 1, "destructor runs exactly once after last handle closes (duplicate-first)");

        // In-flight request coordinated with concurrent handle close and slot reuse
        count_svc s3 = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .alive = 1, .gate = 1};
        uint32_t live = sf_session("count3", count_answer, &s3, count_close);
        inflight_req req = {.h = live};
        pthread_t th;
        CHECK(!pthread_create(&th, NULL, inflight_worker, &req), "start in-flight request thread");
        pthread_mutex_lock(&s3.mu);
        while (!s3.entered) pthread_cond_wait(&s3.cv, &s3.mu);
        pthread_mutex_unlock(&s3.mu);

        h_sf_Close(live);
        CHECK(sf_slot(live) < 0, "handle slot closes while request is in flight");
        uint32_t reused = sf_session("reused", NULL, NULL, NULL);
        CHECK(reused == live, "closed slot can be reused while earlier request is still running");
        pthread_mutex_lock(&s3.mu);
        CHECK(s3.closes == 0 && s3.alive == 1, "destructor waits while request holds temporary owner reference");
        s3.release = 1;
        pthread_cond_broadcast(&s3.cv);
        pthread_mutex_unlock(&s3.mu);

        pthread_join(th, NULL);
        CHECK(req.res == RES_OK && req.msg[4] == 0x4f434653 && req.msg[6] == RES_OK && req.msg[8] == 1,
              "in-flight request completes reply after handle closed and slot was reused");
        CHECK(s3.closes == 1 && s3.alive == 0 && s3.calls == 1, "destructor runs exactly once when last in-flight request finishes");
        h_sf_Close(reused);
    }
    // SDK 0 36-bit HIPC buffer descriptors: restore bits 36+ only on SDK 0 when unique, keep non-colliding
    // module/guest-AS/host-stack pointers untouched, and reject ambiguous resolutions fail-closed.
    {
        uint64_t trunc = 0x123456000ull, restored = 0x7123456000ull, out = 0;
        uint32_t lo = (uint32_t)trunc, mid4 = (uint32_t)(trunc >> 32 & 0xf);

        // SDK 16 never calls the 36-bit resolver.
        test_sdk_major = 16; test_resolve_calls = 0; test_resolve_rc = 1; test_resolve_out = restored;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == 0 && out == trunc && test_resolve_calls == 0,
              "SDK 16 leaves low 36-bit descriptor address untouched");

        // SDK 0 resolves a unique truncated guest address and forwards the buffer size.
        test_sdk_major = 0; test_resolve_calls = 0; test_resolve_rc = 1; test_resolve_out = restored;
        test_guest_lo = test_guest_hi = test_mod_addr = 0;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == 0 && out == restored && test_resolve_calls == 1 &&
              test_resolve_in == trunc && test_resolve_size == 0x400,
              "SDK 0 restores bits 36+ for a truncated guest descriptor");

        // SDK 0 leaves descriptors with non-zero high bits untouched.
        test_resolve_calls = 0;
        CHECK(sf_desc_addr(lo, mid4, 7, 0x400, &out) == 0 && out == restored && test_resolve_calls == 0,
              "SDK 0 keeps full address when hi bits are set");

        // SDK 0 keeps loaded module, low guest-AS, and host-stack pointers when no higher guest candidate collides.
        test_mod_addr = (uintptr_t)trunc; test_resolve_calls = 0; test_resolve_rc = 0;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == 0 && out == trunc && test_resolve_calls == 1,
              "SDK 0 keeps non-colliding loaded module address untouched");
        // Colliding loaded module vs backed guest address above 2^36 is rejected as ambiguous.
        test_resolve_rc = 1; test_resolve_out = restored;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == -1 && out == 0,
              "SDK 0 rejects module address colliding with backed guest address");
        test_mod_addr = 0;

        test_guest_lo = (uintptr_t)trunc; test_guest_hi = (uintptr_t)trunc + 0x10000;
        test_resolve_rc = 1; test_resolve_out = trunc;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == 0 && out == trunc,
              "SDK 0 keeps unique low address already inside guest AS");
        test_resolve_rc = 1; test_resolve_out = restored;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == -1 && out == 0,
              "SDK 0 rejects low guest-AS address colliding with higher backed guest address");
        test_guest_lo = test_guest_hi = 0;

        // Use an address on the real Darwin thread stack (under ASan detect_stack_use_after_return, locals move to the fake stack).
        uintptr_t sp_top = (uintptr_t)pthread_get_stackaddr_np(pthread_self()), sp_sz = pthread_get_stacksize_np(pthread_self());
        uint64_t stack_addr = sp_top - (sp_sz >= 0x2000 ? 0x1000 : sp_sz / 2);
        test_resolve_calls = 0; test_resolve_rc = 0;
        CHECK(sf_desc_addr((uint32_t)stack_addr, (uint32_t)(stack_addr >> 32 & 0xf), (uint32_t)(stack_addr >> 36), 64, &out) == 0 && out == stack_addr,
              "SDK 0 keeps non-colliding calling host-thread stack address untouched");
        if ((stack_addr >> 36) == 0) {
            test_resolve_rc = 1; test_resolve_out = stack_addr | (UINT64_C(7) << 36);
            CHECK(sf_desc_addr((uint32_t)stack_addr, (uint32_t)(stack_addr >> 32 & 0xf), 0, 64, &out) == -1 && out == 0,
                  "SDK 0 rejects host-stack address colliding with backed guest address");
        }

        // Ambiguous guest resolution (-1) fails sf_desc_addr and aborts sf_send_sync_request before invoking the handler.
        test_resolve_rc = -1; test_resolve_out = 0;
        CHECK(sf_desc_addr(lo, mid4, 0, 0x400, &out) == -1 && out == 0,
              "SDK 0 rejects ambiguous guest resolution");
        count_svc amb = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .alive = 1 };
        uint32_t amb_h = sf_session("amb", count_answer, &amb, count_close);
        uint32_t amsg[0x40];
        memset(amsg, 0, sizeof amsg);
        amsg[0] = 4u | (1u << 16);   // type 4, 1 X descriptor
        amsg[1] = 8u;
        amsg[2] = (0x40u << 16) | (mid4 << 12);
        amsg[3] = lo;
        amsg[4] = 0x49434653u; amsg[6] = 1u;
        CHECK(h_sf_Send(amb_h, amsg, sizeof amsg) == 0xe401u && amb.calls == 0,
              "SDK 0 SendSyncRequest rejects ambiguous X descriptor without calling service");
        memset(amsg, 0, sizeof amsg);
        amsg[0] = 4u | (1u << 20);   // type 4, 1 A descriptor
        amsg[1] = 8u;
        amsg[2] = 0x40u;
        amsg[3] = lo;
        amsg[4] = mid4 << 28;
        amsg[8] = 0x49434653u; amsg[10] = 1u;
        CHECK(h_sf_Send(amb_h, amsg, sizeof amsg) == 0xe401u && amb.calls == 0,
              "SDK 0 SendSyncRequest rejects ambiguous A descriptor without calling service");
        h_sf_Close(amb_h);

        test_sdk_major = 16; test_resolve_rc = 0; test_resolve_out = 0;
    }
    printf("t_sf: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
