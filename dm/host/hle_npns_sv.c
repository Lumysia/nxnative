// The push notification service (npns:u) for the client a game links into its own main (nn::npns, https://switchbrew.org/wiki/NPNS_services#npns:u).
// No push ever arrives on the host: listening succeeds, the events never fire and Receive finds the queue empty. A player's token names them to the game's own server and stays the same between runs.
#include "hle.h"
#include <CommonCrypto/CommonDigest.h>

enum {
    NPNS_NOT_RECEIVED = 0x69au,   // Animal Crossing's Receive loop ends on this result alone (main+0x598c80): success hands it a notification, and any other error aborts
    NPNS_OUT_OF_HANDLES = 0xce01u,
    NPNS_MALFORMED = 0x1ce0au,
    NPNS_UNIMPLEMENTED = 0xf601u,
    NPNS_LISTEN_ALL = 1,
    NPNS_LISTEN_TO = 2,
    NPNS_RECEIVE = 3,
    NPNS_RECEIVE_RAW = 4,
    NPNS_GET_RECEIVE_EVENT = 5,
    NPNS_GET_STATE_CHANGE_EVENT = 7,
    NPNS_LISTEN_TO_BY_NAME = 8,
    NPNS_CREATE_TOKEN = 21,
    NPNS_DESTROY_TOKEN = 23,
    NPNS_LISTEN_TO_MY_APPLICATION_ID = 26,
    NPNS_SUSPEND = 101,
    NPNS_RESUME = 102,
    NPNS_UID_BYTES = 16,
    NPNS_TOKEN_CHARS = 40,
};

static Result npns_create_token(sf_req *r) {
    static const char hex[] = "0123456789abcdef", purpose[4] = "npns";
    if (r->in_len < NPNS_UID_BYTES) return NPNS_MALFORMED;
    uint8_t seed[sizeof purpose + NPNS_UID_BYTES], hash[CC_SHA256_DIGEST_LENGTH];
    memcpy(seed, purpose, sizeof purpose);
    memcpy(seed + sizeof purpose, r->in, NPNS_UID_BYTES);
    CC_SHA256(seed, sizeof seed, hash);
    for (unsigned i = 0; i < NPNS_TOKEN_CHARS; i++) r->out[i] = (uint8_t)hex[i & 1 ? hash[i / 2] & 15 : hash[i / 2] >> 4];
    r->out_len = NPNS_TOKEN_CHARS;
    return RES_OK;
}

static Result npns_answer(sf_req *r) {
    switch (r->cmd) {
    case NPNS_LISTEN_ALL:
    case NPNS_LISTEN_TO:
    case NPNS_LISTEN_TO_BY_NAME:
    case NPNS_LISTEN_TO_MY_APPLICATION_ID:
    case NPNS_DESTROY_TOKEN:
    case NPNS_SUSPEND:
    case NPNS_RESUME:
        return RES_OK;
    case NPNS_RECEIVE:
    case NPNS_RECEIVE_RAW:
        return NPNS_NOT_RECEIVED;
    case NPNS_GET_RECEIVE_EVENT:
    case NPNS_GET_STATE_CHANGE_EVENT:
        r->out_copy = hle_new_event(NULL);
        return r->out_copy ? RES_OK : NPNS_OUT_OF_HANDLES;
    case NPNS_CREATE_TOKEN:
        return npns_create_token(r);
    default:
        LOG("[RED] npns:u: unimplemented command %u", r->cmd);
        return NPNS_UNIMPLEMENTED;
    }
}

SF_SERVICE("npns:u", npns_answer);
