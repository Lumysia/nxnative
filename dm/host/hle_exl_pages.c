// Code plugins where code pages cannot be written (iOS). A plugin's start writes its hooks and trampolines into code; on iOS every executable page is signed when the app is built.
// So the build runs that start on the Mac (DM_EXL_CAPTURE), keeps each 16 KB code page it changed, and signs those pages into the app beside the untouched modules
// (dm/tools/code_plugins.py makes the set, dm/ios/tools/gen_embed.py embeds it). At launch the start runs again, because it also fills the plugin's data and registers with the SDK:
//   - the modules sit at the distances of the capture, in one span; at one of the set's bases when a page holds an absolute address (exlaunch's far hooks and its inline hooks do)
//   - a page a plugin writes becomes a readable copy of the game's own code, so the plugin finds the original instructions and reads back what it wrote
//   - a call into such a page while the start still runs faults (the copy cannot execute); the signed page takes its place if it agrees with every word written so far
//   - after the last plugin's start each page must equal its signed page, or none is used and the game runs its own code
// DM_EXL_SIGNED=<dir> runs the same path on the Mac, with the set's pages read from the folder.
#include "hle.h"
#include "hle_exl_pages.h"
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/ucontext.h>
#include <unistd.h>
#if TARGET_OS_IPHONE
#include <mach-o/getsect.h>
#include "front.h"
#endif

enum { PG_OWN, PG_COPY, PG_SIGNED };
enum { EXL_MAX_PAGES = 65536 };   // 1 GB of code
typedef struct {
    int mod, by_base, at_image; uint64_t off;
    const module_t *m;
    uint8_t *at, *own, *copy;
    const uint8_t *baked;
    _Atomic int state;
} page_t;
typedef struct { char name[16], build[40]; uint64_t off, len; int plugin; } set_mod_t;

static set_mod_t g_smod[EXL_MAX_MODULES];
static int g_nsmod;
static uint64_t g_base[8];
static int g_nbase, g_any_base, g_base_used;
static uint64_t g_len;
static uint8_t *g_span;
static page_t *g_page;
static int g_npage, g_npage_any, g_page_cap;
static const uint8_t *g_pages_image;
static size_t g_pages_image_len;
static int g_open;
static _Atomic int g_starting;
static atomic_flag g_page_lock = ATOMIC_FLAG_INIT;
static char g_bad[200];
static struct { const module_t *m; uint64_t off; } g_refused[256];
static int g_nrefused;

static void page_lock(void) { while (atomic_flag_test_and_set_explicit(&g_page_lock, memory_order_acquire)) {} }
static void page_unlock(void) { atomic_flag_clear_explicit(&g_page_lock, memory_order_release); }

int exl_capturing(void) { const char *e = getenv("DM_EXL_CAPTURE"); return e && *e; }
int exl_signed(void) { return g_open; }
uint8_t *exl_span(size_t *len) { if (g_span && len) *len = (size_t)g_len; return g_span; }
uint8_t *exl_span_slot(const module_t *m, size_t *len) {
    for (int i = 0; g_span && i < g_nsmod; i++) if (!strcmp(g_smod[i].name, m->name)) { *len = (size_t)g_smod[i].len; return g_span + g_smod[i].off; }
    return NULL;
}

static int remap(uint8_t *to, const void *from, uint64_t size) {
    vm_address_t a = (vm_address_t)to; vm_prot_t cur = 0, max = 0;
    kern_return_t kr = vm_remap(mach_task_self(), &a, size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(), (vm_address_t)from, FALSE, &cur, &max, VM_INHERIT_NONE);
    return kr == KERN_SUCCESS && a == (vm_address_t)to;
}
static uint8_t *alias_of(const void *from, uint64_t size) {
    vm_address_t a = 0; vm_prot_t cur = 0, max = 0;
    return vm_remap(mach_task_self(), &a, size, 0, VM_FLAGS_ANYWHERE, mach_task_self(), (vm_address_t)from, FALSE, &cur, &max, VM_INHERIT_NONE) == KERN_SUCCESS ? (uint8_t *)a : NULL;
}

// ---------- The set: <dir>/code_plugins.tsv and its pages (a section of the app on iOS, <dir>/code_plugins.bin on the Mac) ----------
static page_t *page_add(int mod, const module_t *m, uint64_t off) {
    unsigned n = (unsigned)g_npage;
    if (n >= EXL_MAX_PAGES) return NULL;
    if (g_npage >= g_page_cap) {
        int cap = n ? (int)n * 2 : 64;
        page_t *p = realloc(g_page, (size_t)cap * sizeof *p); if (!p) return NULL;
        g_page = p; g_page_cap = cap;
    }
    page_t *p = &g_page[n]; memset(p, 0, sizeof *p);
    g_npage++;
    p->mod = mod; p->m = m; p->off = off;
    return p;
}

static int pages_image_open(const char *dir) {
#if TARGET_OS_IPHONE
    (void)dir;
    const char *t = getenv("DM_EMBED_TAG"); char s[17]; unsigned long n = 0;
    snprintf(s, sizeof s, "__dm%s_exl", t ? t : "");
    g_pages_image = getsectiondata(dm_game_image_header(), "__TEXT", s, &n);
    g_pages_image_len = n;
#else
    char path[1100]; snprintf(path, sizeof path, "%s/code_plugins.bin", dir);
    FILE *f = fopen(path, "rb"); struct stat st;
    if (!f) return 0;
    if (!fstat(fileno(f), &st) && st.st_size > 0) {
        size_t n = ((size_t)st.st_size + EXL_PAGE - 1) & ~(size_t)(EXL_PAGE - 1);
        uint8_t *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p != MAP_FAILED && fread(p, 1, (size_t)st.st_size, f) == (size_t)st.st_size && !mprotect(p, n, PROT_READ | PROT_EXEC)) {
            sys_icache_invalidate(p, n); g_pages_image = p; g_pages_image_len = (size_t)st.st_size;
        }
    }
    fclose(f);
#endif
    return g_pages_image && !((uintptr_t)g_pages_image & (EXL_PAGE - 1));
}

// 1: the set is read; 0: there is none in dir; -1: it cannot be used (why)
int exl_set_open(const char *dir, char *why, size_t why_len) {
    char path[1100], line[512], nm[32], bid[40], kind[16]; snprintf(path, sizeof path, "%s/code_plugins.tsv", dir);
    FILE *f = fopen(path, "r"); if (!f) return 0;
    int version = 0; unsigned long long a, b;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "# CODE_PLUGINS %d", &version) == 1 || line[0] == '#') continue;
        if (!strncmp(line, "base\tany", 8)) { g_any_base = 1; continue; }
        if (sscanf(line, "base\t%llx", &a) == 1) { if (g_nbase < (int)(sizeof g_base / sizeof *g_base)) g_base[g_nbase++] = a; continue; }
        if (sscanf(line, "len\t%llx", &a) == 1) { g_len = a; continue; }
        if (sscanf(line, "module\t%15s\t%llx\t%llx\t%39s\t%15s", nm, &a, &b, bid, kind) == 5) {
            if (g_nsmod == EXL_MAX_MODULES) { version = 0; break; }
            set_mod_t *s = &g_smod[g_nsmod++]; strlcpy(s->name, nm, sizeof s->name); strlcpy(s->build, bid, sizeof s->build); s->off = a; s->len = b; s->plugin = !strcmp(kind, "plugin");
            continue;
        }
        if (sscanf(line, "page\t%15s\t%llx\t%15s", nm, &a, kind) == 3) {
            int k = -1; for (int i = 0; i < g_nsmod; i++) if (!strcmp(g_smod[i].name, nm)) k = i;
            page_t *p = k < 0 || (a & (EXL_PAGE - 1)) ? NULL : page_add(k, NULL, a); if (!p) { version = 0; break; }
            p->by_base = !strcmp(kind, "base"); p->at_image = p->by_base ? g_npage - 1 - g_npage_any : g_npage_any++;
        }
    }
    fclose(f);
    if (version != 1 || !g_len || !g_nsmod || (!g_any_base && !g_nbase)) { snprintf(why, why_len, "%s cannot be read", path); return -1; }
    if (g_npage && (!pages_image_open(dir) || g_pages_image_len < (uint64_t)(g_npage_any + (g_npage - g_npage_any) * (g_any_base ? 1 : g_nbase)) * EXL_PAGE)) {
        snprintf(why, why_len, "the signed code pages are missing"); return -1;
    }
    return 1;
}

int exl_set_plugins(const char **names, int room) {
    int n = 0;
    for (int i = 0; i < g_nsmod && n < room; i++) if (g_smod[i].plugin) names[n++] = g_smod[i].name;
    return n;
}

static int reserve_at(uint64_t at, int fixed) {
    vm_address_t a = (vm_address_t)at;
    if (vm_allocate(mach_task_self(), &a, g_len, fixed ? VM_FLAGS_FIXED : VM_FLAGS_ANYWHERE) != KERN_SUCCESS) return 0;
    if ((a & (EXL_PAGE - 1)) || mprotect((void *)a, g_len, PROT_NONE)) { vm_deallocate(mach_task_self(), a, g_len); return 0; }
    g_span = (uint8_t *)a;
    return 1;
}

// Before anything is mapped: the modules this run loads must be the set's, in its order, and one of its bases must be free
int exl_set_place(const char *const *names, int n, char *why, size_t why_len) {
    int same = n == g_nsmod;
    for (int i = 0; same && i < n; i++) { const char *b = strrchr(names[i], '/'); same = !strcmp(b ? b + 1 : names[i], g_smod[i].name); }
    if (!same) { snprintf(why, why_len, "the modules are not the ones the plugins were built with"); return 0; }
    if (g_any_base) { if (!reserve_at(0, 0)) { snprintf(why, why_len, "no room for the modules in one piece"); return 0; } }
    else {
        for (g_base_used = 0; g_base_used < g_nbase && !reserve_at(g_base[g_base_used], 1); g_base_used++) {}
        if (g_base_used == g_nbase) { snprintf(why, why_len, "none of the %d addresses the plugins were built for is free", g_nbase); return 0; }
    }
    g_open = 1;
    LOG("exl: the modules in one span of %#llx bytes at %p, %d signed code pages%s", (unsigned long long)g_len, (void *)g_span, g_npage, g_any_base ? "" : " built for this address");
    return 1;
}

// ---------- The start at launch ----------
static int page_show(page_t *p, int state) {
    const void *from = state == PG_OWN ? p->own : state == PG_COPY ? p->copy : p->baked;
    if (!remap(p->at, from, EXL_PAGE)) return 0;
    if (state == PG_COPY) { if (vm_protect(mach_task_self(), (vm_address_t)p->at, EXL_PAGE, 0, VM_PROT_READ) != KERN_SUCCESS) return 0; }
    else sys_icache_invalidate(p->at, EXL_PAGE);
    atomic_store(&p->state, state);
    return 1;
}
static page_t *page_at(uint64_t a) {
    for (int i = 0; i < g_npage; i++) if (g_page[i].at && a - (uintptr_t)g_page[i].at < EXL_PAGE) return &g_page[i];
    return NULL;
}
// The first word that differs from the signed page; with so_far, only words the start has written count. -1: none
static int page_differs(const page_t *p, int so_far) {
    const uint32_t *c = (const uint32_t *)p->copy, *o = (const uint32_t *)p->own, *b = (const uint32_t *)p->baked;
    for (int i = 0; i < (int)(EXL_PAGE / 4); i++) {
        uint32_t w = c ? c[i] : o[i];
        if (w != b[i] && !(so_far && w == o[i])) return i;
    }
    return -1;
}
static void bad_word(const page_t *p, int i) {
    if (*g_bad) return;
    snprintf(g_bad, sizeof g_bad, "%s+%#llx is %08x after the start, %08x when it was built", p->m->name, (unsigned long long)(p->off + (uint64_t)i * 4),
             ((const uint32_t *)(p->copy ? p->copy : p->own))[i], ((const uint32_t *)p->baked)[i]);
}

static int exec_fault(void *addr, int is_write, void *uc_) {
    (void)is_write;
    ucontext_t *uc = uc_; uint64_t pc = (uint64_t)__darwin_arm_thread_state64_get_pc(uc->uc_mcontext->__ss);
    if (!g_open || (uint64_t)(uintptr_t)addr != pc) return 0;
    page_t *p = page_at(pc); if (!p) return 0;
    static _Atomic int raced;
    int done = 0;
    page_lock();
    if (atomic_load(&p->state) != PG_COPY) done = atomic_fetch_add(&raced, 1) < 100000;
    else {
        int i = page_differs(p, 1);
        if (i >= 0) bad_word(p, i);
        done = page_show(p, i >= 0 || !memcmp(p->copy, p->own, EXL_PAGE) ? PG_OWN : PG_SIGNED);
    }
    page_unlock();
    return done;
}

void exl_start_begin(void) {
    if (!g_open) return;
    for (int i = 0; i < g_npage; i++) {
        page_t *p = &g_page[i];
        for (int k = 0; k < g_nmod; k++) if (!strcmp(g_mod[k].name, g_smod[p->mod].name)) p->m = &g_mod[k];
        if (!p->m || strcasecmp(p->m->build_id, g_smod[p->mod].build)) { snprintf(g_bad, sizeof g_bad, "%s is not the build the plugins were made for", g_smod[p->mod].name); return; }
        p->baked = g_pages_image + (uint64_t)(p->at_image + (p->by_base ? g_npage_any + g_base_used * (g_npage - g_npage_any) : 0)) * EXL_PAGE;
        p->own = alias_of(p->m->base + p->off, EXL_PAGE);
        if (!p->own) { snprintf(g_bad, sizeof g_bad, "%s+%#llx cannot be mapped a second time", p->m->name, (unsigned long long)p->off); return; }
        p->at = p->m->base + p->off;
    }
    dm_fault_hook_register(exec_fault);
    atomic_store(&g_starting, 1);
}

static page_t *page_of(const module_t *m, uint64_t off) {
    for (int i = 0; i < g_npage; i++) if (g_page[i].m == m && g_page[i].off == (off & ~(EXL_PAGE - 1))) return &g_page[i];
    return NULL;
}

// A word a plugin writes into code; 0 when it cannot be there
int exl_page_write(const module_t *m, uint64_t off, uint32_t word) {
    if (!atomic_load(&g_starting)) {
        if (*(const uint32_t *)(m->base + off) == word) return 1;
        static int late; if (late++ < 8) LOG("[RED] exl: a plugin writes %s+%#llx after its start: iOS allows no new code then, not written", m->name, (unsigned long long)off);
        return 0;
    }
    page_t *p = page_of(m, off);
    if (!p || !p->at) {
        if (*(const uint32_t *)(m->base + off) == word) return 1;
        if (!*g_bad) snprintf(g_bad, sizeof g_bad, "the start writes %s+%#llx, which it did not when it was built", m->name, (unsigned long long)off);
        return 0;
    }
    int ok = 1;
    if (!p->copy) {
        vm_address_t a = 0;
        if (vm_allocate(mach_task_self(), &a, EXL_PAGE, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) return 0;
        memcpy((void *)a, p->own, EXL_PAGE);
        page_lock(); p->copy = (uint8_t *)a; page_unlock();
    }
    page_lock();
    *(volatile uint32_t *)(p->copy + (off & (EXL_PAGE - 1))) = word;
    if (atomic_load(&p->state) != PG_COPY) ok = page_show(p, PG_COPY);
    page_unlock();
    return ok;
}

// What a plugin's view of code shows: its own words so far, also where a call already brought the signed page in
void exl_code_read(void *dst, uint64_t src, uint64_t size) {
    if (!atomic_load(&g_starting)) { memcpy(dst, (const void *)(uintptr_t)src, size); return; }
    for (uint64_t done = 0; done < size;) {
        uint64_t a = src + done, in = a & (EXL_PAGE - 1), n = EXL_PAGE - in; if (n > size - done) n = size - done;
        page_t *p = page_at(a);
        if (p && p->copy) {
            page_lock(); if (atomic_load(&p->state) != PG_COPY) (void)page_show(p, PG_COPY); page_unlock();
            memcpy((uint8_t *)dst + done, p->copy + in, n);
        } else memcpy((uint8_t *)dst + done, (const void *)(uintptr_t)a, n);
        done += n;
    }
}

// After the last plugin's start: every signed page goes in, or none (0, with why)
int exl_start_end(char *why, size_t why_len) {
    if (!g_open) return 1;
    page_lock();
    atomic_store(&g_starting, 0);
    for (int i = 0; i < g_npage && !*g_bad; i++) { int w = page_differs(&g_page[i], 0); if (w >= 0) bad_word(&g_page[i], w); }
    for (int i = 0; i < g_npage && !*g_bad; i++) if (atomic_load(&g_page[i].state) != PG_SIGNED && !page_show(&g_page[i], PG_SIGNED))
        snprintf(g_bad, sizeof g_bad, "the signed page of %s+%#llx cannot be mapped", g_page[i].m->name, (unsigned long long)g_page[i].off);
    int ok = !*g_bad;
    for (int i = 0; i < g_npage && !ok; i++) if (g_page[i].at && atomic_load(&g_page[i].state) != PG_OWN && !page_show(&g_page[i], PG_OWN))
        die("%s+%#llx: the game's own code page cannot be mapped back", g_page[i].m->name, (unsigned long long)g_page[i].off);
    for (int i = 0; i < g_npage; i++) {
        page_t *p = &g_page[i];
        if (p->copy) vm_deallocate(mach_task_self(), (vm_address_t)p->copy, EXL_PAGE);
        if (p->own) vm_deallocate(mach_task_self(), (vm_address_t)p->own, EXL_PAGE);
        p->copy = p->own = NULL;
    }
    page_unlock();
    if (!ok) strlcpy(why, g_bad, why_len);
    return ok;
}

// ---------- The start at build time (Mac) ----------
// The modules' span of a capture: at DM_EXL_BASE or the first free step of 8 GB above it, so two captures get the low address bits they were asked for
uint8_t *exl_capture_reserve(size_t len) {
    const char *e = getenv("DM_EXL_BASE"); uint64_t at = e ? strtoull(e, NULL, 0) : 0;
    for (; at && at < 0x8000000000ull; at += 0x200000000ull) {
        vm_address_t a = (vm_address_t)at;
        if (vm_allocate(mach_task_self(), &a, len, VM_FLAGS_FIXED) == KERN_SUCCESS && !mprotect((void *)a, len, PROT_NONE)) return (uint8_t *)a;
    }
    die("exl capture: no room for the modules at DM_EXL_BASE=%s", e ? e : "");
}
void exl_page_touch(const module_t *m, uint64_t off) {
    if (page_of(m, off)) return;
    off &= ~(EXL_PAGE - 1);
    page_t *p = page_add(0, m, off); uint8_t *own = p ? malloc(EXL_PAGE) : NULL;
    if (!own) die("exl capture: out of memory");
    memcpy(own, m->base + off, EXL_PAGE); p->own = own;
}
void exl_page_refused(const module_t *m, uint64_t off) {
    if (g_nrefused < (int)(sizeof g_refused / sizeof *g_refused)) { g_refused[g_nrefused].m = m; g_refused[g_nrefused++].off = off; }
}
void exl_capture_write(int (*is_plugin)(const module_t *)) {
    const char *dir = getenv("DM_EXL_CAPTURE"); char path[1100]; size_t pg = 0; uint8_t *span = dm_mod_rtld_slot(&pg);
    if (!span || pg != EXL_PAGE) die("exl capture: the modules are not in one span");
    uint64_t end = 0;
    snprintf(path, sizeof path, "%s/capture.bin", dir); FILE *b = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/capture.tsv", dir); FILE *t = fopen(path, "w");
    if (!b || !t) die("exl capture: cannot write %s", path);
    fprintf(t, "# CODE_PLUGINS 1\nbase\t%llx\n", (unsigned long long)(uintptr_t)span);
    for (int i = 0; i < g_nmod; i++) {
        const module_t *m = &g_mod[i]; if (m->nro) continue;
        if (!m->span_slot) die("exl capture: %s is outside the span", m->name);
        uint64_t off = (uint64_t)(m->span_slot - span);
        if (off + m->span_len + pg > end) end = off + m->span_len + pg;
        fprintf(t, "module\t%s\t%llx\t%llx\t%s\t%s\n", m->name, (unsigned long long)off, (unsigned long long)m->span_len, m->build_id, is_plugin(m) ? "plugin" : "game");
    }
    fprintf(t, "len\t%llx\n", (unsigned long long)end);
    int n = 0;
    for (int i = 0; i < g_npage; i++) {
        const page_t *p = &g_page[i];
        if (!memcmp(p->m->base + p->off, p->own, EXL_PAGE)) continue;
        fprintf(t, "page\t%s\t%llx\n", p->m->name, (unsigned long long)p->off); n++;
        if (fwrite(p->m->base + p->off, 1, EXL_PAGE, b) != EXL_PAGE) die("exl capture: cannot write the pages");
    }
    for (int i = 0; i < g_nrefused; i++) fprintf(t, "refused\t%s\t%llx\n", g_refused[i].m->name, (unsigned long long)g_refused[i].off);
    fprintf(t, "end\n");
    if (fclose(b) || fclose(t)) die("exl capture: cannot write %s", path);
    LOG("exl capture: %d code pages of %d modules, %d refused words: %s", n, g_nmod, g_nrefused, path);
}
