#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "frequent.h"
#include "usage.h"
#include "search.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static const ULONGLONG NOW = 1700000000ULL;

static void set_entry(IndexEntry *e, const wchar_t *name,
                      const wchar_t *path, int type)
{
    memset(e, 0, sizeof(*e));
    wcscpy_s(e->name, 260, name);
    wcscpy_s(e->path, MAX_PATH, path);
    e->type = type;
}

/* Append a usage entry. Caller MUST add in ascending path order so the
 * binary search inside usage_* stays valid. */
static void add_usage(UsageData *ud, const wchar_t *path, int n, ULONGLONG age_sec)
{
    int i = ud->count;
    wcscpy_s(ud->entries[i].path, MAX_PATH, path);
    int k = n < MAX_LAUNCH_HISTORY ? n : MAX_LAUNCH_HISTORY;
    for (int j = 0; j < k; j++) ud->entries[i].timestamps[j] = NOW - age_sec;
    ud->entries[i].count = k;
    ud->count++;
}

static int test_select_ranking(void)
{
    int fails = 0;
    printf("  test_select_ranking...\n");

    IndexEntry e[5];
    set_entry(&e[0], L"Alpha",   L"C:\\a.exe", INDEX_TYPE_APP);  /* old-but-many */
    set_entry(&e[1], L"Bravo",   L"C:\\b.exe", INDEX_TYPE_FILE); /* file: excluded */
    set_entry(&e[2], L"Charlie", L"C:\\c.exe", INDEX_TYPE_APP);  /* recent-but-few */
    set_entry(&e[3], L"Delta",   L"C:\\d.exe", INDEX_TYPE_APP);  /* unlaunched: excl */
    set_entry(&e[4], L"Echo",    L"C:\\e.exe", INDEX_TYPE_APP);  /* 14d old */

    UsageData *ud = (UsageData *)malloc(sizeof(UsageData));
    if (!ud) { ASSERT(0, "alloc"); return fails; }
    usage_init(ud);
    add_usage(ud, L"C:\\a.exe", 5, 60ULL * 86400ULL); /* 5*0.5^(60/14) ~= 0.256 */
    add_usage(ud, L"C:\\b.exe", 3, 0);                /* file -> excluded by type */
    add_usage(ud, L"C:\\c.exe", 1, 0);                /* score 1.0 */
    add_usage(ud, L"C:\\e.exe", 1, 14ULL * 86400ULL); /* score 0.5 */

    int out[4] = { -9, -9, -9, -9 };
    int n = frequent_select(e, 5, ud, NOW, out);

    ASSERT(n == 3, "3 qualifying apps (file + unlaunched excluded)");
    ASSERT(out[0] == 2, "Charlie (recent, few) outranks Alpha (old, many)");
    ASSERT(out[1] == 4, "Echo second");
    ASSERT(out[2] == 0, "Alpha third");
    for (int i = 0; i < n; i++) ASSERT(out[i] != 1, "file entry never selected");

    free(ud);
    return fails;
}

static int test_select_cap_and_empty(void)
{
    int fails = 0;
    printf("  test_select_cap_and_empty...\n");

    IndexEntry e[6];
    const wchar_t *paths[6] = { L"C:\\app0.exe", L"C:\\app1.exe", L"C:\\app2.exe",
                                L"C:\\app3.exe", L"C:\\app4.exe", L"C:\\app5.exe" };
    for (int i = 0; i < 6; i++) set_entry(&e[i], L"App", paths[i], INDEX_TYPE_APP);

    UsageData *ud = (UsageData *)malloc(sizeof(UsageData));
    if (!ud) { ASSERT(0, "alloc"); return fails; }
    usage_init(ud);

    int out[4];
    ASSERT(frequent_select(e, 6, ud, NOW, out) == 0, "0 launched -> 0 chips");

    for (int i = 0; i < 6; i++) add_usage(ud, paths[i], 1, 0); /* all tie at 1.0 */
    int n = frequent_select(e, 6, ud, NOW, out);
    ASSERT(n == 4, "caps at 4");
    ASSERT(out[0] == 0 && out[1] == 1 && out[2] == 2 && out[3] == 3,
           "ties broken by index order (stable)");

    free(ud);
    return fails;
}

int test_frequent_run(void)
{
    int fails = 0;
    printf("[frequent]\n");
    fails += test_select_ranking();
    fails += test_select_cap_and_empty();
    printf("[frequent] %d failures\n\n", fails);
    return fails;
}
