// The game's picture for an app that shares it with others (dm_gfx_share; nvn_mtl.m includes it where its own statics are in scope)
// Each presented frame is drawn once more, as a clean screenshot is (grab_capture: no overlay, no MetalFX, HDR decoded to SDR), into an IOSurface-backed BGRA pixel buffer that a video
// encoder takes as it is. Buffers come from a pool of at most SHARE_BUFFERS: while the app still holds them all, frames are left out and the game goes on
#define bind socket_bind   // CoreVideo brings the socket headers on macOS, and tests that include nvn_mtl.m have a bind of their own
#include <CoreVideo/CoreVideo.h>
#undef bind
enum { SHARE_BUFFERS = 4 };
static pthread_mutex_t g_share_mu = PTHREAD_MUTEX_INITIALIZER;   // held while the app is called, so none of its calls begins or runs once dm_gfx_share(0, 0, NULL, NULL) has returned
static struct { void (*picture)(void *, uint64_t, void *); void *ctx; int side; uint64_t every, next, turn; CVPixelBufferPoolRef pool; size_t w, h; } g_share;
static _Atomic int g_share_on;
void dm_gfx_share(int side, int fps, void (*picture)(void *pixel_buffer, uint64_t host_ns, void *ctx), void *ctx) {
    pthread_mutex_lock(&g_share_mu);
    CVPixelBufferPoolRelease(g_share.pool);
    uint64_t turn = g_share.turn + 1;
    memset(&g_share, 0, sizeof g_share);
    g_share.turn = turn;
    if (picture) { g_share.picture = picture; g_share.ctx = ctx; g_share.side = side > 0 ? side : 1080; g_share.every = NSEC_PER_SEC / (uint64_t)(fps > 0 ? fps : 60); }
    atomic_store_explicit(&g_share_on, picture != NULL, memory_order_release);
    pthread_mutex_unlock(&g_share_mu);
}
static int share_pool_for(size_t w, size_t h) {   // under g_share_mu
    if (g_share.pool && g_share.w == w && g_share.h == h) return 1;
    CVPixelBufferPoolRelease(g_share.pool); g_share.pool = NULL;
    NSDictionary *buffer = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA), (id)kCVPixelBufferWidthKey: @(w), (id)kCVPixelBufferHeightKey: @(h),
                             (id)kCVPixelBufferMetalCompatibilityKey: @YES, (id)kCVPixelBufferIOSurfacePropertiesKey: @{}};
    CVReturn made = CVPixelBufferPoolCreate(NULL, NULL, (__bridge CFDictionaryRef)buffer, &g_share.pool);
    g_share.w = w; g_share.h = h;
    MLOG("%ssharing the game's picture: %zux%zu, at most %llu fps (status %d)", made ? "[RED] " : "", w, h, (unsigned long long)(NSEC_PER_SEC / g_share.every), (int)made);
    return !made;
}
static CVPixelBufferRef share_buffer(id<MTLTexture> src, const int crop[4], uint64_t now, uint64_t *turn) {
    size_t w = 0, h = 0;
    if (!present_capture_size(src, crop, &w, &h)) return NULL;
    CVPixelBufferRef buffer = NULL;
    pthread_mutex_lock(&g_share_mu);
    // Paced by a schedule rather than by the last frame's time, so a 60 fps game shared at 30 gives every second frame although its presents jitter
    if (g_share.picture && now + g_share.every / 4 >= g_share.next) {
        g_share.next = g_share.next + g_share.every > now ? g_share.next + g_share.every : now + g_share.every;
        double scale = fmin(1.0, (double)g_share.side / (double)MIN(w, h));
        w = (size_t)llround((double)w * scale / 2) * 2; h = (size_t)llround((double)h * scale / 2) * 2;
        if (w && h && share_pool_for(w, h)) {
            NSDictionary *most = @{(id)kCVPixelBufferPoolAllocationThresholdKey: @(SHARE_BUFFERS)};
            CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(NULL, g_share.pool, (__bridge CFDictionaryRef)most, &buffer);
        }
        *turn = g_share.turn;
    }
    pthread_mutex_unlock(&g_share_mu);
    return buffer;
}
static void share_present(id<MTLTexture> src, const int crop[4]) {
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), turn = 0;
    CVPixelBufferRef buffer = share_buffer(src, crop, now, &turn);
    if (!buffer) return;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:CVPixelBufferGetWidth(buffer) height:CVPixelBufferGetHeight(buffer) mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; d.storageMode = MTLStorageModeShared;
    IOSurfaceRef surface = CVPixelBufferGetIOSurface(buffer);
    id<MTLTexture> out = surface ? [g_dev newTextureWithDescriptor:d iosurface:surface plane:0] : nil;
    dispatch_group_enter(g_present_readbacks);
    void (^done)(int) = ^(int ok) {
        pthread_mutex_lock(&g_share_mu);
        if (ok && g_share.picture && g_share.turn == turn && !dm_dormant()) g_share.picture(buffer, now, g_share.ctx);
        pthread_mutex_unlock(&g_share_mu);
        CVPixelBufferRelease(buffer);
        dispatch_group_leave(g_present_readbacks);
    };
    if (!out) { done(0); return; }
    if (g_q4) { if (!present_offscreen_m4_ex(src, crop, out, 0, done)) done(0); return; }
    id<MTLCommandBuffer> draw = q_cb();
    if (!present_encode(draw, src, out, crop)) { done(0); return; }
    [draw addCompletedHandler:^(id<MTLCommandBuffer> c) { done(c.status == MTLCommandBufferStatusCompleted); }];
    [draw commit];
}
