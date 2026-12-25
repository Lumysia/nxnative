// Haptics at the session's end (haptics_apple.m includes it where its own statics are in scope)
static NSMutableArray *observers;   // the notification observers below: the end removes them
static void observe(NSNotificationName name, void (^block)(NSNotification *n)) {
    [observers addObject:[NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:nil usingBlock:^(NSNotification *n) { if (!dm_dormant()) block(n); }]];
}
// The end of the session (dm_end_on, hle_dormant.c): the players are silenced, the engines and the HID devices let go, and the app's notifications no longer reach the adapter.
// A plain player's last pulse is waited for first (silence), as a stop does
static void haptics_end(void) {
    for (id o in observers) [NSNotificationCenter.defaultCenter removeObserver:o];
    observers = nil;
    dispatch_sync(queue, ^{
        NSTimeInterval left = 0;
        for (int p = 0; p < DM_PLAYERS; p++) { for (DmRumbleChannel *c in channels[p]) left = MAX(left, [c silence]); sink_silence(p); }
        if (left > 0) [NSThread sleepForTimeInterval:left + 0.05];
        for (int p = 0; p < DM_PLAYERS; p++) {
            for (DmRumbleChannel *c in channels[p]) [c close];
            channels[p] = nil; sinks[p] = NULL; controllers[p] = nil;
#if !TARGET_OS_IPHONE
            ds4_release(p); pro_release(p); erm_hid_release(p);
#endif
        }
    });
#if !TARGET_OS_IPHONE
    dispatch_group_wait(erm_hid_grp(), dispatch_walltime(NULL, NSEC_PER_SEC));   // the HID motors' last stops, as dm_haptics_apple_shutdown waits
#endif
}
