// The services an application may open (the names in its NPDM service access list), for a client that reaches them through nn::sf::hipc: a library linked into the game itself, or a
// function of the SDK the host does not take over, which then runs as shipped. Command IDs: https://switchbrew.org/wiki/Services_API; behaviour of the answers after Ryujinx
// (Ryubing, src/Ryujinx.Horizon, MIT, Copyright (c) Ryujinx Team and Contributors).
// Every answer is what a console without Nintendo's servers gives: lists are empty, events do not fire, what needs the servers fails as "no internet connection", and what a console
// refuses an application is refused.
#include "hle.h"
#include "account_users.h"
#include "online.h"
#include "sf_table.h"
#include <stdlib.h>
#include <time.h>

enum {
    NO_INTERNET = SF_R(110, 300),
    FS_PERMISSION_DENIED = SF_R(2, 6400),
    BCAT_NOT_FOUND = SF_R(122, 2),
    BCAT_NOT_OPENED = SF_R(122, 7),
    BCAT_PERMISSION_DENIED = SF_R(122, 90),
    FRIENDS_QUEUE_EMPTY = SF_R(121, 15),
    NFC_DEVICE_NOT_FOUND = SF_R(115, 64),
    PREPO_PERMISSION_DENIED = SF_R(129, 90),
    CAPS_FILE_NOT_FOUND = SF_R(206, 23),
};

static Result write_out(sf_req *r, const void *data, size_t size) {
    uint8_t *p = r->nc ? r->c[0].p : r->nb ? r->b[0].p : NULL;
    size_t room = r->nc ? r->c[0].size : r->nb ? r->b[0].size : 0;
    if (!p) return SF_R(10, 235);   // sf cmif ResultInvalidOutRawSize's family: the client sent no buffer
    dm_guest_write_prepare(p, room);
    memset(p, 0, room);
    memcpy(p, data, size < room ? size : room);
    return RES_OK;
}
// friend:u. The friend list is the host's: empty, and there only with an identity in a room, as nn::friends answers (hle_friends.c)
static Result friend_online(sf_req *r) { (void)r; return dm_account_identity() ? RES_OK : NO_INTERNET; }
static Result friend_listed(sf_req *r) { return put_u32(r, dm_account_identity() != 0); }
static Result friend_session(sf_req *r) { (void)r; return dm_online_enabled() ? RES_OK : NO_INTERNET; }
SF_IFACE(friend_service, "friend",
    CALL(0, finished), OK(1), OKS(10100, 10101), FAILS(10102, 10111, NO_INTERNET), CALL(10120, friend_listed), CALL(10121, friend_online), FAILS(10200, 10211, NO_INTERNET), OK(10400),
    CALL(10420, friend_listed), CALL(10421, friend_online), FAILS(10500, 10503, NO_INTERNET), CALL(10600, friend_session), CALL(10601, friend_session), OK(10610),
    FAILS(10700, 10701, NO_INTERNET), CALL(10702, friend_session), OKS(11000, 11001));
SF_IFACE(friend_notifications, "friend:n", NEVER(0), OK(1), FAILS(2, 2, FRIENDS_QUEUE_EMPTY));
SF_IFACE(friend_creator, "friend:u", OBJECT(0, friend_service), OBJECT(1, friend_notifications));
SF_TABLE_SERVICE("friend:u", friend_creator);

// bcat:u
static Result bcat_progress(sf_req *r) {   // DeliveryCacheProgressImpl: a status, then a result; the sync ended without the servers
    uint32_t progress[2] = {9, NO_INTERNET};
    return write_out(r, progress, sizeof progress);
}
SF_IFACE(bcat_sync, "bcat:p", CALL(0, finished), CALL(1, bcat_progress));
SF_IFACE(bcat_event, "bcat:e", NEVER(0));
SF_IFACE(bcat_service, "bcat",
    OBJECT(10100, bcat_sync), OBJECT(10101, bcat_sync), OK(10200), FAILS(20100, 20101, BCAT_PERMISSION_DENIED), OBJECT(20300, bcat_event), OBJECT(20301, bcat_event),
    FAILS(20400, 20500, BCAT_PERMISSION_DENIED), OK(30100), FAILS(30101, 90301, BCAT_PERMISSION_DENIED));
SF_IFACE(bcat_file, "bcat:f", FAILS(0, 0, BCAT_NOT_FOUND), FAILS(1, 3, BCAT_NOT_OPENED));
SF_IFACE(bcat_directory, "bcat:d", FAILS(0, 0, BCAT_NOT_FOUND), FAILS(1, 2, BCAT_NOT_OPENED));
SF_IFACE(bcat_storage, "bcat:c", OBJECT(0, bcat_file), OBJECT(1, bcat_directory), OK(10));
SF_IFACE(bcat_creator, "bcat:u", OBJECT(0, bcat_service), OBJECT(1, bcat_storage), OBJECT(2, bcat_storage), OBJECT(3, bcat_sync), OBJECT(4, bcat_sync));
SF_TABLE_SERVICE("bcat:u", bcat_creator);

// Reports: taken and not sent
SF_IFACE(prepo_service, "prepo:u", OKS(10100, 10501), FAILS(20100, 90300, PREPO_PERMISSION_DENIED));
SF_TABLE_SERVICE("prepo:u", prepo_service);
SF_IFACE(srepo_service, "srepo:u", OKS(10100, 12010));
SF_TABLE_SERVICE("srepo:u", srepo_service);
SF_IFACE(mission_service, "mnpp:app", OKS(0, 1));
SF_TABLE_SERVICE("mnpp:app", mission_service);
SF_IFACE(error_context, "ectx:c", OK(0));
static Result error_registrar(sf_req *r) {
    r->out_move = sf_session(error_context.name, sf_table_answer, (void *)(uintptr_t)&error_context, NULL);
    return put_u32(r, 1);
}
SF_IFACE(error_writer, "ectx:aw", CALL(0, error_registrar), OK(1));
SF_TABLE_SERVICE("ectx:aw", error_writer);

// notif:a schedules no alarm: a registration gets ID 0 and the list stays empty. The SDK's client aborts on any failure
SF_IFACE(alarm_service, "notif:a", OKS(500, 540), OK(1000));
SF_TABLE_SERVICE("notif:a", alarm_service);

// olsc:u: no save data is backed up, for any user, and what needs the servers says so
SF_IFACE(backup_request, "olsc:req", FAILS(0, 0, NO_INTERNET), OK(1), CALL(2, one), CALL(3, finished));
SF_IFACE(backup_service, "olsc:u", OK(0), OBJECT(10, backup_request), OKS(13, 18), OBJECT_RANGE(19, 27, backup_request));
SF_TABLE_SERVICE("olsc:u", backup_service);

// nim:eca, the shop: the request interface opens and every request ends without the servers
SF_IFACE(shop_request, "nim:async", OK(0), OK(1), OK(2), OK(3), FAILS(4, 5, NO_INTERNET));
static Result shop_new_request(sf_req *r) {
    r->out_move = sf_session(shop_request.name, sf_table_answer, (void *)(uintptr_t)&shop_request, NULL);
    return finished(r);
}
SF_IFACE(shop_accessor, "nim:acc", CALL(0, shop_new_request));
SF_IFACE(shop_server, "nim:srv", OBJECT(0, shop_accessor));
SF_IFACE(shop_service, "nim:eca", OBJECT(0, shop_server), OKS(1, 4), OBJECT(5, shop_server));
SF_TABLE_SERVICE("nim:eca", shop_service);

// ntc: the host's clock is the network clock, so it is always accurate and a correction is done at once
static Result now(sf_req *r) { return put_u64(r, (uint64_t)time(NULL)); }
SF_IFACE(clock_task, "ntc:task", OK(0), CALL(1, finished), OKS(2, 4), CALL(5, now));
SF_IFACE(clock_correction, "ntc", OBJECT(0, clock_task), OKS(100, 101));
SF_TABLE_SERVICE("ntc", clock_correction);

// nsd:u: the retail environment, as nn::nsd answers (hle_offline.c)
static Result nsd_environment(sf_req *r) { static const char name[8] = "lp1"; return write_out(r, name, sizeof name); }
static Result nsd_same_name(sf_req *r) { return r->na || r->nx ? write_out(r, r->na && r->a[0].p ? r->a[0].p : r->x[0].p, 0x100) : SF_R(10, 235); }
static Result nsd_account_request(sf_req *r) { static const char name[0x100] = "accounts.nintendo.com"; return write_out(r, name, sizeof name); }
static Result nsd_account_api(sf_req *r) { static const char name[0x100] = "api.accounts.nintendo.com"; return write_out(r, name, sizeof name); }
SF_IFACE(environment_service, "nsd:u",
    OK(5), OK(10), CALL(11, nsd_environment), OK(12), CALL(20, nsd_same_name), CALL(21, nsd_same_name), OKS(30, 31),
    CALL(40, nsd_account_request), CALL(41, nsd_account_request), CALL(42, nsd_account_api), CALL(43, nsd_account_api), OK(63), CALL(100, one));
SF_TABLE_SERVICE("nsd:u", environment_service);

// Word filters: the host has no word list, so no text matches and none is masked
static Result copy_text(sf_req *r) { return r->na ? write_out(r, r->a[0].p, r->a[0].size) : SF_R(10, 235); }
SF_IFACE(word_filter, "ngc:u", CALL(0, one), OK(1), CALL(2, copy_text), OK(3), OK(4), CALL(5, copy_text));
SF_TABLE_SERVICE("ngc:u", word_filter);
SF_IFACE(word_filter_china, "ngct:u", OK(0), CALL(1, copy_text));
SF_TABLE_SERVICE("ngct:u", word_filter_china);

// NFC and amiibo: the console has no reader, as nn::nfp and nn::nfc answer. Listing devices finds none, so no other command has a device to name
static Result nfc_no_device(sf_req *r) { (void)r; return NFC_DEVICE_NOT_FOUND; }
SF_IFACE(nfc_client, "nfc:cl",
    OKS(0, 1), FAILS(2, 2, NFC_DEVICE_NOT_FOUND), CALL(3, nfc_no_device), FAILS(4, 16, NFC_DEVICE_NOT_FOUND), NEVER(17), NEVER(18), CALL(19, one), FAILS(20, 22, NFC_DEVICE_NOT_FOUND), NEVER(23),
    FAILS(24, 25, NFC_DEVICE_NOT_FOUND), OK(300), FAILS(301, 303, NFC_DEVICE_NOT_FOUND), OKS(400, 401), CALL(402, one), CALL(403, one), FAILS(404, 406, NFC_DEVICE_NOT_FOUND), NEVER(407),
    FAILS(408, 410, NFC_DEVICE_NOT_FOUND), NEVER(411), NEVER(412), FAILS(1000, 1302, NFC_DEVICE_NOT_FOUND));
SF_IFACE(nfc_manager, "nfc:user", OBJECT(0, nfc_client));
SF_TABLE_SERVICE("nfc:user", nfc_manager);
SF_IFACE(amiibo_manager, "nfp:user", OBJECT(0, nfc_client));
SF_TABLE_SERVICE("nfp:user", amiibo_manager);
SF_IFACE(mifare_client, "nfc:mfc",
    OKS(0, 1), FAILS(2, 6, NFC_DEVICE_NOT_FOUND), NEVER(7), NEVER(8), CALL(9, one), FAILS(10, 11, NFC_DEVICE_NOT_FOUND), NEVER(12));
SF_IFACE(mifare_manager, "nfc:mf:u", OBJECT(0, mifare_client));
SF_TABLE_SERVICE("nfc:mf:u", mifare_manager);

// The album of captures: nothing of this game is in it
SF_IFACE(album_movies, "caps:mov", FAILS(2001, 2001, CAPS_FILE_NOT_FOUND), OK(2002), FAILS(2003, 2009, CAPS_FILE_NOT_FOUND));
SF_IFACE(album_service, "caps:u",
    OK(32), OK(102), FAILS(103, 120, CAPS_FILE_NOT_FOUND), OK(130), OKS(140, 148), OBJECT(60002, album_movies));
SF_TABLE_SERVICE("caps:u", album_service);
SF_IFACE(screenshot_service, "caps:su", OK(32), OKS(201, 210));
SF_TABLE_SERVICE("caps:su", screenshot_service);

// Parental controls: none are set
SF_IFACE(parental_service, "pctl:srv",
    OK(1), OKS(1001, 1005), OKS(1006, 1017), CALL(1018, one), OKS(1019, 1023), OKS(1031, 1032), OKS(1061, 1064), CALL(1065, one), OK(1403), NEVER(1432), NEVER(1457), OKS(1451, 1458));
SF_IFACE(parental_factory, "pctl", OBJECT(0, parental_service), OBJECT(1, parental_service));
SF_TABLE_SERVICE("pctl", parental_factory);

// set: the language the game is given (hle_oe.c) and the languages the console has (hle_sdk16.c)
static Result set_language(sf_req *r) { return put_u64(r, dm_desired_language()); }
static Result set_languages(sf_req *r) {
    if (!r->nb && !r->nc) return SF_R(10, 235);
    char *out = (char *)(r->nc ? r->c[0].p : r->b[0].p);
    int room = (int)((r->nc ? r->c[0].size : r->b[0].size) / 8);
    int n = 0;
    dm_guest_write_prepare(out, (size_t)room * 8);
    for (; n < room && n < dm_language_count(); n++) { uint64_t code = dm_language_code(n); memcpy(out + 8 * n, &code, 8); }
    return put_u32(r, (uint32_t)n);
}
static Result set_make_language(sf_req *r) { int lang = -1; if (r->in_len >= sizeof lang) memcpy(&lang, r->in, sizeof lang); return put_u64(r, dm_language_code(lang)); }
static Result set_language_count(sf_req *r) { return put_u32(r, (uint32_t)dm_language_count()); }
static Result set_region(sf_req *r) { return put_u32(r, (uint32_t)dm_region_code()); }
static Result set_fill(sf_req *r, const char *text) {
    if (!r->nb) return SF_R(10, 235);
    dm_guest_write_prepare(r->b[0].p, r->b[0].size); memset(r->b[0].p, 0, r->b[0].size); memcpy(r->b[0].p, text, strnlen(text, r->b[0].size));
    return RES_OK;
}
static Result set_key_map(sf_req *r) { return set_fill(r, ""); }   // the console's keyboard layouts are not the host's to ship: no key types a character
static Result set_nickname(sf_req *r) { return set_fill(r, "Nintendo Switch"); }
SF_IFACE(settings_service, "set",
    CALL(0, set_language), CALL(1, set_languages), CALL(2, set_make_language), CALL(3, set_language_count), CALL(4, set_region), CALL(5, set_languages), CALL(6, set_language_count),
    CALL(7, set_key_map), OK(8), CALL(9, set_key_map), CALL(11, set_nickname), CALL(12, set_key_map));
SF_TABLE_SERVICE("set", settings_service);

// apm and mm:u: clocks the game may ask for; the host's own governor sets them
SF_IFACE(performance_session, "apm:ses", OKS(0, 2));
SF_IFACE(performance_service, "apm", OBJECT(0, performance_session), OKS(1, 6));
SF_TABLE_SERVICE("apm", performance_service);
SF_IFACE(multimedia_clock, "mm:u", OKS(0, 7));
SF_TABLE_SERVICE("mm:u", multimedia_clock);

static Result random_bytes(sf_req *r) {
    if (!r->nb) return SF_R(10, 235);
    dm_guest_write_prepare(r->b[0].p, r->b[0].size);
    arc4random_buf(r->b[0].p, r->b[0].size);
    return RES_OK;
}
SF_IFACE(random_service, "csrng", CALL(0, random_bytes));
SF_TABLE_SERVICE("csrng", random_service);

SF_IFACE(logger, "lm:log", OKS(0, 1));
SF_IFACE(log_service, "lm", OBJECT(0, logger));
SF_TABLE_SERVICE("lm", log_service);

// hidbus: nothing is plugged into a controller's rail (nn::hidbus::GetBusHandle, hle_hid.c)
SF_IFACE(external_devices, "hidbus", OK(1), OKS(3, 4));
SF_TABLE_SERVICE("hidbus", external_devices);

// The file system, for the calls the host has no file system for: a console refuses an application other titles' content, system saves and the card's and memory's raw access
SF_IFACE(file_system, "fsp-srv", OK(1), OKS(1003, 1003), OK(1005), OK(1006), OK(1011), FAILS(0, 1200, FS_PERMISSION_DENIED));
SF_TABLE_SERVICE("fsp-srv", file_system);
