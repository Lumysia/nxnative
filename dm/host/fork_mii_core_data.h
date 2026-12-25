// Mii core data (hle_mii.c includes it where its own statics are in scope)
// Where CoreData's words keep each CharInfo field
#define M(field, word, at, len) {offsetof(mii_charinfo, field), word, at, len}
static const struct { uint8_t field, word, at, len; } k_mii_bits[] = {
    M(hair_type, 0, 0, 8), M(height, 0, 8, 7), M(mole_type, 0, 15, 1), M(build, 0, 16, 7), M(hair_flip, 0, 23, 1), M(hair_color, 0, 24, 7), M(type, 0, 31, 1),
    M(eye_color, 1, 0, 7), M(gender, 1, 7, 1), M(eyebrow_color, 1, 8, 7), M(mouth_color, 1, 16, 7), M(beard_color, 1, 24, 7), M(glass_color, 2, 0, 7), M(eye_type, 2, 8, 6),
    M(region_move, 2, 14, 2), M(mouth_type, 2, 16, 6), M(font_region, 2, 22, 2), M(eye_y, 2, 24, 5), M(glass_scale, 2, 29, 3), M(eyebrow_type, 3, 0, 5),
    M(mustache_type, 3, 5, 3), M(nose_type, 3, 8, 5), M(beard_type, 3, 13, 3), M(nose_y, 3, 16, 5), M(mouth_aspect, 3, 21, 3), M(mouth_y, 3, 24, 5),
    M(eyebrow_aspect, 3, 29, 3), M(mustache_y, 4, 0, 5), M(eye_rotate, 4, 5, 3), M(glass_y, 4, 8, 5), M(eye_aspect, 4, 13, 3), M(mole_x, 4, 16, 5), M(eye_scale, 4, 21, 3),
    M(mole_y, 4, 24, 5), M(glass_type, 5, 0, 5), M(favorite_color, 5, 8, 4), M(faceline_type, 5, 12, 4), M(faceline_color, 5, 16, 4), M(faceline_wrinkle, 5, 20, 4),
    M(faceline_make, 5, 24, 4), M(eye_x, 5, 28, 4), M(eyebrow_scale, 6, 0, 4), M(eyebrow_rotate, 6, 4, 4), M(eyebrow_x, 6, 8, 4), M(eyebrow_y, 6, 12, 4),
    M(nose_scale, 6, 16, 4), M(mouth_scale, 6, 20, 4), M(mustache_scale, 6, 24, 4), M(mole_scale, 6, 28, 4),
};
#undef M
enum { MII_CORE = 0x30, MII_CORE_NAME = 0x1c, MII_EYEBROW_Y = 3 };
static void mii_from_core(mii_charinfo *c, const uint8_t *core) {   // StoreData starts with the CoreData; the create ID after it stays zero
    uint8_t store[MII_CORE + 16] = {0};
    memcpy(store, core, MII_CORE);
    mii_from_store(c, store);
}
static void mii_to_core(uint8_t *core, const mii_charinfo *info) {
    mii_charinfo c = *info;
    uint32_t words[7] = {0};
    c.eyebrow_y -= MII_EYEBROW_Y;
    for (size_t i = 0; i < sizeof k_mii_bits / sizeof *k_mii_bits; i++)
        words[k_mii_bits[i].word] |= (((uint8_t *)&c)[k_mii_bits[i].field] & ((1u << k_mii_bits[i].len) - 1)) << k_mii_bits[i].at;
    memcpy(core, words, sizeof words); memcpy(core + MII_CORE_NAME, c.nickname, 20);
}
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
