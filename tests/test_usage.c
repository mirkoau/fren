#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <shlobj.h>
#include "usage.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

#define ASSERT_NEAR(val, target, tol, msg) do { \
    double _v = (val), _t = (target); \
    if (fabs(_v - _t) > (tol)) { \
        printf("  FAIL: %s — got %.6f want %.6f (line %d)\n", msg, _v, _t, __LINE__); \
        fails++; \
    } \
} while(0)

static const ULONGLONG FAKE_NOW = 1700000000ULL; /* arbitrary fixed Unix time */

static int test_cold_start(void)
{
    int fails = 0;
    printf("  test_cold_start...\n");

    ASSERT_NEAR(usage_compute_boost(NULL, 0, FAKE_NOW), 0.6, 1e-9, "empty -> 0.6 (cold)");

    ULONGLONG ts[1] = { FAKE_NOW };
    ASSERT_NEAR(usage_compute_boost(ts, 0, FAKE_NOW), 0.6, 1e-9, "count=0 ignores buffer");

    return fails;
}

static int test_90_day_cliff(void)
{
    int fails = 0;
    printf("  test_90_day_cliff...\n");

    ULONGLONG ts_warm[1] = { FAKE_NOW - 89ULL * 86400ULL };
    double b_warm = usage_compute_boost(ts_warm, 1, FAKE_NOW);
    ASSERT(b_warm > 1.0, "89d ago -> warm (boost > 1.0)");

    ULONGLONG ts_cold[1] = { FAKE_NOW - 91ULL * 86400ULL };
    double b_cold = usage_compute_boost(ts_cold, 1, FAKE_NOW);
    ASSERT_NEAR(b_cold, 0.6, 1e-9, "91d ago -> cold (0.6)");

    return fails;
}

static int test_all_old_launches_are_cold(void)
{
    int fails = 0;
    printf("  test_all_old_launches_are_cold...\n");

    /* Three launches, all beyond the 90-day window — should be cold. */
    ULONGLONG ts[3] = {
        FAKE_NOW - 100ULL * 86400ULL,
        FAKE_NOW - 150ULL * 86400ULL,
        FAKE_NOW - 200ULL * 86400ULL,
    };
    double b = usage_compute_boost(ts, 3, FAKE_NOW);
    ASSERT_NEAR(b, 0.6, 1e-9, "all timestamps > 90d -> cold (0.6)");

    return fails;
}

static int test_fresh_single_launch(void)
{
    int fails = 0;
    printf("  test_fresh_single_launch...\n");

    ULONGLONG ts[1] = { FAKE_NOW };
    double b = usage_compute_boost(ts, 1, FAKE_NOW);
    /* weighted = 1, boost = 1 + 0.15*log2(2) = 1.15 */
    ASSERT_NEAR(b, 1.15, 1e-6, "fresh single launch -> 1.15");

    return fails;
}

static int test_decay_14_days(void)
{
    int fails = 0;
    printf("  test_decay_14_days...\n");

    ULONGLONG ts[1] = { FAKE_NOW - 14ULL * 86400ULL };
    double b = usage_compute_boost(ts, 1, FAKE_NOW);
    /* weighted = 0.5, boost = 1 + 0.15*log2(1.5) ≈ 1.08774 */
    ASSERT_NEAR(b, 1.0 + 0.15 * log2(1.5), 1e-6, "14d old -> half contribution");

    return fails;
}

static int test_decay_90_days(void)
{
    int fails = 0;
    printf("  test_decay_90_days...\n");

    ULONGLONG ts[1] = { FAKE_NOW - 90ULL * 86400ULL };
    double b = usage_compute_boost(ts, 1, FAKE_NOW);
    ASSERT(b < 1.01, "single 90d launch boost < 1.01");
    ASSERT(b > 1.0,  "still strictly greater than 1.0");

    return fails;
}

static int test_saturation_20_fresh(void)
{
    int fails = 0;
    printf("  test_saturation_20_fresh...\n");

    ULONGLONG ts[MAX_LAUNCH_HISTORY];
    for (int i = 0; i < MAX_LAUNCH_HISTORY; i++) ts[i] = FAKE_NOW;
    double b = usage_compute_boost(ts, MAX_LAUNCH_HISTORY, FAKE_NOW);
    /* weighted = 20, boost = 1 + 0.15*log2(21) ≈ 1.6588 */
    ASSERT(b > 1.6, "20 fresh launches boost > 1.6");
    ASSERT(b < 2.0, "20 fresh launches boost < 2.0 cap");

    return fails;
}

static int test_saturation_20_very_old(void)
{
    int fails = 0;
    printf("  test_saturation_20_very_old...\n");

    ULONGLONG ts[MAX_LAUNCH_HISTORY];
    ULONGLONG age = 180ULL * 86400ULL; /* ~12.86 half-lives -> weighted ≈ 0.003 */
    for (int i = 0; i < MAX_LAUNCH_HISTORY; i++) ts[i] = FAKE_NOW - age;
    double b = usage_compute_boost(ts, MAX_LAUNCH_HISTORY, FAKE_NOW);
    ASSERT(b < 1.01, "20 very-old launches boost < 1.01");

    return fails;
}

static int test_cap_at_2x(void)
{
    int fails = 0;
    printf("  test_cap_at_2x...\n");

    /* Nothing realistic exceeds 2.0 with 20 slots; still verify the helper
     * clamps if somehow fed a large array. */
    enum { BIG = 4096 };
    ULONGLONG *ts = (ULONGLONG *)malloc(sizeof(ULONGLONG) * BIG);
    ASSERT(ts != NULL, "alloc BIG");
    if (!ts) return fails;
    for (int i = 0; i < BIG; i++) ts[i] = FAKE_NOW;
    double b = usage_compute_boost(ts, BIG, FAKE_NOW);
    ASSERT(b <= 2.0 + 1e-9, "boost never exceeds 2.0");
    free(ts);

    return fails;
}

/* usage_save writes to %APPDATA%\fren\usage.json. Back it up around
 * any test that triggers a save so we don't trash the user's real data. */
static void backup_real_usage(wchar_t *out_backup, size_t cch)
{
    out_backup[0] = L'\0';
    wchar_t appdata[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata))) return;

    wchar_t real[MAX_PATH];
    wcscpy_s(real, MAX_PATH, appdata);
    wcsncat_s(real, MAX_PATH, L"\\fren\\usage.json", _TRUNCATE);

    wchar_t backup[MAX_PATH];
    wcscpy_s(backup, MAX_PATH, appdata);
    wcsncat_s(backup, MAX_PATH, L"\\fren\\usage.json.testbak", _TRUNCATE);

    if (MoveFileExW(real, backup, MOVEFILE_REPLACE_EXISTING)) {
        wcscpy_s(out_backup, cch, backup);
    }
}

static void restore_real_usage(const wchar_t *backup_path)
{
    if (!backup_path || !backup_path[0]) return;
    wchar_t appdata[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata))) return;

    wchar_t real[MAX_PATH];
    wcscpy_s(real, MAX_PATH, appdata);
    wcsncat_s(real, MAX_PATH, L"\\fren\\usage.json", _TRUNCATE);

    DeleteFileW(real);
    MoveFileW(backup_path, real);
}

static int test_record_launch_evicts_oldest(void)
{
    int fails = 0;
    printf("  test_record_launch_evicts_oldest...\n");

    wchar_t backup[MAX_PATH];
    backup_real_usage(backup, MAX_PATH);

    /* UsageData is ~2.8 MB — heap-allocate to avoid blowing the test stack. */
    UsageData *ud = (UsageData *)malloc(sizeof(UsageData));
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) { restore_real_usage(backup); return fails; }
    usage_init(ud);

    const wchar_t *path = L"C:\\fake\\test_evict.exe";
    ULONGLONG base = FAKE_NOW;

    /* 21 launches with monotonically increasing timestamps. NOTE:
     * usage_record_launch_at calls usage_save() which writes the real
     * %APPDATA%\fren\usage.json — acceptable for now; the test shim
     * path keeps us from colliding with a real entry. */
    for (int i = 0; i < MAX_LAUNCH_HISTORY + 1; i++) {
        usage_record_launch_at(ud, path, base + (ULONGLONG)i);
    }

    ASSERT(usage_get_count(ud, path) == MAX_LAUNCH_HISTORY,
           "count clamps at MAX_LAUNCH_HISTORY");

    AcquireSRWLockShared(&ud->lock);
    int idx = -1;
    for (int i = 0; i < ud->count; i++) {
        if (wcscmp(ud->entries[i].path, path) == 0) { idx = i; break; }
    }
    ASSERT(idx >= 0, "entry found after launches");
    if (idx >= 0) {
        UsageEntry *e = &ud->entries[idx];
        /* newest is at [0] = base+20, oldest at [19] = base+1 (base+0 evicted) */
        ASSERT(e->timestamps[0] == base + (ULONGLONG)MAX_LAUNCH_HISTORY,
               "newest at [0]");
        ASSERT(e->timestamps[MAX_LAUNCH_HISTORY - 1] == base + 1ULL,
               "oldest kept is base+1 (base+0 evicted)");
    }
    ReleaseSRWLockShared(&ud->lock);

    free(ud);
    restore_real_usage(backup);
    return fails;
}

static bool write_utf8_file(const wchar_t *path, const char *contents)
{
    FILE *f = _wfopen(path, L"wb");
    if (!f) return false;
    fwrite(contents, 1, strlen(contents), f);
    fclose(f);
    return true;
}

static int test_legacy_load_migrates(void)
{
    int fails = 0;
    printf("  test_legacy_load_migrates...\n");

    /* Write a legacy usage.json to %TEMP%. Use a FILETIME ~= now as "last".
     * FILETIME for 2024-01-01 UTC: GetSystemTimeAsFileTime gives this. */
    wchar_t tmp_path[MAX_PATH];
    DWORD got = GetTempPathW(MAX_PATH, tmp_path);
    ASSERT(got > 0 && got < MAX_PATH, "got TEMP path");
    wcsncat_s(tmp_path, MAX_PATH, L"fren_test_usage_legacy.json", _TRUNCATE);

    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULONGLONG legacy_last = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;

    char json[512];
    /* cJSON writes path as UTF-8; use simple ASCII path. */
    snprintf(json, sizeof(json),
             "{\"entries\":[{\"path\":\"C:\\\\fake\\\\legacy.exe\",\"count\":5,\"last\":%.0f}]}",
             (double)legacy_last);
    ASSERT(write_utf8_file(tmp_path, json), "wrote legacy json");

    UsageData *ud = (UsageData *)malloc(sizeof(UsageData));
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) { DeleteFileW(tmp_path); return fails; }
    usage_init(ud);
    usage_load_from(ud, tmp_path);

    ASSERT(ud->count == 1, "loaded 1 entry");
    if (ud->count == 1) {
        UsageEntry *e = &ud->entries[0];
        ASSERT(wcscmp(e->path, L"C:\\fake\\legacy.exe") == 0, "path roundtripped");
        ASSERT(e->count == 5, "synthesized 5 timestamps");
        /* Newest at [0], spacing ~3600s, strictly decreasing. */
        for (int i = 1; i < e->count; i++) {
            ULONGLONG diff = e->timestamps[i - 1] - e->timestamps[i];
            ASSERT(diff == 3600, "spacing == 3600s");
        }
        /* Boost should be meaningfully > 1.0 (fresh-ish history). */
        double b = usage_get_boost(ud, L"C:\\fake\\legacy.exe");
        ASSERT(b > 1.05, "legacy-migrated entry has meaningful boost");
    }

    free(ud);
    DeleteFileW(tmp_path);
    return fails;
}

static int test_frecency_score(void)
{
    int fails = 0;
    printf("  test_frecency_score...\n");

    /* UsageData is large — heap-allocate. Populate manually in path order so
     * the binary search works; no usage_save() / disk I/O. */
    UsageData *ud = (UsageData *)malloc(sizeof(UsageData));
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) return fails;
    usage_init(ud);

    wcscpy_s(ud->entries[0].path, MAX_PATH, L"C:\\a.exe");
    ud->entries[0].timestamps[0] = FAKE_NOW;                    /* fresh */
    ud->entries[0].count = 1;
    wcscpy_s(ud->entries[1].path, MAX_PATH, L"C:\\e.exe");
    ud->entries[1].timestamps[0] = FAKE_NOW - 14ULL * 86400ULL; /* one half-life */
    ud->entries[1].count = 1;
    ud->count = 2;

    ASSERT_NEAR(usage_frecency_score(ud, L"C:\\a.exe", FAKE_NOW), 1.0, 1e-6,
                "fresh single launch -> weighted sum 1.0");
    ASSERT_NEAR(usage_frecency_score(ud, L"C:\\e.exe", FAKE_NOW), 0.5, 1e-6,
                "14d old single launch -> 0.5");
    ASSERT_NEAR(usage_frecency_score(ud, L"C:\\missing.exe", FAKE_NOW), 0.0, 1e-9,
                "unknown path -> 0.0");
    ASSERT(usage_frecency_score(ud, L"C:\\a.exe", FAKE_NOW) >
           usage_frecency_score(ud, L"C:\\e.exe", FAKE_NOW),
           "fresher launch scores higher (recency beats age)");

    free(ud);
    return fails;
}

int test_usage_run(void)
{
    int fails = 0;
    printf("[usage]\n");

    fails += test_cold_start();
    fails += test_90_day_cliff();
    fails += test_all_old_launches_are_cold();
    fails += test_fresh_single_launch();
    fails += test_decay_14_days();
    fails += test_decay_90_days();
    fails += test_saturation_20_fresh();
    fails += test_saturation_20_very_old();
    fails += test_cap_at_2x();
    fails += test_record_launch_evicts_oldest();
    fails += test_legacy_load_migrates();
    fails += test_frecency_score();

    printf("[usage] %d failures\n\n", fails);
    return fails;
}
