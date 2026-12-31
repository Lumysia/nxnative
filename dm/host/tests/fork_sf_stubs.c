// What hle_sf.c asks about addresses of SDK 0 guests, for the tests that include it and have no such guest. A test's own definition wins
#include "../hle.h"
__attribute__((weak)) int dm_sdk_major(void) { return 18; }
__attribute__((weak)) int dm_guest_as_contains(uintptr_t a) { (void)a; return 0; }
__attribute__((weak)) uint64_t dm_guest_as_resolve_36(uint64_t a36, uint64_t size) { (void)size; return a36; }
__attribute__((weak)) module_t *module_of(const void *p) { (void)p; return NULL; }
