// aoc:u by name (hle_misc.c includes it where its own statics are in scope)
// aoc:u, for clients that open the service themselves: the same list, no shop (https://switchbrew.org/wiki/NS_services#aoc:u)
static Result aoc_sv_count(sf_req *r) { return put_u32(r, (uint32_t)h_aoc_Count()); }
static Result aoc_sv_list(sf_req *r) {   // {first, count, process ID}
    int32_t in[2];
    args(r, in, sizeof in);
    sf_span to = sf_out(r, 0);
    int max = (int)(to.size / 4 < 0x7fffffff ? to.size / 4 : 0x7fffffff);
    if (to.size) dm_guest_write_prepare(to.p, to.size);
    return put_u32(r, (uint32_t)h_aoc_List((int *)(void *)to.p, in[0], in[1] < max ? in[1] : max));
}
static Result aoc_sv_base(sf_req *r) {   // the content after the program's own IDs, as the control data of nearly every title has it
    const char *id = getenv("DM_PROGRAM_ID");
    return put_u64(r, ((id ? strtoull(id, NULL, 16) : DM_GAME_PROGRAM_ID) & ~UINT64_C(0xfff)) + 0x1000);
}
SF_IFACE(aoc_purchases, "aoc:purchase", OKS(0, 1), NEVER(2), FAILS(3, 4, SF_R(164, 400)));
SF_IFACE(aoc_contents, "aoc:contents", FAILS(0, 1, SF_R(164, 56)));   // no internet connection, as nn::ec's requests
SF_IFACE(aoc_service, "aoc:u",
    CALL(0, aoc_sv_count), CALL(1, aoc_sv_list), CALL(2, aoc_sv_count), CALL(3, aoc_sv_list), CALL(4, aoc_sv_base), CALL(5, aoc_sv_base), OKS(6, 7), NEVER(8), OK(9), NEVER(10), OKS(11, 13), OK(50),
    OBJECT_RANGE(100, 101, aoc_purchases), OBJECT(110, aoc_contents), OK(200), OK(302));
SF_TABLE_SERVICE("aoc:u", aoc_service);
