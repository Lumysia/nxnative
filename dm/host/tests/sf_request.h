// Sends requests to services answered by name, as a client of its own would. For tests that include hle_sf.c and define CHECK(condition, what)
#pragma once
#include "sf_table_check.h"
// One request: raw arguments, input buffers (mapped, A descriptors) and output buffers (B descriptors); the answer's raw data and handles
typedef struct { void *p; size_t n; } buf;
typedef struct { Result result; int32_t w[16]; uint32_t copy[2], move; } answer;
static answer ask_(uint32_t h, unsigned cmd, const void *in, size_t in_size, const buf *a, unsigned na, const buf *b, unsigned nb) {
    static __thread uint32_t m[0x40] __attribute__((aligned(16)));
    memset(m, 0, sizeof m);
    m[0] = 4 | na << 20 | nb << 24;
    uint32_t *p = m + 2;
    for (unsigned k = 0; k < na + nb; k++, p += 3) {
        const buf *d = k < na ? &a[k] : &b[k - na];
        uint64_t at = (uintptr_t)d->p;
        p[0] = (uint32_t)d->n; p[1] = (uint32_t)at; p[2] = (uint32_t)(at >> 36 & 0x3fffff) << 2 | (uint32_t)(at >> 32 & 15) << 28;
    }
    unsigned data = (unsigned)(p - m), cmif = (data + 3) & ~3u;
    m[1] = cmif - data + 4 + (unsigned)(in_size + 3) / 4;
    m[cmif] = 0x49434653; m[cmif + 2] = cmd;
    if (in_size) memcpy(m + cmif + 4, in, in_size);
    answer r = {0};
    r.result = h_sf_Send(h, m, sizeof m);
    if (r.result) return r;
    unsigned out = 4;
    if (m[1] >> 31) {
        unsigned copies = m[2] >> 1 & 15, moves = m[2] >> 5 & 15;
        for (unsigned k = 0; k < copies && k < 2; k++) r.copy[k] = m[3 + k];
        if (moves) r.move = m[3 + copies];
        out = (3 + copies + moves + 3) & ~3u;
    }
    CHECK(m[out] == 0x4f434653, "the answer's header is where its handles leave it");
    r.result = m[out + 2];
    memcpy(r.w, m + out + 4, sizeof r.w);
    return r;
}
#define IN(...) (const int32_t[]){__VA_ARGS__}, sizeof((const int32_t[]){__VA_ARGS__})
#define BUFS(...) (const buf[]){__VA_ARGS__}, sizeof((const buf[]){__VA_ARGS__}) / sizeof(buf)
#define NONE NULL, 0
static uint32_t open_service(const char *name) { uint32_t h = 0; CHECK(!h_sf_Connect(&h, name) && h, name); return h; }
