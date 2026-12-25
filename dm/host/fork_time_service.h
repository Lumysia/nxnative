// time:u by name (hle_time.c includes it where its own statics are in scope)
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
