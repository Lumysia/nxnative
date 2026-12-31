// What this fork's hle_account.c needs besides upstream's, for tests that link it without hle_account_users.c: this device's own users, and the service tables' stubs
#pragma once
#include "../account_users.h"
#include "sf_stubs.h"
__attribute__((weak)) uint64_t dm_account_identity(void) { return 0; }
__attribute__((weak)) int dm_account_nick_valid(const char *nick) { return nick && *nick; }
__attribute__((weak)) uint64_t dm_uid_hi(void) { return DM_UID1_DEFAULT; }
__attribute__((weak)) void dm_user_uid(int user, uint64_t uid[2]) { uid[0] = DM_UID0 + (uint64_t)user; uid[1] = dm_uid_hi(); }
__attribute__((weak)) int dm_uid_user(const void *uid) {
    for (int i = 0; uid && i < DM_USERS; i++) { uint64_t own[2]; dm_user_uid(i, own); if (!memcmp(uid, own, sizeof own)) return i; }
    return -1;
}
