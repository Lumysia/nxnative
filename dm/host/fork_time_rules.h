// Time zone rules (hle_time.c includes it where its own statics are in scope)
// A time zone rule as the time service gives it, 0x4000 bytes the game keeps and hands back (the layout libnx and Ryujinx use): the moments the zone's offset changes, and what it changes to.
// The host fills it from the system's zone data (CFTimeZoneGetData, a TZif file), and past the data's last change from the system's daylight saving rule, up to TZ_LAST
typedef struct { int32_t offset; uint8_t dst, pad0[3]; int32_t name; uint8_t is_standard, is_utc, pad1[2]; } tz_type;
typedef struct {
    int32_t changes, types, chars;
    uint8_t goes_back, goes_ahead, pad[2];
    int64_t at[1000];
    uint8_t type_at[1000];
    tz_type type[128];
    char names[512];
    int32_t first_type;
    uint8_t reserved[0x12c4];
} tz_rule;
_Static_assert(sizeof(tz_rule) == 0x4000 && offsetof(tz_rule, type) == 0x2338 && offsetof(tz_rule, first_type) == 0x2d38, "nn::time::TimeZoneRule");
static const int64_t TZ_LAST = 4102444800;   // 2100-01-01
static int64_t tz_big(const uint8_t *p, int n) { int64_t v = p[0] & 0x80 ? -1 : 0; for (int k = 0; k < n; k++) v = (int64_t)((uint64_t)v << 8 | p[k]); return v; }
// The type with these values, added when the rule has none; -1 when it is full
static int tz_add_type(tz_rule *rule, int32_t offset, int dst, const char *name) {
    for (int k = 0; k < rule->types; k++) if (rule->type[k].offset == offset && rule->type[k].dst == dst && !strcmp(rule->names + rule->type[k].name, name)) return k;
    size_t n = strlen(name) + 1;
    if (rule->types < 0 || rule->types >= 128 || (size_t)rule->chars + n > sizeof rule->names) return -1;
    rule->type[rule->types] = (tz_type){.offset = offset, .dst = dst != 0, .name = rule->chars};
    memcpy(rule->names + rule->chars, name, n);
    rule->chars += (int32_t)n;
    return rule->types++;
}
static int tz_add_change(tz_rule *rule, int64_t at, int type) {
    if (type < 0 || rule->changes == 1000 || (rule->changes && rule->at[rule->changes - 1] >= at)) return 0;
    rule->at[rule->changes] = at;
    rule->type_at[rule->changes++] = (uint8_t)type;
    return 1;
}
static void tz_from_file(tz_rule *rule, const uint8_t *p, size_t size) {   // RFC 8536: the 64-bit block of a version 2 file, else the only one
    enum { HEAD = 44 };
    for (int wide = 0; wide < 2; wide++) {
        if (size < HEAD || memcmp(p, "TZif", 4)) return;
        size_t n[6], time = wide ? 8 : 4;   // UTC marks, standard marks, leap seconds, changes, types, characters
        for (int k = 0; k < 6; k++) { n[k] = (size_t)(uint32_t)tz_big(p + 20 + 4 * k, 4); if (n[k] > 100000) return; }
        size_t body = n[3] * (time + 1) + n[4] * 6 + n[5] + n[2] * (time + 4) + n[1] + n[0];
        if (size - HEAD < body) return;
        if (!wide && p[4] >= '2') { p += HEAD + body; size -= HEAD + body; continue; }
        const uint8_t *at = p + HEAD, *index = at + n[3] * time, *type = index + n[3], *names = type + n[4] * 6;
        int own[256];
        if (!n[4] || n[4] > 256 || !n[5] || names[n[5] - 1]) return;
        for (size_t k = 0; k < n[4]; k++) own[k] = type[6 * k + 5] < n[5] ? tz_add_type(rule, (int32_t)tz_big(type + 6 * k, 4), type[6 * k + 4], (const char *)names + type[6 * k + 5]) : -1;
        rule->first_type = own[0] < 0 ? 0 : own[0];
        size_t skip = n[3] > 700 ? n[3] - 700 : 0;   // leaves room for the years to come
        if (skip && index[skip - 1] < n[4] && own[index[skip - 1]] >= 0) rule->first_type = own[index[skip - 1]];
        for (size_t k = skip; k < n[3]; k++) if (index[k] < n[4]) (void)tz_add_change(rule, tz_big(at + time * k, (int)time), own[index[k]]);
        return;
    }
}
static int tz_type_now(tz_rule *rule, CFTimeZoneRef zone, int64_t at) {
    char name[16] = "UTC";
    CFAbsoluteTime when = (double)at - kCFAbsoluteTimeIntervalSince1970;
    CFStringRef text = CFTimeZoneCopyAbbreviation(zone, when);
    if (text) { if (!CFStringGetCString(text, name, sizeof name, kCFStringEncodingASCII)) memcpy(name, "UTC", 4); CFRelease(text); }
    return tz_add_type(rule, (int32_t)CFTimeZoneGetSecondsFromGMT(zone, when), CFTimeZoneIsDaylightSavingTime(zone, when), name);
}
static int load_rule(tz_rule *rule, const char *location) {   // 1 when the system knows the zone
    char name[LOCATION_NAME_SIZE] = {0};
    memcpy(name, location, LOCATION_NAME_SIZE - 1);
    memset(rule, 0, sizeof *rule);
    CFStringRef text = CFStringCreateWithCString(NULL, name, kCFStringEncodingASCII);
    CFTimeZoneRef zone = text && name[0] ? CFTimeZoneCreateWithName(NULL, text, true) : NULL;
    if (text) CFRelease(text);
    if (!zone) return 0;
    CFDataRef data = CFTimeZoneGetData(zone);
    if (data) tz_from_file(rule, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data));
    if (!rule->types) rule->first_type = tz_type_now(rule, zone, 0);
    int64_t at = rule->changes ? rule->at[rule->changes - 1] : 0;
    while (at < TZ_LAST) {
        CFAbsoluteTime next = CFTimeZoneGetNextDaylightSavingTimeTransition(zone, (double)at - kCFAbsoluteTimeIntervalSince1970);
        int64_t then = (int64_t)(next + kCFAbsoluteTimeIntervalSince1970);
        if (next == 0 || then <= at || then >= TZ_LAST || !tz_add_change(rule, then, tz_type_now(rule, zone, then))) break;
        at = then;
    }
    CFRelease(zone);
    return 1;
}
static const tz_type *rule_type(const tz_rule *rule, int64_t t) {   // NULL for memory that is not a rule
    if (!rule || rule->types < 1 || rule->types > 128 || rule->changes < 0 || rule->changes > 1000 || rule->chars < 1 || rule->chars > 512) return NULL;
    int low = 0, high = rule->changes;   // the changes up to t
    while (low < high) { int mid = (low + high) / 2; if (rule->at[mid] <= t) low = mid + 1; else high = mid; }
    int k = low ? rule->type_at[low - 1] : rule->first_type;
    return k >= 0 && k < rule->types ? &rule->type[k] : NULL;
}
static int rule_calendar(CalendarTime *ct, CalendarAdditionalInfo *ai, int64_t t, const tz_rule *rule) {
    const tz_type *type = rule_type(rule, t);
    time_t local = type ? (time_t)(t + type->offset) : 0;
    struct tm tm;
    if (!type || !gmtime_r(&local, &tm)) return 0;
    if (ct) *ct = (CalendarTime){(int16_t)(tm.tm_year + 1900), (int8_t)(tm.tm_mon + 1), (int8_t)tm.tm_mday, (int8_t)tm.tm_hour, (int8_t)tm.tm_min, (int8_t)tm.tm_sec, 0};
    if (ai) {
        *ai = (CalendarAdditionalInfo){.wday = (uint32_t)tm.tm_wday, .yday = (uint32_t)tm.tm_yday, .dst = type->dst, .offset = type->offset};
        if (type->name >= 0 && type->name < 512) for (int k = 0; k < 7 && type->name + k < 512 && rule->names[type->name + k]; k++) ai->tzname[k] = rule->names[type->name + k];
    }
    return 1;
}
// The moments a local time names in the zone: two when the clocks went back over it; one that they skipped is read with the offset before the change, as mktime does. -1 for memory that is not a rule
static int rule_posix(int64_t *out, int max, const CalendarTime *ct, const tz_rule *rule) {
    struct tm tm = {.tm_year = ct->year - 1900, .tm_mon = ct->month - 1, .tm_mday = ct->day, .tm_hour = ct->hour, .tm_min = ct->minute, .tm_sec = ct->second};
    int64_t utc = (int64_t)timegm(&tm), found[2];
    const tz_type *before = rule_type(rule, utc - 86400), *after = rule_type(rule, utc + 86400), *at;
    int n = 0;
    if (!before || !after) return -1;
    if ((at = rule_type(rule, utc - before->offset)) && at->offset == before->offset) found[n++] = utc - before->offset;
    if (after->offset != before->offset && (at = rule_type(rule, utc - after->offset)) && at->offset == after->offset) found[n++] = utc - after->offset;
    if (!n) found[n++] = utc - before->offset;
    for (int k = 0; k < n && k < max; k++) out[k] = found[k];
    return n < max ? n : max < 0 ? 0 : max;
}
HLE_FORCE("_ZN2nn4time16LoadTimeZoneRuleEPNS0_12TimeZoneRuleERKNS0_12LocationNameE", "time zone rule from the time service; the host's zone data, the device's zone for a name it does not know", Result, h_time_LoadRule,
          void *rule, const char *name) {
    dm_guest_write_prepare(rule, sizeof(tz_rule));
    if (name && load_rule(rule, name)) return RES_OK;
    char device[LOCATION_NAME_SIZE];
    device_location_name(device);
    LOG("time::LoadTimeZoneRule: the host does not know the zone %.36s, the device's (%s) is used", name ? name : "?", device);
    (void)load_rule(rule, device);
    return RES_OK;
}
HLE_FORCE("_ZN2nn4time14ToCalendarTimeEPNS0_12CalendarTimeEPNS0_22CalendarAdditionalInfoERKNS0_9PosixTimeERKNS0_12TimeZoneRuleE", "conversion with an explicit time zone rule (LoadTimeZoneRule above)",
          Result, h_time_ToCalendarTimeRule, CalendarTime *ct, CalendarAdditionalInfo *ai, const int64_t *pt, const void *rule) {
    return rule_calendar(ct, ai, *pt, rule) ? RES_OK : h_time_ToCalendarTime(ct, ai, pt);
}
