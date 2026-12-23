// The start of a game is never a bare black window (../hle_lifecycle.c, front_progress_title): the progress screen is up from the front end's surface to the first frame
#include "../front.h"
#include "../session_events.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, fails;
#define CHECK(c, msg) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)

static const char *screen;
void front_progress(const char *title, long done, long total, long ahead) { (void)done; (void)total; (void)ahead; screen = front_progress_title(title); }
void dm_session_events_frame(void) {}
void save_sync_confirm(void) {}
void dm_session_first_frame(void);

static int holds(const char *path, const char *text) {
    FILE *f = fopen(path, "r"); if (!f) return 0;
    static char buf[1 << 21]; size_t n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0; fclose(f);
    return strstr(buf, text) != NULL;
}
static int shows(const char *want) { return want ? screen && !strcmp(screen, want) : !screen; }

static void counted(long done, long total, long ahead, long want, const char *words) {
    char text[80];
    CHECK(front_progress_count(done, total, ahead, text, sizeof text) == want, words);
    CHECK(!strcmp(text, words), words);
}

int main(void) {
    counted(0, 1572, 0, 0, "0 of 1,572");
    counted(0, 1572, 850, 850, "About 850 of 1,572");
    counted(2005, 3550, 0, 2005, "2,005 of 3,550");
    counted(2005, 3550, 1200, 3205, "About 3,205 of 3,550");
    counted(1572, 1572, 9, 1572, "1,572 of 1,572");
    counted(0, 1234567, 1000, 1000, "About 1,000 of 1,234,567");
    front_progress(NULL, 0, 0, 0);
    CHECK(shows("Starting game"), "the front end's surface shows the screen at once");
    front_progress("Preparing shaders", 1, 2, 0);
    CHECK(shows("Preparing shaders"), "a step names itself");
    front_progress("Saving shaders", 1, 2, 0);
    front_progress(NULL, 2, 2, 0);
    CHECK(shows("Starting game"), "a step that ends before the first frame leaves the screen up");
    dm_session_first_frame();
    CHECK(shows(NULL), "the first frame takes the screen down");
    front_progress(NULL, 0, 0, 0);
    CHECK(shows(NULL), "a step that ends after the first frame takes the screen down");
    const char *ends[] = {"../front_mac.m", "../../ios/Sources/front_ios.m"};
    for (int i = 0; i < 2; i++) {
        CHECK(holds(ends[i], "title = front_progress_title(title);"), ends[i]);
        CHECK(holds(ends[i], "front_progress_count(done, total, ahead, count, sizeof count)"), ends[i]);
        CHECK(!holds(ends[i], "done + ahead"), ends[i]);
        CHECK(holds(ends[i], "        front_progress(NULL, 0, 0, 0);\n") || holds(ends[i], "    front_progress(NULL, 0, 0, 0);\n"), ends[i]);
    }
    printf("t_launch_screen: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
