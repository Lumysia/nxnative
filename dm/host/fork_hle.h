// What the fork adds to hle.h, which includes this file last
#pragma once
#include <stdbool.h>
typedef struct sf_iface sf_iface;
enum { DM_VI_LAYER_ID = 1 };   // the game's one layer, as am and vi:u name it to a client of their own
// The SDK's own definition of a function the host takes over (loader.c), NULL when there is none to call: no loaded module has it, or the game is a 32-bit one. A take-over of a module's
// Initialize calls it when the host answers the module's service: the SDK then holds a client of its own, which the module's functions the host does not take over read instead of a null
// pointer (services.md, "The SDK's own clients"). The weak one is for the same programs as above;
// loader.c, which has the real one, leaves it out
void *dm_sdk_own(const char *mangled);
#ifndef DM_LOADER
__attribute__((weak, visibility("hidden"))) void *dm_sdk_own(const char *mangled) { (void)mangled; return NULL; }
#endif
static inline void dm_sdk_open(const char *mangled) { void (*open)(void) = (void (*)(void))dm_sdk_own(mangled); if (open) open(); }
// An interface answered from a table: a command (or the range id..last) succeeds with zeroed output, plus an event that never fires or a new object; or it fails with result; or answer
// takes it. A command the table does not name fails as an unknown command, with a red line
typedef struct { uint32_t id, last; Result result; int event; const sf_iface *object; sf_answer answer; } sf_cmd;
struct sf_iface { const char *name; const sf_cmd *cmds; unsigned ncmds; };
Result sf_table_answer(sf_req *r);
uint32_t sf_state_session(void *state, void (*close)(void *state));   // a new session answered from a table whose commands find their object in r->state; its first member is the const sf_iface *
#define SF_IFACE(var, label, ...) static const sf_cmd var##_cmds[] = {__VA_ARGS__}; static const sf_iface var = {label, var##_cmds, sizeof var##_cmds / sizeof *var##_cmds}
#define SF_TABLE_SERVICE(svc, var) DM_REGISTER("swsf", sf_service_ent, sf_service_##var, {svc, sf_table_answer, &var})
uint64_t dm_desired_language(void);   // hle_oe.c: the nn::settings::LanguageCode the game is given
int dm_region_code(void);             // hle_oe.c: the nn::settings::system::RegionCode that fits it
uint64_t dm_language_code(int lang);  // hle_sdk16.c: the LanguageCode of an nn::settings::Language, 0 past the last
int dm_language_count(void);          // hle_sdk16.c: how many of them, from 0, the console offers
// AudioOut and AudioIn for the audout:u and audin:u services (hle_audio.c, hle_audio_sv.c): g is four words the device is found by, filled at open with its sample rate, channels,
// sample format and state; name and param as OpenAudioOut takes them; event a bound key (hle_new_bound_event). played and set_volume are an output's only
typedef struct {
    int (*list)(char *names, int n);
    Result (*open)(void *g, void *event, const char *name, const uint8_t *param);
    void (*close)(void *g);
    Result (*start)(void *g);
    void (*stop)(void *g);
    bool (*flush)(void *g);
    int (*state)(const void *g);
    unsigned (*append)(void *g, aout_buf *b);
    aout_buf *(*released)(void *g, int *more);
    unsigned (*count)(const void *g);
    uint64_t (*played)(const void *g);
    void (*set_volume)(void *g, float volume);
} hle_audio_ops;
extern const hle_audio_ops hle_audio_out, hle_audio_in;
uint32_t dm_audren_session(void);                  // hle_audren_sv.c: a session to audren:u, for aud:u to hand out
void dm_audio_out_device_name(char name[0x100]);   // hle_audren.c: the output device, for audren:u's device service
float dm_audio_device_volume(const float *set);    // its volume, after setting it when set is not NULL
int dm_audio_device_autotune(int set);             // its volume auto-tune, after setting it when set is not negative
uint32_t dm_audio_device_event(int input);         // a read end of the event signaled when the output (or input) devices change
