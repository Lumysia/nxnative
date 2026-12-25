// What a host file's service tables link to, for tests that send no requests. A test with its own dm_guest_write_prepare
// defines SF_STUBS_NO_WRITE_PREPARE, and one with everything but the tables' answer SF_STUBS_TABLES_ONLY
#pragma once
#include "../hle.h"
__attribute__((weak)) Result sf_table_answer(sf_req *r) { (void)r; return RES_FAIL; }
#ifndef SF_STUBS_NO_WRITE_PREPARE
__attribute__((weak)) void dm_guest_write_prepare(void *addr, size_t len) { (void)addr; (void)len; }
#endif
#ifndef SF_STUBS_TABLES_ONLY
__attribute__((weak)) uint32_t hle_new_event(uint32_t *write_end) { if (write_end) *write_end = 0; return 0; }
__attribute__((weak)) int hle_signal_event_handle(uint32_t h) { (void)h; return 0; }
__attribute__((weak)) uint32_t hle_new_readonly_shmem(const hle_readonly_shmem *memory) { (void)memory; return 0; }
__attribute__((weak)) uint32_t sf_state_session(void *state, void (*close)(void *)) { (void)state; (void)close; return 0; }
#endif
