// Reads a play report (nn::prepo::PlayReport) the game saves: an event id and one MessagePack map of named values.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum { PR_EVENT_MAX = 32, PR_OLD_BYTES = 0x38, PR_BYTES = 0x40, PR_BUFFER_MAX = 0x4000 };
typedef struct { const uint8_t *p, *end; } pr_cursor;
typedef struct { char kind; uint64_t u; double f; const char *s; uint32_t n; } pr_value;   // kind: i integer (u; n = 1 when negative), b bool, f float, s string, - anything else

// Where the report keeps its values. SDKs with SetOptInCheckEnabled hold a bool at 0x20, then buffer, size and bytes written at 0x28; earlier ones have the three at 0x20
static inline int pr_layout(const uint8_t raw[PR_BYTES], uint64_t *buffer, uint64_t *used) {
    uint64_t w[4];
    memcpy(w, raw + PR_EVENT_MAX, sizeof w);
    const uint64_t *f = w[1] >= 0x10000 ? w + 1 : w;
    if (f[0] < 0x10000 || f[1] > PR_BUFFER_MAX || f[2] > f[1] || f[2] < 3) return 0;
    size_t n = strnlen((const char *)raw, PR_EVENT_MAX);
    if (!n || n == PR_EVENT_MAX) return 0;
    for (size_t i = 0; i < n; i++) if (raw[i] <= 0x20 || raw[i] >= 0x7f) return 0;
    *buffer = f[0]; *used = f[2];
    return 1;
}

static inline int pr_be(pr_cursor *c, unsigned bytes, uint64_t *out) {
    if ((size_t)(c->end - c->p) < bytes) return 0;
    uint64_t v = 0;
    while (bytes--) v = v << 8 | *c->p++;
    *out = v;
    return 1;
}

static inline int pr_read(pr_cursor *c, pr_value *v, int depth) {
    uint64_t t, n = 0;
    *v = (pr_value){.kind = '-'};
    if (depth > 8 || !pr_be(c, 1, &t)) return 0;
    if (t < 0x80) { v->kind = 'i'; v->u = t; return 1; }
    if (t >= 0xe0) { v->kind = 'i'; v->u = (uint64_t)(int64_t)(int8_t)t; v->n = 1; return 1; }
    if (t >= 0xcc && t <= 0xd3) {
        unsigned bytes = 1u << (t & 3);
        if (!pr_be(c, bytes, &v->u)) return 0;
        v->kind = 'i';
        if (t >= 0xd0) { int64_t x = bytes == 1 ? (int8_t)v->u : bytes == 2 ? (int16_t)v->u : bytes == 4 ? (int32_t)v->u : (int64_t)v->u; v->u = (uint64_t)x; v->n = x < 0; }
        return 1;
    }
    if (t == 0xc0) return 1;
    if (t == 0xc2 || t == 0xc3) { v->kind = 'b'; v->u = t & 1; return 1; }
    if (t == 0xca) { float f; if (!pr_be(c, 4, &n)) return 0; uint32_t w = (uint32_t)n; memcpy(&f, &w, 4); v->kind = 'f'; v->f = f; return 1; }
    if (t == 0xcb) { if (!pr_be(c, 8, &n)) return 0; memcpy(&v->f, &n, 8); v->kind = 'f'; return 1; }
    uint64_t items = 0;
    if (t < 0x90) items = 2 * (t & 15);
    else if (t < 0xa0) items = t & 15;
    else if (t < 0xc0) { n = t & 31; v->kind = 's'; }
    else if (t >= 0xd9 && t <= 0xdb) { if (!pr_be(c, 1u << (t - 0xd9), &n)) return 0; v->kind = 's'; }
    else if (t >= 0xc4 && t <= 0xc6) { if (!pr_be(c, 1u << (t - 0xc4), &n)) return 0; }
    else if (t >= 0xc7 && t <= 0xc9) { if (!pr_be(c, 1u << (t - 0xc7), &n)) return 0; n++; }
    else if (t >= 0xd4 && t <= 0xd8) n = (1u << (t - 0xd4)) + 1;
    else if (t >= 0xdc && t <= 0xdf) { if (!pr_be(c, t & 1 ? 4 : 2, &items)) return 0; if (t >= 0xde) items *= 2; }
    else return 0;
    if (n > (size_t)(c->end - c->p)) return 0;
    if (v->kind == 's') { v->s = (const char *)c->p; v->n = (uint32_t)n; }
    c->p += n;
    for (pr_value skip; items; items--) if (!pr_read(c, &skip, depth + 1)) return 0;
    return 1;
}

static inline int pr_plain(const char *s, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) if (s[i] <= 0x20 || s[i] >= 0x7f) return 0;
    return n && n <= 64;
}

// One line of the report's numbers and names. Text and wide numbers under a key that ends in "Id" say who or which session it is, not what happened, and are left out
static inline int pr_describe(const uint8_t *data, size_t bytes, char *out, size_t cap) {
    pr_cursor c = {data, data + bytes};
    uint64_t t, count;
    size_t at = 0;
    if (cap) *out = 0;
    if (!pr_be(&c, 1, &t)) return 0;
    if (t >= 0x80 && t < 0x90) count = t & 15;
    else if (t != 0xde || !pr_be(&c, 2, &count)) return 0;
    for (; count; count--) {
        pr_value k, v;
        char text[80];
        if (!pr_read(&c, &k, 0) || k.kind != 's' || !pr_read(&c, &v, 0)) return 0;
        if (!pr_plain(k.s, k.n)) continue;
        int who = k.n >= 2 && !strncasecmp(k.s + k.n - 2, "id", 2);
        if (v.kind == 'i' && v.n) snprintf(text, sizeof text, "%lld", (long long)v.u);
        else if (v.kind == 'i' && !(who && v.u > UINT32_MAX)) snprintf(text, sizeof text, v.u < 0x10000 ? "%llu" : "0x%llx", (unsigned long long)v.u);
        else if (v.kind == 'b') snprintf(text, sizeof text, "%s", v.u ? "true" : "false");
        else if (v.kind == 'f') snprintf(text, sizeof text, "%g", v.f);
        else if (v.kind == 's' && !who && pr_plain(v.s, v.n)) snprintf(text, sizeof text, "%.*s", (int)v.n, v.s);
        else continue;
        int n = snprintf(out + at, cap - at, " %.*s=%s", (int)k.n, k.s, text);
        if (n < 0 || (size_t)n >= cap - at) { out[at] = 0; return 1; }
        at += (size_t)n;
    }
    return 1;
}
