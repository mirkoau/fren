#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "watcher.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static int test_nothing_dirty(void)
{
    int fails = 0;
    printf("  test_nothing_dirty...\n");
    DirtyState s[SRC_COUNT];
    memset(s, 0, sizeof(s));
    ASSERT(watcher_next_timeout(s, SRC_COUNT, 5000) == INFINITE, "no dirty source -> INFINITE");
    ASSERT(!dirty_due(&s[0], 5000), "a clean source is never due");
    return fails;
}

static int test_quiet_period(void)
{
    int fails = 0;
    printf("  test_quiet_period...\n");
    DirtyState s[SRC_COUNT];
    memset(s, 0, sizeof(s));
    dirty_mark(&s[SRC_START_MENU], 1000);

    ASSERT(watcher_next_timeout(s, SRC_COUNT, 1000) == WATCH_QUIET_MS, "full quiet window right after the signal");
    ASSERT(watcher_next_timeout(s, SRC_COUNT, 1600) == WATCH_QUIET_MS - 600, "window counts down");
    ASSERT(!dirty_due(&s[SRC_START_MENU], 2499), "not due 1ms early");
    ASSERT(dirty_due(&s[SRC_START_MENU], 2500), "due once quiet for 1500 ms");
    ASSERT(watcher_next_timeout(s, SRC_COUNT, 9000) == 0, "overdue -> 0");
    return fails;
}

static int test_resignal_resets_quiet(void)
{
    int fails = 0;
    printf("  test_resignal_resets_quiet...\n");
    DirtyState s[SRC_COUNT];
    memset(s, 0, sizeof(s));
    dirty_mark(&s[SRC_STEAM], 1000);
    dirty_mark(&s[SRC_STEAM], 2000);   /* installer still writing */
    ASSERT(s[SRC_STEAM].first_signal == 1000, "first signal is kept");
    ASSERT(!dirty_due(&s[SRC_STEAM], 3499), "quiet clock restarted by the re-signal");
    ASSERT(dirty_due(&s[SRC_STEAM], 3500), "due 1500 ms after the LAST signal");
    return fails;
}

static int test_max_wait_cap(void)
{
    int fails = 0;
    printf("  test_max_wait_cap...\n");
    DirtyState s[SRC_COUNT];
    memset(s, 0, sizeof(s));
    /* A signal every second keeps resetting the quiet clock... */
    for (ULONGLONG t = 1000; t <= 12000; t += 1000) dirty_mark(&s[SRC_UWP], t);
    /* ...but the source still becomes due 10 s after its first signal. */
    ASSERT(dirty_due(&s[SRC_UWP], 11000), "cap fires 10 s after the first signal");
    DirtyState c;
    memset(&c, 0, sizeof(c));
    dirty_mark(&c, 0);
    for (ULONGLONG t = 1000; t <= 9000; t += 1000) dirty_mark(&c, t);
    ASSERT(!dirty_due(&c, 9999), "just under the cap and still being signalled");
    ASSERT(dirty_due(&c, 10000), "due at exactly 10 s");
    ASSERT(watcher_next_timeout(&c, 1, 9500) == 500, "timeout is bounded by the cap, not the quiet window");
    return fails;
}

static int test_earliest_source_wins(void)
{
    int fails = 0;
    printf("  test_earliest_source_wins...\n");
    DirtyState s[SRC_COUNT];
    memset(s, 0, sizeof(s));
    dirty_mark(&s[SRC_UNINSTALL], 5000);
    dirty_mark(&s[SRC_STEAM], 2000);
    ASSERT(watcher_next_timeout(s, SRC_COUNT, 2000) == WATCH_QUIET_MS, "earliest dirty source sets the timeout");
    return fails;
}

static int test_create_and_destroy(void)
{
    int fails = 0;
    printf("  test_create_and_destroy...\n");
    FrenConfig *cfg = (FrenConfig *)calloc(1, sizeof(FrenConfig));
    ASSERT(cfg != NULL, "alloc");
    if (!cfg) return fails;
    config_defaults(cfg);
    Watcher *w = watcher_create(cfg);
    ASSERT(w != NULL, "watcher_create succeeds with defaults");
    HANDLE h[WATCH_MAX_HANDLES];
    int n = watcher_collect(w, h, WATCH_MAX_HANDLES);
    ASSERT(n >= 0 && n <= WATCH_MAX_HANDLES, "handle count within the wait limit");
    watcher_destroy(w);
    watcher_destroy(NULL);
    ASSERT(watcher_collect(NULL, h, WATCH_MAX_HANDLES) == 0, "NULL watcher collects nothing");
    free(cfg);
    return fails;
}

int test_watcher_run(void)
{
    int fails = 0;
    printf("[watcher]\n");
    fails += test_nothing_dirty();
    fails += test_quiet_period();
    fails += test_resignal_resets_quiet();
    fails += test_max_wait_cap();
    fails += test_earliest_source_wins();
    fails += test_create_and_destroy();
    printf("[watcher] %d failures\n\n", fails);
    return fails;
}
