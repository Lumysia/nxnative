#pragma once
#include "hle.h"
// Shorthands for the command tables of hle_*_sv.c (sf_iface, hle.h). The first line that covers a command answers it
#define SF_R(module, description) ((module) | (description) << 9)
#define OK(id) {id}
#define OKS(first, last) {first, last}
#define FAILS(first, last, result) {first, last, result}
#define NEVER(id) {id, .event = 1}
#define OBJECT(id, iface) {id, .object = &iface}
#define OBJECT_RANGE(first, last, iface) {first, last, .object = &iface}
#define CALL(id, fn) {id, .answer = fn}

typedef struct { uint8_t *p; size_t size; } sf_span;
static uint8_t sf_no_buffer[1];
static inline void args(const sf_req *r, void *out, size_t size) {   // the raw input, zeros past what the client sent
    memset(out, 0, size);
    memcpy(out, r->in, r->in_len < size ? r->in_len : size);
}
static inline sf_span sf_in(const sf_req *r, unsigned k) {   // the k-th input buffer: mapped, else by pointer; size 0 when the client gave none
    if (k < r->na && r->a[k].p && r->a[k].size) return (sf_span){r->a[k].p, (size_t)r->a[k].size};
    if (k < r->nx && r->x[k].p && r->x[k].size) return (sf_span){r->x[k].p, (size_t)r->x[k].size};
    return (sf_span){sf_no_buffer, 0};
}
static inline sf_span sf_out(const sf_req *r, unsigned k) {
    if (k < r->nb && r->b[k].p && r->b[k].size) return (sf_span){r->b[k].p, (size_t)r->b[k].size};
    if (k < r->nc && r->c[k].p && r->c[k].size) return (sf_span){r->c[k].p, (size_t)r->c[k].size};
    return (sf_span){sf_no_buffer, 0};
}
static inline Result sf_fill(sf_span to, const void *data, size_t size) {   // the whole buffer: data, then zeros; an error when it does not fit
    if (!to.size) return SF_R(10, 235);
    dm_guest_write_prepare(to.p, to.size);
    memset(to.p, 0, to.size);
    if (size > to.size) return SF_R(10, 235);
    memcpy(to.p, data, size);
    return RES_OK;
}
static inline Result put(sf_req *r, const void *value, size_t size) {
    memcpy(r->out, value, size);
    r->out_len = size;
    return RES_OK;
}
static inline Result put_u32(sf_req *r, uint32_t value) { return put(r, &value, sizeof value); }
static inline Result put_u64(sf_req *r, uint64_t value) { return put(r, &value, sizeof value); }
static inline Result one(sf_req *r) { return put_u32(r, 1); }
static inline Result finished(sf_req *r) {   // the event of a request that was over when it was made
    uint32_t signal;
    if (!(r->out_copy = hle_new_event(&signal))) return SF_R(1, 105);
    hle_signal_event_handle(signal);
    return RES_OK;
}
