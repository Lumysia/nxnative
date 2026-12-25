// The prepare step's screen (nvn_mtl.m includes it where its own statics are in scope)
// The prepare step's screen is up when warm_prepare returns (0: it never showed, or there is no prepare step). warm_finish takes it down, after the archive's write when a
// compile-only prepare has one: the compiled pipelines are not kept in memory, so the first frame waits for their files (arch_save_shown)
static int g_prepare_shown;
// A compile-only prepare's pipelines go to the archive before the first frame (arch_flush_wait), and the files are opened from it. On a first start that write is long (Animal
// Crossing: New Horizons on a Mac, 3,731 pipelines in two files of 368 MB, 24 s), so the prepare step's screen stays up for it as "Saving shaders", counting the pipelines:
// taken down when the compiles ended, it left the window black for those seconds. With no screen up yet it shows by the prepare step's own rule, once the write has run 0.5 s
void front_progress(const char *title, long done, long total, int parts);   // the front ends' (front.h); the weak default is below
// Metal's serializer writes a period in one request to its compiler service that reports nothing until it ends, and how long it takes doesn't follow from the number of pipelines
// (an iPad wrote 2,005 in 15.9 s and the next 1,219 in 14.6 s), so the screen counts finished writes only and shows an activity indicator, not a bar (front_progress's `parts`)
static void arch_save_shown(int shown) {
    uint64_t t0 = bp_now();
    __block long total = atomic_load(&g_arch_new);   // captured and not written yet; a capture still being harvested raises it, the timer's queue alone reads and writes it from here on
    __block int up = shown;
    if (up && total > 0) front_progress("Saving shaders", 0, total, 1);
    dispatch_queue_t q = dispatch_queue_create("dm.nvn.pso-save-progress", DISPATCH_QUEUE_SERIAL);
    dispatch_source_t tick = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
    dispatch_source_set_timer(tick, dispatch_time(DISPATCH_TIME_NOW, 50 * (int64_t)NSEC_PER_MSEC), 50 * NSEC_PER_MSEC, 10 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(tick, ^{
        long left = atomic_load(&g_arch_new);
        if (left > total) total = left;
        if (!up && left > 0 && bp_now() - t0 >= 500000000ull) { up = 1; MLOG("pipeline archive: %ld of %ld pipelines still to write after %.1f s, the progress screen shows", left, total, (bp_now() - t0) / 1e9); }
        if (!up || total <= 0) return;
        front_progress("Saving shaders", total - left, total, 1);
    });
    dispatch_resume(tick);
    arch_flush_wait();
    if (g_arch_q) dispatch_sync(g_arch_q, ^{});
    dispatch_source_cancel(tick);
    dispatch_sync(q, ^{});   // the last tick has returned: total and up are final
    if (!atomic_load(&g_warm_stop)) arch_adopt_files(0);
    if (total > 0) MLOG("pipeline archive: %ld pipelines of the prepare step written and opened in %.2f s before the first frame, progress screen %s", total, (bp_now() - t0) / 1e9, up ? "shown" : "not shown");
    if (up) front_progress(NULL, total, total, 0);
}
