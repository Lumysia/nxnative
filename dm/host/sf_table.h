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
