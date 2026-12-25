// Time zone names (hle_time.c includes it where its own statics are in scope)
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
