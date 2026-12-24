#include "usage.h"
#include "file_util.h"
#include "json_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define USAGE_FILE L"usage.json"

/* Frecency philosophy: launches earn rank. An entry is "cold" if it has never
 * been launched, or its most-recent launch is outside the warm window. Cold
 * entries get a sub-1.0 multiplier so they sink below any warm match at the
 * same base tier — but only gently, so a strong (high-intent) match isn't
 * buried just for being new. High-intent matches (raw >= SCORE_WORD_BOUNDARY)
 * floor this to 1.0 in search_query. Tune FRECENCY_COLD_MULT if it feels wrong. */
#define FRECENCY_COLD_MULT         0.6
#define FRECENCY_WARM_WINDOW_SECONDS  (90LL * 24LL * 3600LL)

/* ------------------------------------------------------------------ */
/*  helpers                                                           */
/* ------------------------------------------------------------------ */

static int usage_binary_search(const UsageData *ud, const wchar_t *path)
{
    int lo = 0, hi = ud->count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int cmp = _wcsicmp(ud->entries[mid].path, path);
        if (cmp == 0) return mid;
        if (cmp < 0)  lo = mid + 1;
        else           hi = mid - 1;
    }
    return -1;
}

/* Return the sorted-insertion index for *path*. */
static int usage_insert_pos(const UsageData *ud, const wchar_t *path)
{
    int lo = 0, hi = ud->count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (_wcsicmp(ud->entries[mid].path, path) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static int entry_cmp(const void *a, const void *b)
{
    return _wcsicmp(((const UsageEntry *)a)->path,
                    ((const UsageEntry *)b)->path);
}

/* Convert legacy Windows FILETIME (100-ns units since 1601) to Unix seconds.
 * Returns 0 for values that predate the Unix epoch, which the caller treats
 * as "no usable history — skip synthesis". */
static ULONGLONG filetime_100ns_to_unix_seconds(double legacy_last)
{
    if (legacy_last <= 0.0) return 0;
    ULONGLONG ft = (ULONGLONG)legacy_last;
    if (ft < 116444736000000000ULL) return 0;
    return (ft - 116444736000000000ULL) / 10000000ULL;
}

/* ------------------------------------------------------------------ */
/*  boost math                                                        */
/* ------------------------------------------------------------------ */

/* Raw decayed launch weight Σ 0.5^(age/14d) — shared by the boost (which then
 * applies log2 + clamp) and by usage_frecency_score (which returns it raw). */
static double frecency_weighted_sum(const ULONGLONG *timestamps, int count,
                                    ULONGLONG now_unix)
{
    const double HALF_LIFE_SEC = 14.0 * 86400.0;
    double weighted = 0.0;
    for (int i = 0; i < count; i++) {
        ULONGLONG ts = timestamps[i];
        double age = (now_unix >= ts) ? (double)(now_unix - ts) : 0.0;
        weighted += pow(0.5, age / HALF_LIFE_SEC);
    }
    return weighted;
}

double usage_compute_boost(const ULONGLONG *timestamps, int count, ULONGLONG now_unix)
{
    if (count <= 0) return FRECENCY_COLD_MULT;

    /* 90-day cliff: if nothing in the history is within the warm window the
     * entry is treated as cold, regardless of how many stale launches exist. */
    bool has_warm = false;
    for (int i = 0; i < count; i++) {
        ULONGLONG ts = timestamps[i];
        if (ts >= now_unix ||
            (now_unix - ts) <= (ULONGLONG)FRECENCY_WARM_WINDOW_SECONDS) {
            has_warm = true;
            break;
        }
    }
    if (!has_warm) return FRECENCY_COLD_MULT;

    double weighted = frecency_weighted_sum(timestamps, count, now_unix);
    double boost = 1.0 + 0.15 * log2(1.0 + weighted);
    if (boost > 2.0) boost = 2.0;
    return boost;
}

/* ------------------------------------------------------------------ */
/*  public API                                                        */
/* ------------------------------------------------------------------ */

void usage_init(UsageData *ud)
{
    ud->count = 0;   /* entries are cleared as they are added; zeroing them all here
                       * would only bring megabytes of unused rows into memory */
    InitializeSRWLock(&ud->lock);
}

void usage_load_from(UsageData *ud, const wchar_t *json_path)
{
    cJSON *root = json_read_file(json_path);
    if (!root) return;

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return; }

    AcquireSRWLockExclusive(&ud->lock);
    ud->count = 0;

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (ud->count >= MAX_USAGE_ENTRIES) break;

        UsageEntry *e = &ud->entries[ud->count];
        memset(e, 0, sizeof(*e));
        if (!json_get_wstring(item, "path", e->path, MAX_PATH)) continue;

        cJSON *jts = cJSON_GetObjectItemCaseSensitive(item, "timestamps");
        if (cJSON_IsArray(jts)) {
            int n = 0;
            cJSON *tsi;
            cJSON_ArrayForEach(tsi, jts) {
                if (n >= MAX_LAUNCH_HISTORY) break;
                if (!cJSON_IsNumber(tsi)) continue;
                e->timestamps[n++] = (ULONGLONG)tsi->valuedouble;
            }
            e->count = n;
        } else {
            /* Legacy schema: { count, last } — synthesize timestamps
             * one-hour-apart ending at `last`. */
            cJSON *jc = cJSON_GetObjectItemCaseSensitive(item, "count");
            cJSON *jl = cJSON_GetObjectItemCaseSensitive(item, "last");
            if (!cJSON_IsNumber(jc) || !cJSON_IsNumber(jl)) continue;

            int legacy_count = jc->valueint;
            if (legacy_count <= 0) continue;

            ULONGLONG last_unix = filetime_100ns_to_unix_seconds(jl->valuedouble);
            if (last_unix == 0) continue;

            int n = legacy_count < MAX_LAUNCH_HISTORY ? legacy_count : MAX_LAUNCH_HISTORY;
            for (int i = 0; i < n; i++) {
                ULONGLONG off = (ULONGLONG)i * 3600ULL;
                e->timestamps[i] = (last_unix > off) ? (last_unix - off) : 0;
            }
            e->count = n;
        }

        ud->count++;
    }

    qsort(ud->entries, ud->count, sizeof(UsageEntry), entry_cmp);

    ReleaseSRWLockExclusive(&ud->lock);
    cJSON_Delete(root);
}

void usage_load(UsageData *ud)
{
    wchar_t json_path[MAX_PATH];
    if (!file_data_path(USAGE_FILE, json_path, MAX_PATH))
        return;
    usage_load_from(ud, json_path);
}

void usage_save(const UsageData *ud)
{
    wchar_t json_path[MAX_PATH];
    if (!file_data_path(USAGE_FILE, json_path, MAX_PATH))
        return;

    AcquireSRWLockShared((PSRWLOCK)&ud->lock);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr  = cJSON_AddArrayToObject(root, "entries");

    for (int i = 0; i < ud->count; i++) {
        const UsageEntry *e = &ud->entries[i];
        if (e->count <= 0) continue;

        cJSON *obj = cJSON_CreateObject();

        json_add_wstring(obj, "path", e->path);

        cJSON *tsa = cJSON_AddArrayToObject(obj, "timestamps");
        for (int k = 0; k < e->count; k++) {
            cJSON_AddItemToArray(tsa, cJSON_CreateNumber((double)e->timestamps[k]));
        }

        cJSON_AddItemToArray(arr, obj);
    }

    ReleaseSRWLockShared((PSRWLOCK)&ud->lock);

    json_write_file(root, json_path, false);
}

void usage_record_launch_at(UsageData *ud, const wchar_t *path, ULONGLONG now_unix)
{
    AcquireSRWLockExclusive(&ud->lock);

    int idx = usage_binary_search(ud, path);
    UsageEntry *e;
    if (idx >= 0) {
        e = &ud->entries[idx];
    } else if (ud->count < MAX_USAGE_ENTRIES) {
        int pos = usage_insert_pos(ud, path);
        if (pos < ud->count) {
            memmove(&ud->entries[pos + 1], &ud->entries[pos],
                    (ud->count - pos) * sizeof(UsageEntry));
        }
        e = &ud->entries[pos];
        memset(e, 0, sizeof(*e));
        wcsncpy_s(e->path, MAX_PATH, path, _TRUNCATE);
        ud->count++;
    } else {
        ReleaseSRWLockExclusive(&ud->lock);
        return;
    }

    int keep = (e->count < MAX_LAUNCH_HISTORY) ? e->count : (MAX_LAUNCH_HISTORY - 1);
    if (keep > 0) {
        memmove(&e->timestamps[1], &e->timestamps[0],
                (size_t)keep * sizeof(ULONGLONG));
    }
    e->timestamps[0] = now_unix;
    if (e->count < MAX_LAUNCH_HISTORY) e->count++;

    ReleaseSRWLockExclusive(&ud->lock);

    usage_save(ud);
}

void usage_record_launch(UsageData *ud, const wchar_t *path)
{
    usage_record_launch_at(ud, path, (ULONGLONG)time(NULL));
}

int usage_get_count(const UsageData *ud, const wchar_t *path)
{
    AcquireSRWLockShared((PSRWLOCK)&ud->lock);
    int idx = usage_binary_search(ud, path);
    int result = (idx >= 0) ? ud->entries[idx].count : 0;
    ReleaseSRWLockShared((PSRWLOCK)&ud->lock);
    return result;
}

double usage_get_boost(const UsageData *ud, const wchar_t *path)
{
    ULONGLONG now = (ULONGLONG)time(NULL);
    AcquireSRWLockShared((PSRWLOCK)&ud->lock);
    int idx = usage_binary_search(ud, path);
    double result;
    if (idx >= 0)
        result = usage_compute_boost(ud->entries[idx].timestamps,
                                      ud->entries[idx].count, now);
    else
        result = usage_compute_boost(NULL, 0, now);
    ReleaseSRWLockShared((PSRWLOCK)&ud->lock);
    return result;
}

double usage_frecency_score(const UsageData *ud, const wchar_t *path,
                            ULONGLONG now_unix)
{
    AcquireSRWLockShared((PSRWLOCK)&ud->lock);
    int idx = usage_binary_search(ud, path);
    double result = (idx >= 0)
        ? frecency_weighted_sum(ud->entries[idx].timestamps,
                                ud->entries[idx].count, now_unix)
        : 0.0;
    ReleaseSRWLockShared((PSRWLOCK)&ud->lock);
    return result;
}
