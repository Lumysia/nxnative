// The front end at the session's end (front_ios.m includes it where its own statics are in scope)
}

// The end of the session (dm_end_on, hle_dormant.c): nothing of the front end is called again, and what it holds goes so the app, dropping the window, frees the views, the layer and
// its drawables. The TV window is taken down here and not by tv_detach: that one also puts the console mode back (dm_set_opmode), which would send the dormant game a notification
static void front_ios_end(void) {
    dispatch_sync(dispatch_get_main_queue(), ^{
        for (id o in g_observers) [NSNotificationCenter.defaultCenter removeObserver:o];
        g_observers = nil;
        [g_fps_timer invalidate]; g_fps_timer = nil;
        if (g_notify_delegate) { UNUserNotificationCenter.currentNotificationCenter.delegate = nil; g_notify_delegate = nil; }
        DmRootVC *root = g_vc;
#if defined(__IPHONE_27_0)
        if (@available(iOS 27.0, *)) if (root.tv) [root unregisterSceneAccessory:root.tv];   // a TV scene on show is dismissed
#endif
        root.tv = nil;
        g_tv.hidden = YES; g_tv.rootViewController = nil; g_tv = nil; g_tv_mode_was = -1;
        [root.game removeFromSuperview]; [root.pad removeFromSuperview]; [root.fps removeFromSuperview];
        root.game = nil; root.pad = nil; root.fps = nil;
        [g_prog removeFromSuperview]; g_prog = nil; g_prog_title = nil; g_prog_bar = nil; g_prog_count = nil;
        [g_shot_toast removeFromSuperview]; g_shot_toast = nil;
        g_layer = nil; g_root = nil;
        UIApplication.sharedApplication.idleTimerDisabled = NO;
    });
