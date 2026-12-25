// x (dm.h includes it where its own statics are in scope)
// Commands from the front end to the running game (hle_control.c; docs/frontends.md "Commands to a running game") and the value search they reach (hle_memscan.c)
int dm_control(const char *request, char *reply, size_t cap);   // answer one request line into reply; its length, or -1 when cap is too small. Any thread
void dm_control_init(void);           // Called once in host_preload after loading the modules (main.c): the value search gets its game, DM_CONTROL's socket opens (Mac)
void dm_memscan_init(void);           // hle_memscan.c: finds main's data; called by dm_control_init
int dm_memscan_command(int argc, char **argv, char *reply, size_t cap);   // one command's words: 1 answered, 0 not a command of the value search, -1 reply too small
void dm_memscan_present(void);        // Per presented frame (hle_os.c dm_guest_frame_tick): held values are written back
