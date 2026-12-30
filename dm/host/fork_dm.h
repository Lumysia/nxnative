// What the fork adds to dm.h, which includes this file last
#pragma once
// What the game profile's pad_layout (0 simple, 1 full, 2 touch) says for the touch settings (settings.tsv DM_TOUCH_TAP, DM_TOUCH_RIGHT_STICK), as game.py header_one
#define DM_GAME_PAD_TAP (DM_GAME_PAD_LAYOUT == 2)
#define DM_GAME_PAD_RIGHT_STICK (DM_GAME_PAD_LAYOUT == 1)
uint32_t hle_new_bound_event(void *key);   // hle_thread.c: a new kernel event's read end; its write end is bound to key, which the calls here then take as a SystemEvent
void hle_drop_bound_event(void *key);       // Close that write end (the read end stays its owner's)
void hle_close_event_handle(uint32_t h);   // hle_thread.c: close an end of an event a host service holds, as svcCloseHandle does
// Commands from the front end to the running game (hle_control.c; docs/frontends.md "Commands to a running game") and the value search they reach (hle_memscan.c)
int dm_control(const char *request, char *reply, size_t cap);   // answer one request line into reply; its length, or -1 when cap is too small. Any thread
void dm_control_init(void);           // Called once in host_preload after loading the modules (main.c): the value search gets its game, DM_CONTROL's socket opens (Mac)
void dm_memscan_init(void);           // hle_memscan.c: finds main's data; called by dm_control_init
int dm_memscan_command(int argc, char **argv, char *reply, size_t cap);   // one command's words: 1 answered, 0 not a command of the value search, -1 reply too small
void dm_memscan_present(void);        // Per presented frame (hle_os.c dm_guest_frame_tick): held values are written back
// The session's end without the process's (hle_lifecycle.c, hle_dormant.c; a game framework's dm_game_end): the graceful exit's order and its end line, then this image goes dormant
// (its threads suspended for good, its timers, observers, devices and sockets stopped, its signal actions put back, guest memory given back) and done(arg) runs on the calling thread,
// which then stays parked. On a failure or past its deadline the process exits with 0 as a quit does. dm_dormant: from the quiesce on, every callback into this image returns at once
void dm_host_end(const char *why, void (*done)(void *), void *arg);
#include "session_end.h"   // dm_dormant, DM_END_* and dm_end_on
int dm_end_check_seconds(void); void dm_end_check(void *arg);   // DM_END_CHECK (hle_dormant.c): a SIGTERM ends the session as dm_game_end does, watches the dormant process, then exits
// One player's game for others to watch (docs/frontends.md "Sharing the game"): the picture as a CVPixelBufferRef per presented frame (fork_mtl_share.h) and the sound as the device plays it
// (fork_audio_share.h). NULL ends it; no call runs once that has returned
void dm_gfx_share(int side, int fps, void (*picture)(void *pixel_buffer, uint64_t host_ns, void *ctx), void *ctx);
typedef void (*dm_audio_share_fn)(int output, const int16_t *samples, uint32_t frames, unsigned channels, int rate, uint64_t host_ns, void *ctx);
void dm_audio_share(dm_audio_share_fn sound, void *ctx);
// A guest's controller (fork_hid_guests.h; the guest command of hle_control.c): guest 0..DM_GUESTS-1 plays with these buttons (DM_BTN_* bits 0..15) and sticks. The player it is on
// (2..8), 0 when it does not play (plays 0) or every player is taken. Any thread
enum { DM_GUESTS = 7 };
int dm_hid_guest(int guest, int plays, uint64_t buttons, int32_t lx, int32_t ly, int32_t rx, int32_t ry);
void dm_memstat_log(const char *when);   // memstat.m: one line of the process's memory (footprint, Metal, charged memory by class)
