// The code plugins of an iOS build on the Mac (hle_exl_pages.c, hle_exl.c, the SVCs): a made-up plugin's start is captured at two addresses, dm/tools/code_plugins.py makes the signed
// pages, and the start runs again on them, as an iPhone does. dm/tools/tests/test_code_plugins.py drives it:
//   t_exl_pages capture <DM_EXL_CAPTURE's folder> <variant>     one capture at DM_EXL_BASE
//   t_exl_pages run <module folder> <variant>                   the start on the pages of DM_EXL_SIGNED; prints what the game's code returns
#include "../dm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../hle_svc.c"
#include "../hle_exl_pages.c"
#include "../hle_exl.c"

static module_t test_mods[3];
module_t *g_mod = test_mods;
int g_nmod;
struct dm_flags g_flag;
static char g_dir[1024];
static uint8_t *g_test_span;
static int (*g_hook)(void *, int, void *);

int dm_sdk_ounce(void) { return 0; }
int dm_sdk_major(void) { return 16; }
const char *dm_module_dir(void) { return g_dir; }
uint8_t *dm_mod_rtld_slot(size_t *page_out) { if (page_out) *page_out = EXL_PAGE; return g_test_span; }
void hlecount_svc(int num) { (void)num; }
int svc_thread(int num, uint64_t *regs) { (void)num; (void)regs; return 0; }
const hle_readonly_shmem *hle_get_readonly_shmem(uint32_t handle) { (void)handle; return NULL; }
uint32_t hle_new_transfer_memory(hle_transfer_memory memory) { (void)memory; return 0; }
int hle_get_transfer_memory(uint32_t handle, hle_transfer_memory *memory) { (void)handle; (void)memory; return 0; }
void dm_backtrace(uint64_t fp) { (void)fp; }
void guest_clock_read_wait(void) {}
void dm_clock_poll(uint64_t site, const uint64_t *regs) { (void)site; (void)regs; }
uint64_t guest_ns(void) { return 0; }
uint64_t guest_ticks(void) { return 0; }
uint64_t dm_entropy64(void) { return 0; }
int thr_limit_used(void) { return 0; }
int dm_ue_heap_owns(uint64_t a, uint64_t n) { (void)a; (void)n; return 0; }
void gate_obs_set(int id, void (*fn)(uint64_t *, int)) { (void)id; (void)fn; }
void dm_guest_write_prepare(void *addr, size_t size) { (void)addr; (void)size; }
void dm_fault_hook_register(int (*fn)(void *, int, void *)) { g_hook = fn; }
void dm_session_events_code_plugin(const char *name, const char *why) { printf("event %s %s\n", name, *why ? why : "started"); }
module_t *module_of(const void *p) {
    uintptr_t a = (uintptr_t)p;
    for (int i = 0; i < g_nmod; ++i) if (a >= (uintptr_t)g_mod[i].base && a - (uintptr_t)g_mod[i].base < g_mod[i].size) return &g_mod[i];
    return NULL;
}
static void on_fault(int sig, siginfo_t *si, void *uc) { if (!g_hook || !g_hook(si->si_addr, 0, uc)) { static const char m[] = "unhandled fault\n"; (void)!write(2, m, sizeof m - 1); _exit(128 + sig); } }

enum { MOVZ_W0 = 0x52800000, RET = 0xD65F03C0, NOP = 0xD503201F, MODSZ = 4 };
#define MOV_W0(n) (MOVZ_W0 | (uint32_t)(n) << 5)
static uint8_t *g_main, *g_plug_mod, *g_sdk;

// main: functions at 0x0 (returns 1), 0x40 (2), 0x80 (3), 0x4000 (4, the next page). The plugin: callbacks at 0x0 (returns 101) and 0x40 (102), its trampoline pool at 0x4000. sdk: 0x0 (returns 9)
static void place(int k, const char *name, uint8_t *at) {
    module_t *m = &g_mod[k];
    uint32_t *t = mmap(at, MODSZ * EXL_PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
    assert(t == (uint32_t *)at);
    for (size_t i = 0; i < 2 * EXL_PAGE / 4; i++) t[i] = NOP;
    static const struct { int mod, off, value; } fn[] = {{0, 0, 1}, {0, 0x40, 2}, {0, 0x80, 3}, {0, 0x4000, 4}, {1, 0, 101}, {1, 0x40, 102}, {2, 0, 9}};
    for (size_t i = 0; i < sizeof fn / sizeof *fn; i++) if (fn[i].mod == k) { t[fn[i].off / 4] = MOV_W0(fn[i].value); t[fn[i].off / 4 + 1] = RET; }
    assert(!mprotect(t, 2 * EXL_PAGE, PROT_READ | PROT_EXEC));
    sys_icache_invalidate(t, 2 * EXL_PAGE);
    strlcpy(m->name, name, sizeof m->name); m->dir = g_dir; m->base = at; m->size = MODSZ * EXL_PAGE; m->text_end = 2 * EXL_PAGE; m->ro_off = 2 * EXL_PAGE; m->data_off = 2 * EXL_PAGE;
    m->key_page_off = 3 * EXL_PAGE; m->key_page_size = EXL_PAGE; m->loaded = 1; m->init = 4; m->span_slot = at; m->span_len = m->size;
    snprintf(m->build_id, sizeof m->build_id, "%032x", k + 1);
    char p[1100]; snprintf(p, sizeof p, "%s/%s.changed.tsv", g_dir, name); FILE *f = fopen(p, "w"); assert(f);
    fprintf(f, "# BUILD_ID %s\n%s", m->build_id, k ? "" : "0x100\t0x8\n"); fclose(f);
    g_nmod = k + 1;
}

static uint64_t g_views;
static uint32_t *map_code(const uint8_t *src) {
    uint64_t dst = (uintptr_t)g_as + 0x10000 + 0x10000 * g_views++, regs[31] = {dst, dm_exl_process_handle, (uintptr_t)src, 0x1000};
    assert(!svc_dispatch(0x74, regs, 0) && !regs[0]);
    return (uint32_t *)(uintptr_t)dst;
}
static void unmap_code(uint32_t *view, const uint8_t *src) {
    uint64_t regs[31] = {(uintptr_t)view, dm_exl_process_handle, (uintptr_t)src, 0x1000};
    assert(!svc_dispatch(0x75, regs, 0) && !regs[0]);
}
static int call(const uint8_t *f) { return ((int (*)(void))f)(); }
static uint32_t branch(const uint8_t *from, const uint8_t *to) { return 0x14000000u | ((uint32_t)((to - from) / 4) & 0x3FFFFFF); }
static void far_jump(uint32_t *w, const uint8_t *to) { w[0] = 0x58000051; w[1] = 0xD61F0220; memcpy(w + 2, &to, 8); }   // ldr x17, #8; br x17; .quad

// What exlaunch does: a trampoline (the original instruction, then a jump back) in the pool, then the hook; one near, one far. Then it calls through the trampoline and a hooked function
static void plugin_start(const char *variant) {
    const uint8_t *pool = g_plug_mod + 0x4000;
    uint32_t *v = map_code(g_main), *j = map_code(pool);
    j[0] = v[0]; j[1] = branch(pool + 4, g_main + 4);
    v[0] = branch(g_main, g_plug_mod);
    unmap_code(j, pool); unmap_code(v, g_main);
    assert(*(const uint32_t *)g_main == branch(g_main, g_plug_mod));
    assert(call(pool) == 1);
    assert(call(g_main) == 101);

    v = map_code(g_main);
    assert(v[0x10] == MOV_W0(2));
    far_jump(v + 0x10, g_plug_mod + 0x40);
    v[0x40] = NOP + 1;   // main+0x100, which the rewriter owns
    if (!strcmp(variant, "heap")) { uint64_t h = (uintptr_t)malloc(64) ^ (uint64_t)getpid() << 20; memcpy(v + 0x20, &h, 8); }
    if (!strcmp(variant, "other")) v[0x20] = MOV_W0(33);
    unmap_code(v, g_main);
    assert(((const uint32_t *)g_main)[0x40] == NOP);
    assert(call(g_main + 0x40) == 102);
    if (strcmp(variant, "heap")) assert(call(g_main + 0x80) == (!strcmp(variant, "other") ? 33 : 3));

    v = map_code(g_sdk); v[0] = MOV_W0(10); unmap_code(v, g_sdk);
    if (!strcmp(variant, "extra")) { v = map_code(g_main + 0x4000); v[0] = MOV_W0(44); unmap_code(v, g_main + 0x4000); }
    v = map_code(g_main + 2 * EXL_PAGE); v[0] = 0x1234; unmap_code(v, g_main + 2 * EXL_PAGE);
    assert(*(const uint32_t *)(g_main + 2 * EXL_PAGE) == 0x1234);
}

int main(int argc, char **argv) {
    assert(argc == 4);
    int run = !strcmp(argv[1], "run");
    snprintf(g_dir, sizeof g_dir, "%s", argv[2]);
    struct sigaction sa = {.sa_sigaction = on_fault, .sa_flags = SA_SIGINFO}; sigaction(SIGBUS, &sa, NULL); sigaction(SIGSEGV, &sa, NULL);
    const char *names[16] = {"main", "sdk"}; int n = 2;
    size_t len = (3 + 1 + 3 * (MODSZ + 1)) * EXL_PAGE;
    if (run) {
        n = dm_exl_mod_modules(g_dir, names, n, 8);
        if (n == 2) { dm_exl_inits_begin(); puts("no plugin"); return 0; }
        assert(n == 3 && !strcmp(base_name(names[1]), "subsdk9") && (g_test_span = exl_span(&len)));
    } else {
        g_test_span = exl_capture_reserve(len);
        plug_note("subsdk9", ""); g_mod_plugins = 1;
    }
    g_main = g_test_span + 4 * EXL_PAGE; g_plug_mod = g_main + (MODSZ + 1) * EXL_PAGE; g_sdk = g_plug_mod + (MODSZ + 1) * EXL_PAGE;
    place(0, "main", g_main); place(1, "subsdk9", g_plug_mod); place(2, "sdk", g_sdk);
    if (run) for (int i = 0; i < 3; i++) { size_t l; assert(exl_span_slot(&g_mod[i], &l) == g_mod[i].base && l == g_mod[i].size); }
    dm_exl_fake_rtld();
    assert(dm_exl_rtld_base() == (uintptr_t)g_test_span);
    mem_init();
    dm_exl_inits_begin();
    dm_exl_init_done(&g_mod[2]);
    if (strcmp(argv[3], "idle")) plugin_start(argv[3]);
    dm_exl_init_done(&g_mod[1]);
    printf("near %d far %d plain %d next %d sdk %d\n", call(g_main), call(g_main + 0x40), call(g_main + 0x80), call(g_main + 0x4000), call(g_sdk));
    if (run) {
        uint32_t before = *(const uint32_t *)(g_main + 0x80), *v = map_code(g_main); v[0x20] = MOV_W0(77); unmap_code(v, g_main);
        assert(*(const uint32_t *)(g_main + 0x80) == before);
        vm_address_t a = (vm_address_t)g_main; vm_size_t sz = 0; vm_region_basic_info_data_64_t info; mach_msg_type_number_t c = VM_REGION_BASIC_INFO_COUNT_64; mach_port_t o;
        assert(!vm_region_64(mach_task_self(), &a, &sz, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &c, &o) && info.protection == (VM_PROT_READ | VM_PROT_EXECUTE));
    }
    return 0;
}
