// End-to-end verification of entry.S _dm_gate fast path (cntpct/cntvct), conditional fpcr/fpsr restore, and hle_os.c clock math.
#include "dm.h"
#include "hle.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct dm_flags g_flag;
pthread_key_t g_key18, g_keytls, g_keytlr, g_keygate;
__thread _Atomic int dm_host_work;
static int g_ounce;

void *hlecount_wrap(const char *kind, const char *name, void *fn) { (void)kind; (void)name; return fn; }
int dm_sdk_ounce(void) { return g_ounce; }
void crash_watch_frame(void) {}
void dm_thread_native_wait(int waiting) { (void)waiting; }
void *guest_sym(const char *name) { (void)name; return NULL; }
void *module_sym(module_t *m, const char *name) { (void)m; (void)name; return NULL; }
int dm_sdk_modules(module_t **out, int cap) { (void)out; (void)cap; return 0; }
void dm_thread_returned(void) { abort(); }

static unsigned g_svc_enters, g_svc_leaves;
static int g_svc_clobber_fp;
void thr_svc_enter(uint64_t *regs, uint64_t orig) { (void)regs; (void)orig; g_svc_enters++; }
void thr_svc_leave(void) { g_svc_leaves++; }
void dm_spin_wait(uint64_t ret, uint64_t orig) { (void)ret; (void)orig; }

uint64_t svc_dispatch(int num, uint64_t *regs, uint64_t orig) {
    (void)orig;
    if (g_svc_clobber_fp) {
        // Flip rounding mode to RZ (+3 << 22) and raise a sticky fpsr bit (IDC/IXC) so entry.S must restore both.
        uint64_t fpc, fps;
        __asm__ volatile("mrs %0, fpcr\nmrs %1, fpsr" : "=r"(fpc), "=r"(fps));
        fpc ^= (3ull << 22);
        fps |= 0x10ull;
        __asm__ volatile("msr fpcr, %0\nmsr fpsr, %1" :: "r"(fpc), "r"(fps));
    }
    regs[0] = (uint64_t)num + 0x10000ull;
    return regs[0];
}

// Harness state captured around a real _dm_gate_stubs invocation.
typedef struct {
    uint64_t x[32];       // +0..+255 (256 bytes, 16-byte aligned for q0..q31)
    uint64_t q[64];       // +256..+767 (q0..q31, 32 * 16 bytes)
    uint64_t nzcv, fpsr, fpcr; // +768, +776, +784
    uint64_t redzone[32]; // +792..+1047 (256 bytes below sp, must remain untouched)
} snap_t;

// Runs a gate call site `site(stub, in, out)` that loads all guest registers from `in`,
// writes sentinel bytes below sp, calls stub via site_gate's stp/blr/ldp protocol, and captures `out`.
typedef void (*site_fn)(const void *stub, const snap_t *in, snap_t *out);

#define DEF_SITE(TAG) \
    extern void site_##TAG(const void *stub, const snap_t *in, snap_t *out); \
    extern uint64_t ret_##TAG(void); \
    __asm__( \
        ".globl _site_" #TAG "\n" \
        ".p2align 2\n" \
        "_site_" #TAG ":\n" \
        "  stp x29, x30, [sp, #-16]!\n" \
        "  stp x19, x20, [sp, #-16]!\n" \
        "  stp x21, x22, [sp, #-16]!\n" \
        "  stp x23, x24, [sp, #-16]!\n" \
        "  stp x25, x26, [sp, #-16]!\n" \
        "  stp x27, x28, [sp, #-16]!\n" \
        "  stp d8, d9, [sp, #-16]!\n" \
        "  stp d10, d11, [sp, #-16]!\n" \
        "  stp d12, d13, [sp, #-16]!\n" \
        "  stp d14, d15, [sp, #-16]!\n" \
        "  stp x1, x2, [sp, #-16]!\n" \
        "  mov x9, x0\n" \
        "  mov x10, x1\n" \
        "  add x11, x10, #792\n" \
        "  sub x12, sp, #272\n" \
        "  mov x13, #32\n" \
        "1: ldr x14, [x11], #8\n" \
        "  str x14, [x12], #8\n" \
        "  subs x13, x13, #1\n" \
        "  b.ne 1b\n" \
        "  stp x29, x30, [sp, #-16]!\n" \
        "  mov x30, x9\n" \
        "  ldr x11, [x10, #784]\n" \
        "  msr fpcr, x11\n" \
        "  ldr x11, [x10, #776]\n" \
        "  msr fpsr, x11\n" \
        "  ldr x11, [x10, #768]\n" \
        "  msr nzcv, x11\n" \
        "  ldp q0, q1, [x10, #256]\n" \
        "  ldp q2, q3, [x10, #288]\n" \
        "  ldp q4, q5, [x10, #320]\n" \
        "  ldp q6, q7, [x10, #352]\n" \
        "  ldp q8, q9, [x10, #384]\n" \
        "  ldp q10, q11, [x10, #416]\n" \
        "  ldp q12, q13, [x10, #448]\n" \
        "  ldp q14, q15, [x10, #480]\n" \
        "  ldp q16, q17, [x10, #512]\n" \
        "  ldp q18, q19, [x10, #544]\n" \
        "  ldp q20, q21, [x10, #576]\n" \
        "  ldp q22, q23, [x10, #608]\n" \
        "  ldp q24, q25, [x10, #640]\n" \
        "  ldp q26, q27, [x10, #672]\n" \
        "  ldp q28, q29, [x10, #704]\n" \
        "  ldp q30, q31, [x10, #736]\n" \
        "  ldp x0, x1, [x10, #0]\n" \
        "  ldp x2, x3, [x10, #16]\n" \
        "  ldp x4, x5, [x10, #32]\n" \
        "  ldp x6, x7, [x10, #48]\n" \
        "  ldp x8, x9, [x10, #64]\n" \
        "  ldp x12, x13, [x10, #96]\n" \
        "  ldp x14, x15, [x10, #112]\n" \
        "  ldp x16, x17, [x10, #128]\n" \
        "  ldr x19, [x10, #152]\n" \
        "  ldp x20, x21, [x10, #160]\n" \
        "  ldp x22, x23, [x10, #176]\n" \
        "  ldp x24, x25, [x10, #192]\n" \
        "  ldp x26, x27, [x10, #208]\n" \
        "  ldr x28, [x10, #224]\n" \
        "  ldp x10, x11, [x10, #80]\n" \
        "  blr x30\n" \
        "_ret_sym_" #TAG ":\n" \
        "  ldp x29, x30, [sp], #16\n" \
        "  str x29, [sp, #-16]!\n" \
        "  ldr x30, [sp, #24]\n" \
        "  stp x0, x1, [x30, #0]\n" \
        "  stp x2, x3, [x30, #16]\n" \
        "  stp x4, x5, [x30, #32]\n" \
        "  stp x6, x7, [x30, #48]\n" \
        "  stp x8, x9, [x30, #64]\n" \
        "  stp x10, x11, [x30, #80]\n" \
        "  stp x12, x13, [x30, #96]\n" \
        "  stp x14, x15, [x30, #112]\n" \
        "  stp x16, x17, [x30, #128]\n" \
        "  ldr x0, [sp], #16\n" \
        "  str x19, [x30, #152]\n" \
        "  stp x20, x21, [x30, #160]\n" \
        "  stp x22, x23, [x30, #176]\n" \
        "  stp x24, x25, [x30, #192]\n" \
        "  stp x26, x27, [x30, #208]\n" \
        "  str x28, [x30, #224]\n" \
        "  stp q0, q1, [x30, #256]\n" \
        "  stp q2, q3, [x30, #288]\n" \
        "  stp q4, q5, [x30, #320]\n" \
        "  stp q6, q7, [x30, #352]\n" \
        "  stp q8, q9, [x30, #384]\n" \
        "  stp q10, q11, [x30, #416]\n" \
        "  stp q12, q13, [x30, #448]\n" \
        "  stp q14, q15, [x30, #480]\n" \
        "  stp q16, q17, [x30, #512]\n" \
        "  stp q18, q19, [x30, #544]\n" \
        "  stp q20, q21, [x30, #576]\n" \
        "  stp q22, q23, [x30, #608]\n" \
        "  stp q24, q25, [x30, #640]\n" \
        "  stp q26, q27, [x30, #672]\n" \
        "  stp q28, q29, [x30, #704]\n" \
        "  stp q30, q31, [x30, #736]\n" \
        "  mrs x1, nzcv\n" \
        "  str x1, [x30, #768]\n" \
        "  mrs x1, fpsr\n" \
        "  str x1, [x30, #776]\n" \
        "  mrs x1, fpcr\n" \
        "  str x1, [x30, #784]\n" \
        "  add x11, x30, #792\n" \
        "  sub x12, sp, #272\n" \
        "  mov x13, #32\n" \
        "2: ldr x14, [x12], #8\n" \
        "  str x14, [x11], #8\n" \
        "  subs x13, x13, #1\n" \
        "  b.ne 2b\n" \
        "  add sp, sp, #16\n" \
        "  ldp d14, d15, [sp], #16\n" \
        "  ldp d12, d13, [sp], #16\n" \
        "  ldp d10, d11, [sp], #16\n" \
        "  ldp d8, d9, [sp], #16\n" \
        "  ldp x27, x28, [sp], #16\n" \
        "  ldp x25, x26, [sp], #16\n" \
        "  ldp x23, x24, [sp], #16\n" \
        "  ldp x21, x22, [sp], #16\n" \
        "  ldp x19, x20, [sp], #16\n" \
        "  ldp x29, x30, [sp], #16\n" \
        "  ret\n" \
        ".globl _ret_" #TAG "\n" \
        "_ret_" #TAG ":\n" \
        "  adrp x0, _ret_sym_" #TAG "@PAGE\n" \
        "  add x0, x0, _ret_sym_" #TAG "@PAGEOFF\n" \
        "  ret\n" \
    );

DEF_SITE(r0)  DEF_SITE(r1)  DEF_SITE(r2)  DEF_SITE(r3)  DEF_SITE(r4)  DEF_SITE(r5)
DEF_SITE(r6)  DEF_SITE(r7)  DEF_SITE(r8)  DEF_SITE(r9)  DEF_SITE(r10) DEF_SITE(r11)
DEF_SITE(r12) DEF_SITE(r13) DEF_SITE(r14) DEF_SITE(r15) DEF_SITE(r16) DEF_SITE(r17)
DEF_SITE(r18) DEF_SITE(r19) DEF_SITE(r20) DEF_SITE(r21) DEF_SITE(r22) DEF_SITE(r23)
DEF_SITE(r24) DEF_SITE(r25) DEF_SITE(r26) DEF_SITE(r27) DEF_SITE(r28)
DEF_SITE(svc)

static const site_fn g_sites[29] = {
    site_r0,  site_r1,  site_r2,  site_r3,  site_r4,  site_r5,  site_r6,  site_r7,
    site_r8,  site_r9,  site_r10, site_r11, site_r12, site_r13, site_r14, site_r15,
    site_r16, site_r17, site_r18, site_r19, site_r20, site_r21, site_r22, site_r23,
    site_r24, site_r25, site_r26, site_r27, site_r28
};
static uint64_t (*const g_rets[29])(void) = {
    ret_r0,  ret_r1,  ret_r2,  ret_r3,  ret_r4,  ret_r5,  ret_r6,  ret_r7,
    ret_r8,  ret_r9,  ret_r10, ret_r11, ret_r12, ret_r13, ret_r14, ret_r15,
    ret_r16, ret_r17, ret_r18, ret_r19, ret_r20, ret_r21, ret_r22, ret_r23,
    ret_r24, ret_r25, ret_r26, ret_r27, ret_r28
};

static void fill_snap(snap_t *s, uint64_t seed) {
    for (int i = 0; i < 29; i++) s->x[i] = 0xA500000000000000ull ^ (seed << 8) ^ (uint64_t)i;
    for (int i = 0; i < 64; i++) s->q[i] = 0x5A00000000000000ull ^ (seed << 12) ^ (uint64_t)(i * 0x01010101ull);
    s->nzcv = ((seed & 0xFull) << 28);
    __asm__ volatile("mrs %0, fpcr\nmrs %1, fpsr" : "=r"(s->fpcr), "=r"(s->fpsr));
    s->fpsr = (s->fpsr & ~0x1Full) | (seed & 0x1Full);
    for (int i = 0; i < 32; i++) s->redzone[i] = 0xDEADBEEF00000000ull | (seed << 16) | (uint64_t)i;
}

static void check_preserved(const snap_t *in, const snap_t *out, int modified_reg, const char *label) {
    for (int i = 0; i < 29; i++) {
        if (i == 18 || i == modified_reg) continue;
        if (out->x[i] != in->x[i]) {
            fprintf(stderr, "FAIL %s: x%d changed %#llx -> %#llx\n", label, i, (unsigned long long)in->x[i], (unsigned long long)out->x[i]);
            abort();
        }
    }
    for (int i = 0; i < 64; i++) {
        if (out->q[i] != in->q[i]) {
            fprintf(stderr, "FAIL %s: q%d[%d] changed %#llx -> %#llx\n", label, i / 2, i & 1, (unsigned long long)in->q[i], (unsigned long long)out->q[i]);
            abort();
        }
    }
    if (out->nzcv != in->nzcv) { fprintf(stderr, "FAIL %s: nzcv %#llx -> %#llx\n", label, (unsigned long long)in->nzcv, (unsigned long long)out->nzcv); abort(); }
    if (out->fpcr != in->fpcr) { fprintf(stderr, "FAIL %s: fpcr %#llx -> %#llx\n", label, (unsigned long long)in->fpcr, (unsigned long long)out->fpcr); abort(); }
    if (out->fpsr != in->fpsr) { fprintf(stderr, "FAIL %s: fpsr %#llx -> %#llx\n", label, (unsigned long long)in->fpsr, (unsigned long long)out->fpsr); abort(); }
    for (int i = 0; i < 32; i++) {
        if (out->redzone[i] != in->redzone[i]) {
            fprintf(stderr, "FAIL %s: redzone[%d] clobbered %#llx -> %#llx\n", label, i, (unsigned long long)in->redzone[i], (unsigned long long)out->redzone[i]);
            abort();
        }
    }
}

extern void guest_gate_stack(int own_stack);
extern void gate_register(uint64_t ret_abs, const char *kind, int arg, uint64_t orig);

int main(void) {
    _Static_assert(__builtin_offsetof(snap_t, q) == 256, "snap_t.q offset");
    _Static_assert(__builtin_offsetof(snap_t, nzcv) == 768, "snap_t.nzcv offset");
    _Static_assert(__builtin_offsetof(snap_t, fpsr) == 776, "snap_t.fpsr offset");
    _Static_assert(__builtin_offsetof(snap_t, fpcr) == 784, "snap_t.fpcr offset");
    _Static_assert(__builtin_offsetof(snap_t, redzone) == 792, "snap_t.redzone offset");

    assert(pthread_key_create(&g_key18, NULL) == 0);
    assert(pthread_key_create(&g_keytls, NULL) == 0);
    assert(pthread_key_create(&g_keytlr, NULL) == 0);
    assert(pthread_key_create(&g_keygate, NULL) == 0);
    guest_gate_stack(0);
    dm_clock_reads = 0;
    const void *stub = pthread_getspecific(g_keygate);
    assert(stub != NULL);

    for (int r = 0; r < 29; r++) gate_register(g_rets[r](), (r & 1) ? "cntvct" : "cntpct", r, g_rets[r]() - 4);
    gate_register(ret_svc(), "svc", 0x1A, ret_svc() - 4);

    // 1. First call activates fast mode; verify all 29 registers (0..28, including x18 fallback) in Switch 1 (19.2 MHz) mode.
    (void)guest_ticks();
    assert(dm_clock_fast.mode == 1 || dm_clock_fast.mode == 3);
    for (int r = 0; r < 29; r++) {
        snap_t in, out;
        fill_snap(&in, (uint64_t)r + 1);
        memset(&out, 0, sizeof out);
        uint64_t reads_before = dm_clock_reads;
        uint64_t t_lo = guest_ticks();
        g_sites[r](stub, &in, &out);
        uint64_t t_hi = guest_ticks();
        assert(dm_clock_reads == reads_before + 1);
        uint64_t got = (r == 18) ? (uint64_t)(uintptr_t)pthread_getspecific(g_key18) : out.x[r];
        assert(got >= t_lo && got <= t_hi + 200000);
        check_preserved(&in, &out, r, r == 18 ? "cntpct-x18" : "cntpct-fast-nx");
    }

    // 2. Clock freeze / unfreeze: fast mode drops to 0 while frozen, resumes with lag_ns after unfreeze, no jump across sleep.
    guest_clock_freeze_for(0, 1);
    assert(dm_clock_fast.mode == 0);
    snap_t in, out1, out2;
    fill_snap(&in, 99);
    g_sites[20](stub, &in, &out1);
    usleep(5000);
    g_sites[20](stub, &in, &out2);
    assert(out1.x[20] == out2.x[20]);
    check_preserved(&in, &out2, 20, "cntpct-frozen");
    guest_clock_freeze_for(0, 0);
    assert(dm_clock_fast.mode != 0 && dm_clock_fast.lag_ns > 0);
    uint64_t t_after_lo = guest_ticks();
    g_sites[21](stub, &in, &out2);
    uint64_t t_after_hi = guest_ticks();
    assert(out2.x[21] >= out1.x[20] && out2.x[21] >= t_after_lo && out2.x[21] <= t_after_hi + 200000);
    // Elapsed guest ticks across the 5 ms frozen sleep must be much less than 5 ms (96,000 ticks).
    assert(out2.x[21] - out1.x[20] < 40000);
    check_preserved(&in, &out2, 21, "cntpct-post-unfreeze");

    // 3. Switch 2 (Ounce 31.25 MHz) mode check.
    g_ounce = 1;
    guest_clock_freeze_for(0, 1);
    guest_clock_freeze_for(0, 0);
    assert(dm_clock_fast.mode == 2 || dm_clock_fast.mode == 4);
    for (int r = 0; r < 29; r += 7) {
        fill_snap(&in, (uint64_t)r + 200);
        uint64_t lo = guest_ticks();
        g_sites[r](stub, &in, &out1);
        uint64_t hi = guest_ticks();
        uint64_t got = (r == 18) ? (uint64_t)(uintptr_t)pthread_getspecific(g_key18) : out1.x[r];
        assert(got >= lo && got <= hi + 400000);
        check_preserved(&in, &out1, r, "cntpct-fast-ounce");
    }

    // 4. Full SVC gate: both unchanged fpcr/fpsr (skip msr fast path) and clobbered fpcr/fpsr (must restore exact guest values).
    for (int clob = 0; clob <= 1; clob++) {
        g_svc_clobber_fp = clob;
        fill_snap(&in, (uint64_t)(300 + clob));
        unsigned eb = g_svc_enters;
        site_svc(stub, &in, &out1);
        assert(g_svc_enters == eb + 1 && g_svc_leaves == g_svc_enters);
        assert(out1.x[0] == 0x1001Aull);
        check_preserved(&in, &out1, 0, clob ? "svc-fp-clobber" : "svc-fp-clean");
    }

    printf("t_gate_fast: all checks passed (29 regs x NX/Ounce, freeze/unfreeze lag, redzone, Q0..Q31, FPCR/FPSR)\n");
    return 0;
}
