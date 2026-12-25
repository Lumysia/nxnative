// Mii core data (hle_mii.c includes it where its own statics are in scope)
// CoreData holds no create ID: the Mii made from it gets a fresh one
HLE_FORCE("_ZN2nn3mii25ConvertCoreDataToCharInfoEPNS0_8CharInfoERKNS0_8CoreDataE", "mii:u service; unpack a CoreData", Result, h_mii_CoreToInfo, mii_charinfo *out, const uint8_t *core) {
    mii_charinfo fresh; mii_default(&fresh, 0, -1);
    mii_from_core(out, core); memcpy(out->create_id, fresh.create_id, sizeof out->create_id); return RES_OK;
}
HLE_FORCE("_ZN2nn3mii25ConvertCharInfoToCoreDataEPNS0_8CoreDataERKNS0_8CharInfoE", "mii:u service; pack a CharInfo", Result, h_mii_InfoToCore, uint8_t *out, const mii_charinfo *info) { mii_to_core(out, info); return RES_OK; }

// mii:u itself, for a Mii library linked into the game. Command IDs: https://switchbrew.org/wiki/Shared_Database_services. Editing the database belongs to the Mii applet
static int mii_in(const sf_req *r, size_t at) { int v = 0; if (at + sizeof v <= r->in_len) memcpy(&v, r->in + at, sizeof v); return v; }
static const mii_charinfo *mii_in_info(const sf_req *r) { return r->in_len >= sizeof(mii_charinfo) ? (const mii_charinfo *)r->in : NULL; }
static Result mii_updated(sf_req *r) { return put_u32(r, (uint32_t)h_mii_Updated(NULL, mii_in(r, 0))); }
static Result mii_full(sf_req *r) { return put_u32(r, (uint32_t)h_mii_Full(NULL)); }
static Result mii_count(sf_req *r) { mii_db_once(); return put_u32(r, (uint32_t)h_mii_Count(NULL, mii_in(r, 0))); }
static Result mii_list(sf_req *r) {
    size_t stride = r->cmd == 3 ? sizeof(mii_charinfo) + 4 : sizeof(mii_charinfo);
    if (!r->nb) return MII_RES_INVALID;
    mii_db_once(); dm_guest_write_prepare(r->b[0].p, r->b[0].size);
    return put_u32(r, (uint32_t)mii_get(r->b[0].p, (int)(r->b[0].size / stride), mii_in(r, 0), stride));
}
static Result mii_latest(sf_req *r) {
    if (!mii_in_info(r)) return MII_RES_INVALID;
    mii_charinfo c = *mii_in_info(r);
    Result res = h_mii_Latest(NULL, &c, mii_in(r, sizeof c)); return res ? res : put(r, &c, sizeof c);
}
static Result mii_random(sf_req *r) { mii_charinfo c; int desc[3] = {mii_in(r, 0), mii_in(r, 4), mii_in(r, 8)}; h_mii_Random(NULL, &c, desc); return put(r, &c, sizeof c); }
static Result mii_built_in(sf_req *r) { mii_charinfo c; h_mii_Default(NULL, &c, mii_in(r, 0)); return put(r, &c, sizeof c); }
static Result mii_index(sf_req *r) { int i; mii_db_once(); Result res = h_mii_Index(NULL, &i, mii_in_info(r)); return res ? res : put_u32(r, (uint32_t)i); }
static Result mii_unpack(sf_req *r) { mii_charinfo c; if (r->in_len < MII_CORE) return MII_RES_INVALID; h_mii_CoreToInfo(&c, r->in); return put(r, &c, sizeof c); }
static Result mii_pack(sf_req *r) { uint8_t core[MII_CORE]; if (!mii_in_info(r)) return MII_RES_INVALID; mii_to_core(core, mii_in_info(r)); return put(r, core, sizeof core); }
SF_IFACE(mii_database, "mii:db",
    CALL(0, mii_updated), CALL(1, mii_full), CALL(2, mii_count), CALL(3, mii_list), CALL(4, mii_list), CALL(5, mii_latest), CALL(6, mii_random), CALL(7, mii_built_in), FAILS(8, 14, MII_RES_DENIED),
    FAILS(15, 19, MII_RES_TEST_MODE), FAILS(20, 20, MII_RES_DENIED), CALL(21, mii_index), OK(22), CALL(24, mii_unpack), CALL(25, mii_pack));
SF_IFACE(mii_service, "mii:u", OBJECT(0, mii_database));
SF_TABLE_SERVICE("mii:u", mii_service);
// miiimg, the pictures of Miis kept by the Mii editor (Switchbrew "Shared Database services"): none, and only the system adds or deletes one
SF_IFACE(mii_pictures, "miiimg", OK(0), OKS(10, 11), CALL(12, one), OK(13), FAILS(14, 15, MII_RES_INVALID), FAILS(16, 104, MII_RES_DENIED));
SF_TABLE_SERVICE("miiimg", mii_pictures);
