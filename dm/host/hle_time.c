// nn::time: a real device gets the network-calibrated user clock through the time service; the host reads the system clock directly (single machine, offline).
// Layout follows the public Horizon ABI: PosixTime = int64 seconds; CalendarTime = {s16 year, s8 month/day/hour/minute/second};
// CalendarAdditionalInfo = {u32 day of week, u32 day of year, char time zone name[8], u32 DST, s32 UTC offset in seconds}.
#include "hle.h"
#include "sf_table.h"
#include "online.h"
#include <CoreFoundation/CoreFoundation.h>
#include <stdatomic.h>
#include <time.h>

typedef struct { int16_t year; int8_t month, day, hour, minute, second; int8_t pad; } CalendarTime;
typedef struct { uint32_t wday, yday; char tzname[8]; uint32_t dst; int32_t offset; } CalendarAdditionalInfo;
static const int64_t ns_per_second = 1000000000;
static const int64_t steady_epoch_s = 946684800;   // 2000-01-01 00:00:00 UTC (Switch minimum calendar year; keeps offset non-zero and steady time positive through 2292)
#define STEADY_SOURCE_ID "dmhost-steady-02"        // bumped from dmhost-steady-01 when the steady clock moved off boot uptime so old saves take network spans with zero user-clock diff
enum { LOCATION_NAME_SIZE = 0x24 };   // nn::time::LocationName: char[0x24], NUL-terminated

// Extract a valid Switch LocationName ("UTC" or a known IANA Area/Location name) from a TZ value or zoneinfo path, zero-filling out.
// Rejects abbreviations ("PST"), POSIX rules ("PST8PDT,M3.2.0,M11.1.0", "EST5EDT", "JST-9"), path traversal (".."), and names >= 0x24 bytes.
static int location_name_from_tz(const char *s, char out[LOCATION_NAME_SIZE]) {
    if (!s) return 0;
    if (*s == ':') s++;
    for (const char *z; (z = strstr(s, "zoneinfo/"));) s = z + 9;
    size_t n = strlen(s);
    if (!n || n >= LOCATION_NAME_SIZE || *s == '/' || strstr(s, "..")) return 0;
    if (!strcmp(s, "UTC")) { memset(out, 0, LOCATION_NAME_SIZE); memcpy(out, "UTC", 3); return 1; }
    if (!strchr(s, '/')) return 0;
    CFStringRef name = CFStringCreateWithCString(NULL, s, kCFStringEncodingUTF8);
    if (!name) return 0;
    CFTimeZoneRef tz = CFTimeZoneCreateWithName(NULL, name, false);
    CFRelease(name);
    if (!tz) return 0;
    CFRelease(tz);
    memset(out, 0, LOCATION_NAME_SIZE);
    memcpy(out, s, n);
    return 1;
}

// Device location name (char[0x24], NUL-terminated, zero-filled): an IANA name ("Asia/Tokyo", "UTC"), as a Switch reports it.
// Honors a valid TZ override first (main.c sets TZ=UTC for DM_FIXED_TIME, and unit tests set TZ); otherwise queries CoreFoundation
// (CFTimeZoneCopySystem, sandbox-safe on both macOS and iOS) and falls back to "UTC".
static void device_location_name(char out[LOCATION_NAME_SIZE]) {
    if (location_name_from_tz(getenv("TZ"), out)) return;
    memset(out, 0, LOCATION_NAME_SIZE);
    CFTimeZoneRef tz = CFTimeZoneCopySystem();
    if (tz) {
        CFStringRef name = CFTimeZoneGetName(tz);
        char buf[LOCATION_NAME_SIZE];
        if (name && CFStringGetCString(name, buf, sizeof buf, kCFStringEncodingUTF8) &&
            buf[0] && (strchr(buf, '/') || !strcmp(buf, "UTC") || !strcmp(buf, "GMT"))) {
            strlcpy(out, !strcmp(buf, "GMT") ? "UTC" : buf, LOCATION_NAME_SIZE);
            CFRelease(tz);
            return;
        }
        CFRelease(tz);
    }
    memcpy(out, "UTC", 3);
}
HLE_FORCE("_ZN2nn4time21GetDeviceLocationNameEPNS0_12LocationNameE", "device time zone name → host time zone (IANA name)", Result, h_time_LocName, char *out) {
    device_location_name(out); return RES_OK;
}

// The names GetDeviceLocationName and LoadTimeZoneRule take: "UTC" and the host's IANA Area/Location names
static CFIndex location_names(void *out, CFIndex skip, CFIndex max) {
    char name[LOCATION_NAME_SIZE];
    CFIndex n = 0;
    CFArrayRef known = CFTimeZoneCopyKnownNames();
    for (CFIndex i = -1; known && i < CFArrayGetCount(known); i++) {
        if (i < 0) location_name_from_tz("UTC", name);
        else {
            char ascii[LOCATION_NAME_SIZE];
            CFStringRef s = CFArrayGetValueAtIndex(known, i);
            if (!CFStringGetCString(s, ascii, sizeof ascii, kCFStringEncodingASCII) || !location_name_from_tz(ascii, name)) continue;
        }
        if (out && n >= skip && n - skip < max) memcpy((char *)out + (n - skip) * LOCATION_NAME_SIZE, name, LOCATION_NAME_SIZE);
        n++;
    }
    if (known) CFRelease(known);
    return n;
}
HLE_FORCE("_ZN2nn4time25GetTotalLocationNameCountEv", "number of time zone names: the host's", int, h_time_LocCount, void) { return (int)location_names(NULL, 0, 0); }
HLE_FORCE("_ZN2nn4time20LoadLocationNameListEPiPNS0_12LocationNameEii", "time zone names from an offset: the host's", Result, h_time_LocList, int *count, void *out, int max, int offset) {
    CFIndex left = location_names(out, offset, max) - offset;
    *count = left < 0 ? 0 : left < max ? (int)left : max;
    return RES_OK;
}
HLE_FORCE("_ZN2nn4time22GetTimeZoneRuleVersionEPNS0_19TimeZoneRuleVersionE", "time zone rule version (char[16])", void, h_time_TzVersion, char *out) { memset(out, 0, 16); memcpy(out, "2025b", 5); }
// The console settings time!standard_user_clock_initial_year (2019) and the end of its first setup, which the host never ran
HLE_FORCE("_ZN2nn4time37GetStandardUserSystemClockInitialYearEv", "first year the user clock can be set to", int, h_time_InitialYear, void) { return 2019; }
HLE_FORCE("_ZN2nn4time23GetInitialLaunchEndTimeEPNS0_9PosixTimeE", "end of the console's first setup: the first second the user clock can hold", void, h_time_SetupEnd, int64_t *out) { *out = 1546300800; }
HLE_FORCE("_ZN2nn4time34GetStandardUserClockOperationEventEPNS_2os11SystemEventENS1_14EventClearModeE", "user clock set by the player; never signalled", void, h_time_UserClockEv, void *ev, int mode) { hle_bind_system_event(ev, mode); }
HLE_FORCE("_ZN2nn4time37GetStandardNetworkClockOperationEventEPNS_2os11SystemEventENS1_14EventClearModeE", "network clock corrected; never signalled", void, h_time_NetClockEv, void *ev, int mode) { hle_bind_system_event(ev, mode); }
HLE_FORCE("_ZN2nn4time35GetDeviceLocationNameOperationEventEPNS_2os11SystemEventENS1_14EventClearModeE", "time zone set by the player; never signalled", void, h_time_LocEv, void *ev, int mode) { hle_bind_system_event(ev, mode); }

// DM_FIXED_TIME=seconds (for deterministic comparison): the user clock always returns this value (and main.c pins the host time zone to UTC)
static int64_t fixed_time(void) {
    static int64_t v = -2;
    if (v == -2) { const char *e = getenv("DM_FIXED_TIME"); v = e ? strtoll(e, 0, 0) : -1;
                   if (v >= 0) LOG("DM_FIXED_TIME=%lld: the user clock returns a fixed value", (long long)v); }
    return v;
}
HLE_FORCE("_ZN2nn4time10InitializeEv", "connect to the time service; clocks come from the host system time instead", Result, h_time_Initialize, void) { return RES_OK; }
HLE_FORCE("_ZN2nn4time13IsInitializedEv", "the time service is taken over, always initialized", int, h_time_IsInitialized, void) { return 1; }
// Steady clock (continuous seconds since a fixed epoch + a 16-byte source ID UUID): anchored once per process from a paired (CLOCK_MONOTONIC, CLOCK_REALTIME) sample to
// wall - steady_epoch_s, then advanced strictly with CLOCK_MONOTONIC. Within a process both StandardSteadyClock and clock_gettime(CLOCK_MONOTONIC) stay strictly monotonic
// and non-negative even if NTP or the user steps the wall clock; across restarts, sleeps, reboots, NTP adjustments and Mac/iPhone cloud saves, wall - steady stays equal to
// steady_epoch_s and steady spans follow real elapsed time. GetSpanBetween runs as is in sdk: it subtracts only when the source IDs match.
static pthread_mutex_t g_steady_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int g_steady_ready;
static int64_t g_steady_base_ns;
static int64_t steady_base_init(int64_t wall_ns, int64_t mono_ns) {
    pthread_mutex_lock(&g_steady_mu);
    if (!atomic_load_explicit(&g_steady_ready, memory_order_relaxed)) {
        int64_t epoch_ns = steady_epoch_s * ns_per_second;
        int64_t steady0 = wall_ns > epoch_ns ? wall_ns - epoch_ns : 0;
        g_steady_base_ns = steady0 - mono_ns;
        atomic_store_explicit(&g_steady_ready, 1, memory_order_release);
    }
    int64_t base = g_steady_base_ns;
    pthread_mutex_unlock(&g_steady_mu);
    return base;
}
static int64_t host_steady_from_sample(int64_t wall_ns, int64_t mono_ns, int64_t fixed) {
    if (fixed >= 0) return mono_ns;
    int64_t base = atomic_load_explicit(&g_steady_ready, memory_order_acquire)
        ? g_steady_base_ns : steady_base_init(wall_ns, mono_ns);
    int64_t s = mono_ns + base;
    return s >= 0 ? s : 0;
}
static int64_t host_steady_ns(void) {
    int64_t fixed = fixed_time();
    if (fixed >= 0) return (int64_t)clock_gettime_nsec_np(CLOCK_MONOTONIC);
    if (!atomic_load_explicit(&g_steady_ready, memory_order_acquire)) {
        uint64_t before = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        uint64_t wall = clock_gettime_nsec_np(CLOCK_REALTIME);
        uint64_t after = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        int64_t mono = (int64_t)(before + (after - before) / 2);
        return host_steady_from_sample((int64_t)wall, mono, -1);
    }
    int64_t s = (int64_t)clock_gettime_nsec_np(CLOCK_MONOTONIC) + g_steady_base_ns;
    return s >= 0 ? s : 0;
}
static void write_steady_point(uint8_t *out, int64_t seconds) {
    memcpy(out, &seconds, 8); memcpy(out + 8, STEADY_SOURCE_ID, 16);
}
HLE_FORCE("_ZN2nn4time19StandardSteadyClock19GetCurrentTimePointEPNS0_20SteadyClockTimePointE", "steady clock → launch-anchored host monotonic clock (seconds), fixed source ID", Result, h_time_SteadyNow, uint8_t *out) {
    write_steady_point(out, host_steady_ns() / ns_per_second);
    return RES_OK;
}
HLE_FORCE("_ZN2nn4time38GetStandardSteadyClockCurrentTimePointEPNS0_20SteadyClockTimePointE", "steady clock (the free function form, SDK 20) → host monotonic clock", Result, h_time_SteadyNowFn, uint8_t *out) { return h_time_SteadyNow(out); }
// The C++ clock form, a time_point of seconds in x0: the SDK asks the time service's steady-clock session (a global that time::Initialize fills) for GetCurrentTimePoint and returns 0
// without one (SDK 3.7, sdk+0x16edf4 in Mega Man Legacy Collection). Initialize is taken over and makes no session, so the clock never moved: the same seconds as GetCurrentTimePoint
HLE_FORCE("_ZN2nn4time19StandardSteadyClock3nowEv", "steady clock (std::chrono form) → host monotonic clock (seconds)", int64_t, h_time_SteadyClockNow, void) {
    uint8_t tp[24]; h_time_SteadyNow(tp); int64_t s; memcpy(&s, tp, 8); return s;
}
HLE_FORCE("_ZN2nn4time23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", "user clock → host time()", Result, h_time_GetCurrentTime, int64_t *out) {
    int64_t ft = fixed_time(); *out = ft >= 0 ? ft : time(NULL); return RES_OK;
}
// The adjustable user clock (Animal Crossing: New Horizons 3.0.3, whose days follow it): the SDK keeps it in a MonotonicSystemClock that Adjust sets from the user clock's context, and its
// GetCurrentTime reads the time service's shared memory, which the host never maps (an abort in MonotonicSystemClock::GetCurrentTime, sdk+0x4421cc on that build). On the host the user clock
// is the host's own clock, so it is this one too; its other readers, Adjust, and the adjustable network clock follow the user clock context below
HLE_FORCE("_ZN2nn4time25AdjustableUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", "adjustable user clock → host time(), as the user clock", Result, h_time_AdjGetCurrentTime, int64_t *out) { return h_time_GetCurrentTime(out); }
// The network clock: a Switch keeps it from its last time sync, so one that has ever been online reads it offline too. The host's clock is set from the network, so on the host the
// network clock is the user clock, in every reader: GetCurrentTime here, now() below and the clock snapshot's network fields. Games date their saves by it: Divinity: Original Sin 2
// failed its read here, kept its PosixTime 2, and showed every save as 18:00:02 31/12/1969, so Continue, which takes the newest, loaded an older save (PR #2359)
HLE_FORCE("_ZN2nn4time26StandardNetworkSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", "network clock → host time(), as the user clock (the host's clock is network-set)", Result, h_time_NetNow, int64_t *out) {
    Result r = h_time_GetCurrentTime(out);
    static _Atomic int once; if (!atomic_exchange(&once, 1)) LOG("time: the network clock's first read: %lld (the host's clock)", (long long)*out);
    return r;
}
// The C library's real-time clock (SDK 17): clock_gettime(CLOCK_REALTIME) calls the source that nntimeStartup selects once time::Initialize succeeds (sdk+0x8e414: 1 = the standard user clock,
// 2 = the adjustable one; 0, the system tick, before that), and std::chrono::system_clock::now() throws on its failure. The SDK's getters ask the time service: Ace Attorney Investigations
// Collection called std::terminate at its first real-time read, right after the first-boot language dialog (main+0x3f3f68; found by armyja, GitHub issue #18). The host user clock, to the nanosecond
static int h_time_timespec(int64_t *ts) {
    int64_t ft = fixed_time();
    if (ft >= 0) { ts[0] = ft; ts[1] = 0; return 0; }
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); ts[0] = t.tv_sec; ts[1] = t.tv_nsec; return 0;
}
HLE_FORCE("_ZN2nn4time41GetStandardUserSystemClockCurrentTimespecEP8timespec", "C library real-time clock from the user clock → host real time", int, h_time_StdTimespec, int64_t *ts) { return h_time_timespec(ts); }
HLE_FORCE("_ZN2nn4time43GetAdjustableUserSystemClockCurrentTimespecEP8timespec", "C library real-time clock from the adjustable user clock → host real time", int, h_time_AdjTimespec, int64_t *ts) { return h_time_timespec(ts); }
// The C library's monotonic clock (SDK 22): musl's clock_gettime dispatches CLOCK_MONOTONIC to the steady clock through an ifunc over this symbol, whose SDK implementation asks the time service's
// shared memory, which the host never maps. Unbound, the call fails and std::chrono::steady_clock::now() throws std::system_error: Well Dweller reached that at its first frame timer read (sdk+0x5f2e58
// → std::terminate). Backed by host_steady_ns() (strictly monotonic within the process), so clock_gettime and StandardSteadyClock agree
static int h_time_mono_timespec(int64_t *ts) {
    int64_t ns = host_steady_ns();
    ts[0] = ns / ns_per_second; ts[1] = ns % ns_per_second; return 0;
}
HLE_FORCE("_ZN2nn4time37GetStandardSteadyClockCurrentTimespecEP8timespec", "C library monotonic clock from the steady clock → host monotonic time", int, h_time_MonoTimespec, int64_t *ts) { return h_time_mono_timespec(ts); }
typedef struct { int64_t wall_ns, steady_ns; } TimeSample;
static TimeSample sample_clocks(int64_t fixed) {
    uint64_t before = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    uint64_t wall = clock_gettime_nsec_np(CLOCK_REALTIME);
    uint64_t after = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    int64_t mono = (int64_t)(before + (after - before) / 2);
    return (TimeSample){(int64_t)wall, host_steady_from_sample((int64_t)wall, mono, fixed)};
}
// The context is an s64 offset and the steady time point where it was set. Subtract the
// paired clocks before rounding to the SDK's whole seconds. On initial unadjusted creation
// (fixed < 0, !made), record steady time point 0 (the epoch origin) so all 0x20 bytes of
// SystemClockContext stay identical across launches, reboots, NTP steps, and devices; an
// in-process wall-clock shift (> 1 s against the steady clock) updates it to the current steady point.
static TimeSample read_clock_context(uint8_t *out, int64_t fixed) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static uint8_t ctx[0x20];
    static int64_t anchor_offset;
    static int made;
    pthread_mutex_lock(&mu);
    TimeSample sample = sample_clocks(fixed);
    int64_t delta_ns = sample.wall_ns - sample.steady_ns;
    int64_t steady = sample.steady_ns / ns_per_second;
    int64_t off = fixed >= 0 ? fixed - steady :
        (delta_ns + (delta_ns >= 0 ? ns_per_second / 2 : -ns_per_second / 2)) / ns_per_second;
    // Preserve the existing whole-second threshold. Use the snapshot's own steady
    // clock so pausing guest ticks cannot look like a wall-clock adjustment.
    if (!made || (fixed < 0 && llabs(off - anchor_offset) > 1)) {
        if (made) LOG("time: host clock moved %+lld s against the steady clock, new user clock context",
                      (long long)(off - anchor_offset));
        memcpy(ctx, &off, 8);
        write_steady_point(ctx + 8, (fixed >= 0 || made) ? steady : 0);
        anchor_offset = off;
        made = 1;
    }
    memcpy(out, ctx, sizeof ctx);
    pthread_mutex_unlock(&mu);
    return sample;
}
HLE_FORCE("_ZN2nn4time23StandardUserSystemClock21GetSystemClockContextEPNS0_18SystemClockContextE", "user clock context from the time service; the host's user clock over its steady clock, renewed when the host clock is set",
          Result, h_time_GetContext, uint8_t *out) {
    read_clock_context(out, fixed_time());
    return RES_OK;
}
HLE_FORCE("_ZN2nn4time23StandardUserSystemClock3nowEv", "user clock → host time()", int64_t, h_time_now, void) {
    int64_t ft = fixed_time(); return ft >= 0 ? ft : time(NULL); }
HLE_FORCE("_ZN2nn4time23StandardUserSystemClock9to_time_tERKNSt3__16chrono10time_pointINS0_17SystemClockTraitsENS3_8durationIlNS2_5ratioILl1ELl1EEEEEEE",
          "the SDK implementation pairs with now(), taken over with it", int64_t, h_time_to_time_t, const int64_t *tp) { return *tp; }
// The network clock's now(), as the user clock's: the SDK's never calls GetCurrentTime, it reads the time service once its own initialized flag is set, which the host's Initialize
// take-over never sets, and returns 0 (1970) otherwise (Ocarina of Time's sdk+0x5d8490; its main imports it). Its to_time_t only reads the time point and needs nothing
HLE_FORCE("_ZN2nn4time26StandardNetworkSystemClock3nowEv", "network clock → host time(), as the user clock", int64_t, h_time_net_now, void) { return h_time_now(); }
// The network clock's context, as the user clock's (the snapshot's +0x20 carries the same). The SDK asks the time service, which the host never opens, and gets 0x74;
// AdjustableNetworkSystemClock::Adjust aborts on that (METAL GEAR SOLID: Peace Walker - Master Collection Version 1.3.1, SDK 19, sdk+0x42c514, PR #1875)
HLE_FORCE("_ZN2nn4time26StandardNetworkSystemClock21GetSystemClockContextEPNS0_18SystemClockContextE", "network clock context, as the user clock's (the host's clock is network-set)",
          Result, h_time_NetContext, uint8_t *out) { return h_time_GetContext(out); }
// The adjustable clocks (user and network) keep a copy of their standard clock's context in the SDK's detail::MonotonicSystemClock, which Adjust sets and the readers turn into a
// time through the time service's shared memory, which the host never maps: MonotonicSystemClock::IsAdjusted, GetCurrentTime and GetCurrentTimespec abort (diag::detail::AbortImpl)
// when it is not mapped. Every adjustable network reader asks IsAdjusted first; the adjustable user clock's now() reads GetCurrentTime. In SDK 5 (Layton's Mystery Journey KR 1.0.0,
// SDK 5.4, sdk+0x211a7c; Travis Strikes Again v0, SDK 5.3.0, sdk+0x2111fc), MonotonicSystemClock::SetSystemClockContext also calls IStaticService::CalculateMonotonicSystemClockBaseTimePoint
// through g_pStaticService, which is NULL because Initialize is taken over. On the host each adjustable clock is its standard clock in every reader, so Adjust is a no-op with no SDK copy to update
HLE_FORCE("_ZN2nn4time25AdjustableUserSystemClock6AdjustEv", "adjustable user clock follows the host clock directly; no SDK copy to update", void, h_time_AdjUserAdjust, void) {}
HLE_FORCE("_ZN2nn4time25AdjustableUserSystemClock3nowEv", "adjustable user clock now() → host time(), as the user clock", int64_t, h_time_adj_now, void) { return h_time_now(); }
HLE_FORCE("_ZN2nn4time25AdjustableUserSystemClock21GetSystemClockContextEPNS0_18SystemClockContextE", "adjustable user clock context, as the user clock's",
          Result, h_time_AdjContext, uint8_t *out) { return h_time_GetContext(out); }
HLE_FORCE("_ZN2nn4time28AdjustableNetworkSystemClock6AdjustEv", "adjustable network clock follows the host clock directly; no SDK copy to update", void, h_time_AdjNetAdjust, void) {}
HLE_FORCE("_ZN2nn4time28AdjustableNetworkSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", "adjustable network clock → host time(), as the network clock", Result, h_time_AdjNetNow, int64_t *out) { return h_time_NetNow(out); }
HLE_FORCE("_ZN2nn4time28AdjustableNetworkSystemClock3nowEv", "adjustable network clock now() → host time(), as the network clock", int64_t, h_time_adj_net_now, void) { return h_time_now(); }
HLE_FORCE("_ZN2nn4time28AdjustableNetworkSystemClock21GetSystemClockContextEPNS0_18SystemClockContextE", "adjustable network clock context, as the network clock's",
          Result, h_time_AdjNetContext, uint8_t *out) { return h_time_GetContext(out); }
// The C library's real-time getters over the network clocks (SDK 17): the standard one reads the time service's shared memory (0x74 without it), the adjustable one its MonotonicSystemClock
HLE_FORCE("_ZN2nn4time44GetStandardNetworkSystemClockCurrentTimespecEP8timespec", "real time from the network clock → host real time, as the user clock", int, h_time_NetTimespec, int64_t *ts) { return h_time_timespec(ts); }
HLE_FORCE("_ZN2nn4time46GetAdjustableNetworkSystemClockCurrentTimespecEP8timespec", "real time from the adjustable network clock → host real time, as the user clock", int, h_time_AdjNetTimespec, int64_t *ts) { return h_time_timespec(ts); }
HLE_FORCE("_ZN2nn4time14ToCalendarTimeEPNS0_12CalendarTimeEPNS0_22CalendarAdditionalInfoERKNS0_9PosixTimeE",
          "time zone rules of the time service; uses the host localtime_r instead", Result, h_time_ToCalendarTime, CalendarTime *ct, CalendarAdditionalInfo *ai, const int64_t *pt) {
    time_t t = *pt; struct tm tm; localtime_r(&t, &tm);
    static int once; if (!once++) LOG("ToCalendarTime: first conversion %lld → %04d-%02d-%02d %02d:%02d (time zone %s, offset %ld s)", (long long)t, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_zone ? tm.tm_zone : "?", (long)tm.tm_gmtoff);
    if (ct) *ct = (CalendarTime){(int16_t)(tm.tm_year + 1900), (int8_t)(tm.tm_mon + 1), (int8_t)tm.tm_mday, (int8_t)tm.tm_hour, (int8_t)tm.tm_min, (int8_t)tm.tm_sec, 0};
    if (ai) { memset(ai, 0, sizeof *ai); ai->wday = tm.tm_wday; ai->yday = tm.tm_yday; strlcpy(ai->tzname, tm.tm_zone ? tm.tm_zone : "UTC", sizeof ai->tzname);
              ai->dst = tm.tm_isdst > 0; ai->offset = (int32_t)tm.tm_gmtoff; }
    return RES_OK;
}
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
// Whether the network clock's last sync is recent enough (the service compares the steady time point of its context with now). The host does not know when its clock last synced,
// so it never claims it: the answer a Switch gives when its last sync is old
HLE_FORCE("_ZN2nn4time26StandardNetworkSystemClock20IsAccuracySufficientEv", "network clock accuracy (time service): the host does not know its last sync, never sufficient", unsigned, h_time_NetAccurate, void) { return (unsigned)dm_online_enabled(); }
// Clock snapshot (Tears of the Kingdom: CreateWithStandardSystemClock asks the time service, which the host never opens → abort in sm::Initialize). 0xD0 bytes, laid out
// as Ryujinx lays out the service's ClockSnapshot and as this SDK's constructor clears it (its last store is the byte at +0xcd): +0x00 user clock context {offset,
// steady time point}, +0x20 network clock context, +0x40 user time, +0x48 network time, +0x50 / +0x58 user / network calendar, +0x60 / +0x78 their additional info,
// +0x90 steady time point, +0xa8 location name (0x24), +0xcc automatic correction, +0xcd type. A steady time point is {int64 seconds, 16-byte source ID} (h_time_SteadyNow).
// The network fields are the user clock's, as the network clock is (h_time_NetNow): a Switch fills them whenever its network clock reads. Two host snapshots share their steady clock's
// source ID, so CalculateSpanBetween (below) takes their steady time points; one made on a Switch (a save brought over) has another, and the span comes from the network times
HLE_FORCE("_ZN2nn4time13ClockSnapshot29CreateWithStandardSystemClockEPS1_", "snapshot from the time service; the host fills it on the spot (network clock = user clock)", Result, h_time_Snapshot, uint8_t *s) {
    memset(s, 0, 0xd0);
    int64_t fixed = fixed_time();
    TimeSample sample = read_clock_context(s, fixed);
    int64_t now = fixed >= 0 ? fixed : sample.wall_ns / ns_per_second;
    memcpy(s + 0x40, &now, 8);
    h_time_ToCalendarTime((CalendarTime *)(s + 0x50), (CalendarAdditionalInfo *)(s + 0x60), &now);
    memcpy(s + 0x20, s, 0x20); memcpy(s + 0x48, &now, 8); memcpy(s + 0x58, s + 0x50, 8); memcpy(s + 0x78, s + 0x60, 0x18);   // the network clock's context, time, calendar and its info
    write_steady_point(s + 0x90, sample.steady_ns / ns_per_second);
    device_location_name((char *)s + 0xa8);
    s[0xcd] = 1;   // The SDK passes type 1 for standard snapshots, 2 for adjustable snapshots; 0 is uninitialized.
    return RES_OK;
}
// The adjustable user clock already reads host time, so both snapshots share the fill path.
// Its SDK entry otherwise dereferences the time-service session, which the host never opens.
HLE_FORCE("_ZN2nn4time13ClockSnapshot31CreateWithAdjustableSystemClockEPS1_", "adjustable clock snapshot from host time; the host has no time service session", Result, h_time_AdjSnapshot, uint8_t *s) {
    h_time_Snapshot(s);
    s[0xcd] = 2;
    return RES_OK;
}
// Arithmetic on two snapshots: the SDK hands both to the time service (a call through its session, AbortImpl when there is none: STEINS;GATE RE:BOOT's and Tears of the Kingdom's SDK;
// Tears of the Kingdom imports both); the host computes what the service does (as Ryujinx's time service). TimeSpan is nanoseconds. CalculateSpanBetween returns bool, not a Result:
// true when the span was stored (SDK 12 to 20 end it with `cset w0, eq` on the service's result, Metroid Dread's sdk+0x3ab540, Tears of the Kingdom's sdk+0x440f60); a Result 0 read as false
// (Super Smash Bros. Ultimate's Spirit Board refilled at every visit, found by MacNativeGames)
static int64_t snap64(const uint8_t *s, int off) { int64_t v; memcpy(&v, s + off, 8); return v; }
static int same_source(const uint8_t *a, const uint8_t *b, int tp) { return !memcmp(a + tp + 8, b + tp + 8, 16); }   // the source IDs of the steady time points at +tp
HLE_FORCE("_ZN2nn4time20CalculateSpanBetweenEPNS_8TimeSpanERKNS0_13ClockSnapshotES5_", "span between two snapshots (time service): their steady time points, else their network times",
          unsigned, h_time_SpanBetween, int64_t *out, const uint8_t *a, const uint8_t *b) {
    int64_t s;
    if (same_source(a, b, 0x90)) s = snap64(b, 0x90) - snap64(a, 0x90);
    else if (snap64(a, 0x48) && snap64(b, 0x48)) s = snap64(b, 0x48) - snap64(a, 0x48);
    else return 0;   // no common clock: the service answers "not found", *out untouched (as the SDK leaves it)
    *out = s * 1000000000; return 1;
}
// How far the user moved the user clock between two snapshots (asked at Pokémon: Let's Go's first save, PR #36): the change of the user clock offset, 0 when the two contexts' steady
// sources differ or both snapshots have automatic correction on. The snapshots carry h_time_GetContext's context, renewed when the host clock is set, so that shows up here
HLE_FORCE("_ZN2nn4time48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_", "user clock change between two snapshots (time service): from their user clock offsets",
          int64_t, h_time_UserDiff, const uint8_t *a, const uint8_t *b) {
    if (!same_source(a, b, 0x08) || (a[0xcc] && b[0xcc])) return 0;
    return (snap64(b, 0x00) - snap64(a, 0x00)) * 1000000000;
}
// A periodic benefit (Tetris 99 2.5.0's daily reward, asked right after its first save at the title): the public entry aborts unless g_pStaticService, the time service session that
// Initialize opens, is set (OnAssertionFailure from sdk+0x375b84 on its SDK 6.4 sdk), and the host's Initialize take-over opens none. Past that check it only tail-calls detail:: with the
// same arguments (SDK 6.5 and 20.5). detail:: compares the snapshots' fields (CalculateSpanBetween and the user clock difference above) and asks the service two things, both taken over below:
// when the context's snapshot and this one differ in automatic correction, when automatic correction was last switched; when they differ in location name, the device's location and when it was set
HLE_FORCE("_ZN2nn4time39ClaimPeriodicBenefitWithUserSystemClockEPNS0_27PeriodicBenefitClaimContextERKNS0_13ClockSnapshotERKNS_8TimeSpanES8_PKNS0_25CheckCalendarTimeCallbackE",
          "periodic benefit claim (time service session check); the SDK's detail implementation compares the snapshots", uint64_t, h_time_ClaimBenefit,
          void *ctx, const uint8_t *snap, const int64_t *max_penalty, const int64_t *acceptable, const void *callback) {
    static uint64_t (*impl)(void *, const uint8_t *, const int64_t *, const int64_t *, const void *);
    if (!impl && !(impl = guest_sym("_ZN2nn4time6detail39ClaimPeriodicBenefitWithUserSystemClockEPNS0_27PeriodicBenefitClaimContextERKNS0_13ClockSnapshotERKNS_8TimeSpanES9_PKNS0_25CheckCalendarTimeCallbackE")))
        die("time: the sdk has ClaimPeriodicBenefitWithUserSystemClock but not its detail:: implementation");
    uint64_t r = impl(ctx, snap, max_penalty, acceptable, callback);
    LOG("time: periodic benefit claim → %u", (unsigned)r);
    return r;
}
// The two service questions of the claim above (each through g_pStaticService in the SDK, which the host never sets). A saved claim context from a Switch in another zone, one saved
// before the host answered IANA names (a zone abbreviation such as JST), one with automatic correction on, or one from a Mac whose time zone changed reaches them. The host knows neither moment, so the time point comes back cleared: its source ID matches
// no snapshot's, and the claim then uses only the snapshots (it takes the time point only when its source ID is the current snapshot's steady clock's, SDK 6.5's detail:: +0x2e8 and +0x3b0)
HLE_FORCE("_ZN2nn4time6detail56GetStandardUserSystemClockAutomaticCorrectionUpdatedTimeEPNS0_20SteadyClockTimePointE",
          "when automatic correction was last switched (time service); not known on the host: a time point of no clock", Result, h_time_AutoCorrUpdated, uint8_t *tp) {
    memset(tp, 0, 0x18); return RES_OK;
}
HLE_FORCE("_ZN2nn4time6detail35GetDeviceLocationNameAndUpdatedTimeEPNS0_12LocationNameEPNS0_20SteadyClockTimePointE",
          "device location and when it was set (time service): the host's zone (IANA name), as in its snapshots, and a time point of no clock", Result, h_time_LocUpdated, char *name, uint8_t *tp) {
    device_location_name(name);
    memset(tp, 0, 0x18); return RES_OK;
}
// The reverse: local calendar → absolute seconds (13 Sentinels). Around a daylight-saving switch one local time maps to 0 or 2 absolute seconds; the host's mktime gives one
HLE_FORCE("_ZN2nn4time11ToPosixTimeEPiPNS0_9PosixTimeEiRKNS0_12CalendarTimeE",
          "time zone rules of the time service; uses the host mktime instead", Result, h_time_ToPosixTime, int *count, int64_t *out, int n, const CalendarTime *ct) {
    struct tm tm = {.tm_year = ct->year - 1900, .tm_mon = ct->month - 1, .tm_mday = ct->day, .tm_hour = ct->hour, .tm_min = ct->minute, .tm_sec = ct->second, .tm_isdst = -1};
    time_t t = mktime(&tm);
    if (count) *count = n > 0;
    if (n > 0 && out) out[0] = (int64_t)t;
    return RES_OK;
}
// With an explicit time zone rule (Pokémon Legends: Z-A, SDK 19), from LoadTimeZoneRule above
HLE_FORCE("_ZN2nn4time11ToPosixTimeEPiPNS0_9PosixTimeEiRKNS0_12CalendarTimeERKNS0_12TimeZoneRuleE", "conversion with an explicit time zone rule (LoadTimeZoneRule above)",
          Result, h_time_ToPosixTimeRule, int *count, int64_t *out, int n, const CalendarTime *ct, const void *rule) {
    int found = rule_posix(out, out ? n : 0, ct, rule);
    if (found < 0) return h_time_ToPosixTime(count, out, n, ct);
    if (count) *count = found;
    return RES_OK;
}
// UTC calendar → absolute seconds (Super Mario Odyssey); no time zone involved, the host's timegm
HLE_FORCE("_ZN2nn4time18ToPosixTimeFromUtcERKNS0_12CalendarTimeE", "UTC calendar → absolute seconds; host timegm", int64_t, h_time_ToPosixUtc, const CalendarTime *ct) {
    struct tm tm = {.tm_year = ct->year - 1900, .tm_mon = ct->month - 1, .tm_mday = ct->day, .tm_hour = ct->hour, .tm_min = ct->minute, .tm_sec = ct->second};
    return (int64_t)timegm(&tm);
}
// The C library's localtime / localtime_r / mktime are not taken over: on a Switch they are UTC. The SDK's musl time zone helper (__secs_to_zone) is a fixed stub, offset 0, no DST, name "UTC",
// in every sdk checked from SDK 3.5.0 to 22.2.10, so its mktime(gmtime_r(t)) == t. Local time on a Switch comes only from nn::time (ToCalendarTime / ToPosixTime above, in the host's zone).
// The host once forced them onto its own local-time functions: Hades II then read its save times' UTC struct tm as local time and showed them shifted by the host's offset (issue #2784)

// ---------- time:u, for clients that open the service themselves: the functions above, as its commands (https://switchbrew.org/wiki/PSC_services#time:u) ----------
enum { TIME_DENIED = SF_R(116, 1), TIME_OTHER_CLOCK = SF_R(116, 102), TIME_NOT_FOUND = SF_R(116, 200), TIME_NO_ZONE = SF_R(116, 989) };
static Result time_now(sf_req *r) { int64_t now = h_time_now(); return put(r, &now, sizeof now); }
static Result time_context(sf_req *r) { uint8_t context[0x20]; read_clock_context(context, fixed_time()); return put(r, context, sizeof context); }
SF_IFACE(time_clock, "time:clock", CALL(0, time_now), FAILS(1, 1, TIME_DENIED), CALL(2, time_context), FAILS(3, 3, TIME_DENIED), NEVER(4));

static Result time_steady(sf_req *r) { uint8_t point[0x18]; h_time_SteadyNow(point); return put(r, point, sizeof point); }
static Result time_rtc(sf_req *r) { return put_u64(r, (uint64_t)time(NULL)); }
static Result time_zero(sf_req *r) { return put_u64(r, 0); }
SF_IFACE(time_steady_clock, "time:steady", CALL(0, time_steady), CALL(2, time_zero), FAILS(3, 3, TIME_DENIED), CALL(100, time_rtc), OKS(101, 102), CALL(200, time_zero), FAILS(201, 201, TIME_DENIED));

static Result time_zone_name(sf_req *r) {   // alone, or with when it was set: a time point of no clock, as h_time_LocUpdated
    struct { char name[LOCATION_NAME_SIZE]; uint32_t pad; uint8_t point[0x18]; } out = {0};
    device_location_name(out.name);
    return put(r, &out, r->cmd ? sizeof out : LOCATION_NAME_SIZE);
}
static Result time_zone_count(sf_req *r) { return put_u32(r, (uint32_t)h_time_LocCount()); }
static Result time_zone_list(sf_req *r) {
    int32_t first, count = 0;
    args(r, &first, sizeof first);
    sf_span to = sf_out(r, 0);
    if (to.size) { dm_guest_write_prepare(to.p, to.size); h_time_LocList(&count, to.p, (int)(to.size / LOCATION_NAME_SIZE), first < 0 ? 0 : first); }
    return put_u32(r, (uint32_t)count);
}
static Result time_zone_version(sf_req *r) { char version[16]; h_time_TzVersion(version); return put(r, version, sizeof version); }
static Result time_zone_rule(sf_req *r) {
    char name[LOCATION_NAME_SIZE];
    args(r, name, sizeof name);
    sf_span to = sf_out(r, 0);
    if (to.size < sizeof(tz_rule)) return SF_R(10, 235);
    dm_guest_write_prepare(to.p, to.size);
    return load_rule((tz_rule *)(void *)to.p, name) ? RES_OK : TIME_NO_ZONE;
}
static const tz_rule *time_rule_of(const sf_req *r) { sf_span rule = sf_in(r, 0); return rule.size >= sizeof(tz_rule) ? (const tz_rule *)(void *)rule.p : NULL; }
static Result time_to_calendar(sf_req *r) {
    struct { CalendarTime calendar; CalendarAdditionalInfo info; } out = {0};
    int64_t at;
    args(r, &at, sizeof at);
    if (r->cmd == 100 && !rule_calendar(&out.calendar, &out.info, at, time_rule_of(r))) return TIME_NOT_FOUND;
    if (r->cmd == 101) h_time_ToCalendarTime(&out.calendar, &out.info, &at);
    return put(r, &out, sizeof out);
}
static Result time_to_posix(sf_req *r) {
    CalendarTime calendar;
    args(r, &calendar, sizeof calendar);
    int64_t found[2] = {0};
    int count = 0;
    if (r->cmd == 202) h_time_ToPosixTime(&count, found, 2, &calendar);
    else if ((count = rule_posix(found, 2, &calendar, time_rule_of(r))) < 0) return TIME_NOT_FOUND;
    sf_span to = sf_out(r, 0);
    if ((size_t)count > to.size / 8) count = (int)(to.size / 8);
    if (to.size) sf_fill(to, found, (size_t)count * 8);
    return put_u32(r, (uint32_t)count);
}
SF_IFACE(time_zone, "time:zone",
    CALL(0, time_zone_name), FAILS(1, 1, TIME_DENIED), CALL(2, time_zone_count), CALL(3, time_zone_list), CALL(4, time_zone_rule), CALL(5, time_zone_version), CALL(6, time_zone_name),
    FAILS(7, 8, TIME_DENIED), NEVER(20), CALL(100, time_to_calendar), CALL(101, time_to_calendar), CALL(201, time_to_posix), CALL(202, time_to_posix));

// The service's shared memory (6.0.0+), which clients read instead of asking: each value behind a counter that says which of its two copies is current. The steady clock's holds what to add
// to the system counter; both clocks' contexts are the user clock's
enum { TIME_SHMEM_SIZE = 0x1000 };
static Result time_memory(sf_req *r) {
    static uint8_t bytes[TIME_SHMEM_SIZE];
    static const hle_readonly_shmem memory = {bytes, sizeof bytes};
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    uint8_t context[0x20], point[0x18];
    pthread_mutex_lock(&lock);
    read_clock_context(context, fixed_time());
    write_steady_point(point, 0);
    int64_t offset = host_steady_ns() - (int64_t)guest_ns();
    for (int copy = 0; copy < 2; copy++) {
        memcpy(bytes + 0x08 + copy * 0x18, &offset, 8);
        memcpy(bytes + 0x10 + copy * 0x18, point + 8, 16);
        memcpy(bytes + 0x40 + copy * 0x20, context, sizeof context);
        memcpy(bytes + 0x88 + copy * 0x20, context, sizeof context);
        memcpy(bytes + 0xd8 + copy * 0x28, &offset, 8);   // the continuous adjustment: this offset, and no change of rate
    }
    pthread_mutex_unlock(&lock);
    return (r->out_copy = hle_new_readonly_shmem(&memory)) ? RES_OK : SF_R(1, 105);
}
static Result time_correction_point(sf_req *r) { uint8_t point[0x18]; h_time_AutoCorrUpdated(point); return put(r, point, sizeof point); }
static Result time_first_year(sf_req *r) { return put_u32(r, (uint32_t)h_time_InitialYear()); }
static Result time_accurate(sf_req *r) { return put_u32(r, h_time_NetAccurate()); }
static Result time_monotonic_base(sf_req *r) {   // what to add to the time since the start to get the context's clock
    uint8_t context[0x20], point[0x18];
    args(r, context, sizeof context);
    h_time_SteadyNow(point);
    if (memcmp(context + 0x10, point + 8, 16)) return TIME_OTHER_CLOCK;
    return put_u64(r, (uint64_t)(snap64(context, 0) + snap64(point, 0) - (int64_t)(guest_ns() / 1000000000)));
}
static Result time_snapshot(sf_req *r) {   // {type}, and for 401 the user and network clocks' contexts
    struct { uint8_t type, pad[7]; uint8_t contexts[0x40]; } in;
    uint8_t snapshot[0xd0];
    args(r, &in, sizeof in);
    h_time_Snapshot(snapshot);
    snapshot[0xcd] = in.type;
    if (r->cmd == 401) for (int k = 0; k < 2; k++) {
        const uint8_t *context = in.contexts + 0x20 * k;
        if (memcmp(context + 0x10, snapshot + 0x98, 16)) { if (!k) return TIME_OTHER_CLOCK; continue; }
        int64_t at = snap64(context, 0) + snap64(snapshot, 0x90);
        memcpy(snapshot + 0x20 * k, context, 0x20);
        memcpy(snapshot + 0x40 + 8 * k, &at, 8);
        h_time_ToCalendarTime((CalendarTime *)(void *)(snapshot + 0x50 + 8 * k), (CalendarAdditionalInfo *)(void *)(snapshot + 0x60 + 0x18 * k), &at);
    }
    return sf_fill(sf_out(r, 0), snapshot, sizeof snapshot);
}
static Result time_between(sf_req *r) {
    sf_span a = sf_in(r, 0), b = sf_in(r, 1);
    int64_t span;
    if (a.size < 0xd0 || b.size < 0xd0) return SF_R(10, 235);
    if (r->cmd == 500) span = h_time_UserDiff(a.p, b.p);
    else if (!h_time_SpanBetween(&span, a.p, b.p)) return TIME_NOT_FOUND;
    return put(r, &span, sizeof span);
}
SF_IFACE(time_service, "time:u",
    OBJECT_RANGE(0, 1, time_clock), OBJECT(2, time_steady_clock), OBJECT(3, time_zone), OBJECT_RANGE(4, 5, time_clock), CALL(20, time_memory), NEVER(30), NEVER(31), FAILS(50, 50, TIME_DENIED),
    CALL(51, time_rtc), OK(100), FAILS(101, 101, TIME_DENIED), CALL(102, time_first_year), CALL(200, time_accurate), CALL(201, time_correction_point), CALL(300, time_monotonic_base),
    CALL(400, time_snapshot), CALL(401, time_snapshot), CALL(500, time_between), CALL(501, time_between));
SF_TABLE_SERVICE("time:u", time_service);
