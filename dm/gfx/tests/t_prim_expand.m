// Bit-exactness and performance tests for NEON nvn_widen_u8_u16 / nvn_expand_primitive and GPU wide_u8 / ixc_arrays / ixc_expand kernels.
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include "../nvn/nvn_primitive.h"
#include "../nvn/host_msl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int checks, failed;
#define CHECK(label, c) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL: %s (line %d)\n", label, __LINE__); } } while (0)

static uint32_t ref_expand_primitive(uint32_t *out, const uint8_t *src, uint32_t count,
                                     unsigned bytes, unsigned primitive, int restart, uint32_t restart_index) {
    uint32_t used = 0, have = 0, first = 0, previous = 0, quad[4];
    for (uint32_t i = 0; i < count; i++) {
        uint32_t index = 0;
        if (bytes == 1) index = src[i];
        else if (bytes == 2) { uint16_t value; memcpy(&value, src + (size_t)i * 2, 2); index = value; }
        else memcpy(&index, src + (size_t)i * 4, 4);
        if (restart && index == restart_index) { have = 0; continue; }
        if (primitive == 6) {
            if (!have) first = index;
            else if (have >= 2) { out[used++] = first; out[used++] = previous; out[used++] = index; }
            previous = index;
            if (have < 2) have++;
        } else if (primitive == 4) {
            quad[have++] = index;
            if (have == 3) { out[used++] = quad[0]; out[used++] = quad[1]; out[used++] = quad[2]; have = 0; }
        } else {
            quad[have++] = index;
            if (have == 4) {
                out[used++] = quad[0]; out[used++] = quad[1]; out[used++] = quad[2];
                out[used++] = quad[0]; out[used++] = quad[2]; out[used++] = quad[3];
                have = 0;
            }
        }
    }
    return used;
}

static uint32_t xorshift(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }

static void test_cpu(void) {
    // 1. nvn_widen_u8_u16 across lengths 0..131 and source alignments 0..15.
    uint8_t src_buf[256];
    uint16_t dst_got[256], dst_ref[256];
    for (int i = 0; i < 256; i++) src_buf[i] = (uint8_t)((i * 73 + 19) & 0xff);
    int w_ok = 1;
    for (int align = 0; align < 16 && w_ok; align++) {
        for (uint32_t n = 0; n <= 131; n++) {
            memset(dst_got, 0xaa, sizeof dst_got);
            nvn_widen_u8_u16(dst_got, src_buf + align, n);
            for (uint32_t i = 0; i < n; i++) dst_ref[i] = src_buf[align + i];
            if (n && memcmp(dst_got, dst_ref, n * 2)) { w_ok = 0; break; }
            if (dst_got[n] != 0xaaaa) { w_ok = 0; break; }
        }
    }
    CHECK("nvn_widen_u8_u16 bit-exact across lengths 0..131 and all alignments", w_ok);

    // 2. nvn_expand_primitive across all (bytes, prim, restart, pattern, length).
    const unsigned b_list[3] = {1, 2, 4};
    const unsigned p_list[3] = {4, 6, 7};
    uint32_t rng = 0x12345678u;
    const uint32_t max_n = 2048;
    uint8_t *ib = malloc(max_n * 4);
    uint32_t *got = malloc(max_n * 12);
    uint32_t *ref = malloc(max_n * 12);
    int all_ok = 1;
    for (int bi = 0; bi < 3 && all_ok; bi++) {
        unsigned bytes = b_list[bi];
        uint32_t ridx_cases[3] = {bytes == 1 ? 0xffu : bytes == 2 ? 0xffffu : 0xffffffffu, 7u, 0xffffffffu};
        for (int pi = 0; pi < 3 && all_ok; pi++) {
            unsigned prim = p_list[pi];
            for (int rcase = 0; rcase < 4 && all_ok; rcase++) {
                int restart = rcase > 0;
                uint32_t ridx = rcase > 0 ? ridx_cases[rcase - 1] : 0;
                uint32_t lengths[] = {0, 1, 2, 3, 4, 5, 7, 8, 11, 12, 13, 15, 16, 17, 23, 24, 25, 31, 32, 47, 48, 49, 64, 129, 1024};
                for (size_t li = 0; li < sizeof(lengths) / sizeof(lengths[0]) && all_ok; li++) {
                    uint32_t n = lengths[li];
                    for (uint32_t i = 0; i < n; i++) {
                        uint32_t v = xorshift(&rng);
                        if (restart && rcase <= 2 && (v % (rcase == 1 ? 37u : 5u) == 0)) v = ridx;
                        else if (bytes == 1) v &= 0xfe;
                        else if (bytes == 2) v &= 0xfffe;
                        if (bytes == 1) ib[i] = (uint8_t)v;
                        else if (bytes == 2) { uint16_t u = (uint16_t)v; memcpy(ib + (size_t)i * 2, &u, 2); }
                        else memcpy(ib + (size_t)i * 4, &v, 4);
                    }
                    uint32_t gn = nvn_expand_primitive(got, ib, n, bytes, prim, restart, ridx);
                    uint32_t rn = ref_expand_primitive(ref, ib, n, bytes, prim, restart, ridx);
                    if (gn != rn || (gn && memcmp(got, ref, (size_t)gn * 4))) {
                        fprintf(stderr, "mismatch bytes=%u prim=%u restart=%d ridx=%#x n=%u gn=%u rn=%u\n", bytes, prim, restart, ridx, n, gn, rn);
                        all_ok = 0;
                    }
                }
            }
        }
    }
    CHECK("nvn_expand_primitive bit-exact across all (bytes, prim, restart, length) combinations", all_ok);
    free(ib); free(got); free(ref);
}

static void test_gpu(id<MTLDevice> dev, id<MTLCommandQueue> q) {
    NSError *err = nil;
    id<MTLLibrary> wlib = host_msl_lib(dev, nil, "wide", &err);
    id<MTLLibrary> ilib = host_msl_lib(dev, nil, "ixc", &err);
    CHECK("wide and ixc host libraries load", wlib != nil && ilib != nil);
    if (!wlib || !ilib) return;

    id<MTLComputePipelineState> p_wide = [dev newComputePipelineStateWithFunction:[wlib newFunctionWithName:@"wide_u8"] error:&err];
    id<MTLComputePipelineState> p_arr  = [dev newComputePipelineStateWithFunction:[ilib newFunctionWithName:@"ixc_arrays"] error:&err];
    id<MTLComputePipelineState> p_exp  = [dev newComputePipelineStateWithFunction:[ilib newFunctionWithName:@"ixc_expand"] error:&err];
    CHECK("compute pipelines compile", p_wide && p_arr && p_exp);
    if (!p_wide || !p_arr || !p_exp) return;

    // 1. wide_u8 across shifts and counts.
    typedef struct { uint64_t src, dst; uint32_t n, shift; } wjob;
    id<MTLBuffer> wsrc = [dev newBufferWithLength:70000 options:MTLResourceStorageModeShared];
    id<MTLBuffer> wdst = [dev newBufferWithLength:70000 * 2 options:MTLResourceStorageModeShared];
    id<MTLBuffer> wjb  = [dev newBufferWithLength:sizeof(wjob) options:MTLResourceStorageModeShared];
    uint8_t *sp = wsrc.contents;
    for (int i = 0; i < 70000; i++) sp[i] = (uint8_t)((i * 131 + 7) & 0xff);
    uint32_t wcounts[] = {1, 3, 4, 5, 17, 4099, 65536};
    uint32_t wshifts[] = {0, 1, 3, 7, 15};
    int wide_ok = 1;
    for (size_t ci = 0; ci < sizeof(wcounts) / sizeof(wcounts[0]) && wide_ok; ci++) {
        uint32_t n = wcounts[ci], sh = wshifts[ci % 5];
        memset(wdst.contents, 0xee, (size_t)(n + 8) * 2);
        *(wjob *)wjb.contents = (wjob){wsrc.gpuAddress, wdst.gpuAddress, n, sh};
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
        [ce setComputePipelineState:p_wide];
        [ce useResource:wsrc usage:MTLResourceUsageRead];
        [ce useResource:wdst usage:MTLResourceUsageWrite];
        [ce setBuffer:wjb offset:0 atIndex:0];
        NSUInteger work = ((NSUInteger)n + 3u) / 4u;
        [ce dispatchThreadgroups:MTLSizeMake((work + 255u) / 256u, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
        [ce endEncoding]; [cb commit]; [cb waitUntilCompleted];
        const uint16_t *dp = wdst.contents;
        for (uint32_t i = 0; i < n; i++) if (dp[i] != sp[sh + i]) { wide_ok = 0; break; }
        if (dp[n] != 0xeeee) wide_ok = 0;
    }
    CHECK("GPU wide_u8 bit-exact across shifts and sizes", wide_ok);

    // 2. ixc_arrays across 128 mixed quad/fan jobs.
    typedef struct { uint64_t rec, args; uint32_t prim, cap; } ajob;
    const uint32_t NA = 128;
    id<MTLBuffer> arec = [dev newBufferWithLength:NA * 16 options:MTLResourceStorageModeShared];
    id<MTLBuffer> aout = [dev newBufferWithLength:NA * 32 options:MTLResourceStorageModeShared];
    id<MTLBuffer> ajb  = [dev newBufferWithLength:NA * sizeof(ajob) options:MTLResourceStorageModeShared];
    uint32_t *rp = arec.contents; ajob *ap = ajb.contents;
    for (uint32_t i = 0; i < NA; i++) {
        rp[i * 4 + 0] = i * 5;
        rp[i * 4 + 1] = i + 1;
        rp[i * 4 + 2] = i * 3;
        rp[i * 4 + 3] = i * 7;
        ap[i] = (ajob){arec.gpuAddress + i * 16, aout.gpuAddress + i * 32, (i & 1) ? 7u : 6u, 500u};
    }
    {
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
        [ce setComputePipelineState:p_arr];
        [ce useResource:arec usage:MTLResourceUsageRead];
        [ce useResource:aout usage:MTLResourceUsageWrite];
        [ce setBuffer:ajb offset:0 atIndex:0];
        [ce dispatchThreadgroups:MTLSizeMake(NA, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [ce endEncoding]; [cb commit]; [cb waitUntilCompleted];
    }
    int arr_ok = 1;
    const uint32_t *ao = aout.contents;
    for (uint32_t i = 0; i < NA; i++) {
        uint32_t n = rp[i * 4 + 0], c = (i & 1) ? (n / 4) * 6 : (n >= 3 ? (n - 2) * 3 : 0);
        if (c > 500u) c = 500u;
        const uint32_t *d = ao + i * 8;
        if (d[0] != c || d[1] != i + 1 || d[2] != 0 || d[3] != i * 3 || d[4] != i * 7) { arr_ok = 0; break; }
    }
    CHECK("GPU ixc_arrays bit-exact across 128 quad/fan indirect jobs", arr_ok);

    // 3. ixc_expand across prim={7,6,4}, isz={1,2,4}, first>0, cap clamping, and ilen clamping.
    typedef struct { uint64_t rec, ib, out, args; uint32_t prim, isz, ilen, cap; } ejob;
    const uint32_t ECAP = 49152;
    id<MTLBuffer> erec = [dev newBufferWithLength:32 options:MTLResourceStorageModeShared];
    id<MTLBuffer> eib  = [dev newBufferWithLength:65536 * 4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> eout = [dev newBufferWithLength:ECAP * 4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> earg = [dev newBufferWithLength:32 options:MTLResourceStorageModeShared];
    id<MTLBuffer> ejb  = [dev newBufferWithLength:sizeof(ejob) options:MTLResourceStorageModeShared];
    uint8_t *ibp = eib.contents;
    for (int i = 0; i < 65536 * 4; i++) ibp[i] = (uint8_t)((i * 53 + 11) & 0xff);
    int exp_ok = 1;
    struct { uint32_t prim, isz, count, first, ilen, cap; } cases[] = {
        {7, 2, 0,    0,  65536 * 2, ECAP},
        {7, 1, 1003, 7,  1024,      ECAP},
        {7, 2, 4096, 13, 8192,      ECAP},
        {7, 4, 8000, 5,  40000,     10000},
        {6, 2, 2001, 9,  4096,      ECAP},
        {6, 1, 513,  3,  500,       1001},
        {4, 1, 4099, 11, 4100,      ECAP},
        {4, 1, 16384, 0, 16384,     16384},
    };
    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]) && exp_ok; ci++) {
        uint32_t prim = cases[ci].prim, isz = cases[ci].isz, cnt = cases[ci].count, first = cases[ci].first, ilen = cases[ci].ilen, cap = cases[ci].cap;
        uint32_t *er = erec.contents;
        er[0] = cnt; er[1] = 3; er[2] = first; er[3] = 42; er[4] = 9;
        memset(eout.contents, 0xcd, (size_t)cap * 4);
        *(ejob *)ejb.contents = (ejob){erec.gpuAddress, eib.gpuAddress, eout.gpuAddress, earg.gpuAddress, prim, isz, ilen, cap};
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
        [ce setComputePipelineState:p_exp];
        [ce useResource:erec usage:MTLResourceUsageRead];
        [ce useResource:eib usage:MTLResourceUsageRead];
        [ce useResource:eout usage:MTLResourceUsageWrite];
        [ce useResource:earg usage:MTLResourceUsageWrite];
        [ce setBuffer:ejb offset:0 atIndex:0];
        NSUInteger work = (prim == 7 || prim == 6) ? ((NSUInteger)cap + 11u) / 12u : ((NSUInteger)cap + 3u) / 4u;
        [ce dispatchThreadgroups:MTLSizeMake((work + 255u) / 256u, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
        [ce endEncoding]; [cb commit]; [cb waitUntilCompleted];
        uint32_t m = prim == 7 ? (cnt / 4) * 6 : prim == 6 ? (cnt >= 3 ? (cnt - 2) * 3 : 0) : cnt;
        if (m > cap) m = cap;
        const uint32_t *ea = earg.contents, *eo = eout.contents;
        if (ea[0] != m || ea[1] != 3 || ea[2] != 0 || ea[3] != 42 || ea[4] != 9) { exp_ok = 0; break; }
        for (uint32_t i = 0; i < m; i++) {
            uint32_t t = i / 3, c = i % 3, p = prim == 7 ? t / 2 * 4 + (c ? c + (t & 1) : 0) : prim == 6 ? (c ? t + c : 0) : i, x = first + p;
            uint32_t ref_v = 0;
            if ((uint64_t)x * isz + isz <= ilen) {
                if (isz == 1) ref_v = ibp[x];
                else if (isz == 2) { uint16_t u; memcpy(&u, ibp + (size_t)x * 2, 2); ref_v = u; }
                else memcpy(&ref_v, ibp + (size_t)x * 4, 4);
            }
            if (eo[i] != ref_v) { fprintf(stderr, "ixc_expand mismatch case %zu idx %u got=%u ref=%u\n", ci, i, eo[i], ref_v); exp_ok = 0; break; }
        }
    }
    CHECK("GPU ixc_expand bit-exact across quads, fans, 8-bit lists, cap & ilen clamping", exp_ok);
}

int main(void) { @autoreleasepool {
    test_cpu();
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> q = [dev newCommandQueue];
    CHECK("Metal device and queue ready", dev != nil && q != nil);
    if (dev && q) test_gpu(dev, q);
    printf("t_prim_expand: %d checks, %d failed\n", checks, failed);
    return failed != 0;
} }
