// What hle_sf.c asks about addresses, for the tests that include it and have no SDK 0 guest. A test's own definition wins.
// Without dm.h, so that a changed parameter of what only SDK 0 guests reach is no error here
#include <stdint.h>
#include <stdlib.h>
__attribute__((weak)) int dm_sdk_major(void) { return 18; }
__attribute__((weak)) int dm_guest_as_contains(uintptr_t a) { (void)a; return 0; }
__attribute__((weak)) void *module_of(const void *p) { (void)p; return NULL; }
__attribute__((weak)) void dm_guest_as_resolve_36(void) { abort(); }
