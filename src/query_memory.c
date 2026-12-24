#include "query_memory.h"
#include "file_util.h"
#include "json_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>

#define QM_FILE L"query_memory.json"

/* Reuse boost math from usage.c without duplicating. */
double usage_compute_boost(const ULONGLONG *timestamps, int count, ULONGLONG now_unix);

/* ---- helpers ----------------------------------------------------------- */

/* Find index of the (query, path) pair, or -1 if absent. Linear scan is fine
 * at MAX_QUERY_MEMORY_ENTRIES = 4096 since record is rare (only on Enter). */
static int qm_find(const QueryMemory *qm, const wchar_t *query, const wchar_t *path)
{
    for (int i = 0; i < qm->count; i++) {
        if (_wcsicmp(qm->entries[i].query, query) == 0 &&
            _wcsicmp(qm->entries[i].path, path) == 0) {
            return i;
        }
    }
    return -1;
}

/* Return index of the entry with lowest boost at now_unix, for eviction. */
static int qm_coldest_index(const QueryMemory *qm, ULONGLONG now_unix)
{
    int idx = 0;
    double min_boost = qm->entries[0].explicit_pin ? 1e9
        : usage_compute_boost(qm->entries[0].timestamps, qm->entries[0].count, now_unix);
    for (int i = 1; i < qm->count; i++) {
        double b = qm->entries[i].explicit_pin ? 1e9
            : usage_compute_boost(qm->entries[i].timestamps, qm->entries[i].count, now_unix);
        if (b < min_boost) { min_boost = b; idx = i; }
    }
    return idx;
}

static bool qm_starts_with_i(const wchar_t *haystack, const wchar_t *prefix)
{
    int plen = (int)wcslen(prefix);
    return _wcsnicmp(haystack, prefix, plen) == 0;
}

/* ---- public API -------------------------------------------------------- */

void query_memory_init(QueryMemory *qm)
{
    qm->count = 0;   /* entries are cleared as they are added; zeroing them all here
                       * would only bring megabytes of unused rows into memory */
    InitializeSRWLock(&qm->lock);
}

void query_memory_load_from(QueryMemory *qm, const wchar_t *json_path)
{
    cJSON *root = json_read_file(json_path);
    if (!root) return;

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return; }

    AcquireSRWLockExclusive(&qm->lock);
    qm->count = 0;

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (qm->count >= MAX_QUERY_MEMORY_ENTRIES) break;

        QueryMemoryEntry *e = &qm->entries[qm->count];
        memset(e, 0, sizeof(*e));
        if (!json_get_wstring(item, "query", e->query, MAX_PIN_QUERY_LEN) ||
            !json_get_wstring(item, "path", e->path, MAX_PATH))
            continue;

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
        }

        cJSON *jx = cJSON_GetObjectItemCaseSensitive(item, "explicit");
        e->explicit_pin = cJSON_IsTrue(jx);

        if (e->count > 0 || e->explicit_pin) qm->count++;
    }

    ReleaseSRWLockExclusive(&qm->lock);
    cJSON_Delete(root);
}

void query_memory_load(QueryMemory *qm)
{
    wchar_t json_path[MAX_PATH];
    if (!file_data_path(QM_FILE, json_path, MAX_PATH)) return;
    query_memory_load_from(qm, json_path);
}

void query_memory_save(const QueryMemory *qm)
{
    wchar_t json_path[MAX_PATH];
    if (!file_data_path(QM_FILE, json_path, MAX_PATH)) return;

    AcquireSRWLockShared((PSRWLOCK)&qm->lock);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr  = cJSON_AddArrayToObject(root, "entries");

    for (int i = 0; i < qm->count; i++) {
        const QueryMemoryEntry *e = &qm->entries[i];
        if (e->count <= 0 && !e->explicit_pin) continue;

        cJSON *obj = cJSON_CreateObject();
        if (e->explicit_pin) cJSON_AddBoolToObject(obj, "explicit", true);

        json_add_wstring(obj, "query", e->query);
        json_add_wstring(obj, "path",  e->path);

        cJSON *tsa = cJSON_AddArrayToObject(obj, "timestamps");
        for (int k = 0; k < e->count; k++) {
            cJSON_AddItemToArray(tsa, cJSON_CreateNumber((double)e->timestamps[k]));
        }

        cJSON_AddItemToArray(arr, obj);
    }

    ReleaseSRWLockShared((PSRWLOCK)&qm->lock);

    json_write_file(root, json_path, false);
}

void query_memory_record_at(QueryMemory *qm, const wchar_t *query,
                            const wchar_t *path, ULONGLONG now_unix)
{
    if (!query || !path || !query[0] || !path[0]) return;

    AcquireSRWLockExclusive(&qm->lock);

    int idx = qm_find(qm, query, path);
    QueryMemoryEntry *e;

    if (idx >= 0) {
        e = &qm->entries[idx];
    } else if (qm->count < MAX_QUERY_MEMORY_ENTRIES) {
        e = &qm->entries[qm->count++];
        memset(e, 0, sizeof(*e));
        wcsncpy_s(e->query, MAX_PIN_QUERY_LEN, query, _TRUNCATE);
        wcsncpy_s(e->path, MAX_PATH, path, _TRUNCATE);
    } else {
        /* Evict coldest. */
        int victim = qm_coldest_index(qm, now_unix);
        e = &qm->entries[victim];
        memset(e, 0, sizeof(*e));
        wcsncpy_s(e->query, MAX_PIN_QUERY_LEN, query, _TRUNCATE);
        wcsncpy_s(e->path, MAX_PATH, path, _TRUNCATE);
    }

    /* Rolling buffer: newest at [0], shift older down. */
    int keep = (e->count < MAX_LAUNCH_HISTORY) ? e->count : (MAX_LAUNCH_HISTORY - 1);
    if (keep > 0) {
        memmove(&e->timestamps[1], &e->timestamps[0],
                (size_t)keep * sizeof(ULONGLONG));
    }
    e->timestamps[0] = now_unix;
    if (e->count < MAX_LAUNCH_HISTORY) e->count++;

    ReleaseSRWLockExclusive(&qm->lock);

    query_memory_save(qm);
}

/* Find or create the (query, path) row, evicting the coldest non-explicit row
 * when full. Caller holds the exclusive lock. NULL if every row is explicit. */
static QueryMemoryEntry *qm_get_or_create(QueryMemory *qm, const wchar_t *query,
                                          const wchar_t *path, ULONGLONG now_unix)
{
    int idx = qm_find(qm, query, path);
    if (idx >= 0) return &qm->entries[idx];

    QueryMemoryEntry *e;
    if (qm->count < MAX_QUERY_MEMORY_ENTRIES) {
        e = &qm->entries[qm->count++];
    } else {
        int victim = qm_coldest_index(qm, now_unix);
        if (qm->entries[victim].explicit_pin) return NULL;
        e = &qm->entries[victim];
    }
    memset(e, 0, sizeof(*e));
    wcsncpy_s(e->query, MAX_PIN_QUERY_LEN, query, _TRUNCATE);
    wcsncpy_s(e->path, MAX_PATH, path, _TRUNCATE);
    return e;
}

void query_memory_pin(QueryMemory *qm, const wchar_t *query, const wchar_t *path)
{
    if (!query || !path || !query[0] || !path[0]) return;

    AcquireSRWLockExclusive(&qm->lock);
    QueryMemoryEntry *e = qm_get_or_create(qm, query, path, (ULONGLONG)time(NULL));
    if (e) e->explicit_pin = true;
    ReleaseSRWLockExclusive(&qm->lock);

    query_memory_save(qm);
}

void query_memory_unpin(QueryMemory *qm, const wchar_t *query, const wchar_t *path)
{
    if (!query || !path || !query[0] || !path[0]) return;

    AcquireSRWLockExclusive(&qm->lock);
    int idx = qm_find(qm, query, path);
    if (idx >= 0 && qm->entries[idx].explicit_pin) {
        qm->entries[idx].explicit_pin = false;
        if (qm->entries[idx].count == 0) {
            qm->entries[idx] = qm->entries[qm->count - 1];
            qm->count--;
        }
    }
    ReleaseSRWLockExclusive(&qm->lock);

    query_memory_save(qm);
}

void query_memory_record(QueryMemory *qm, const wchar_t *query, const wchar_t *path)
{
    query_memory_record_at(qm, query, path, (ULONGLONG)time(NULL));
}

int query_memory_lookup(const QueryMemory *qm,
                        const wchar_t *query,
                        ULONGLONG now_unix,
                        QueryPin *out, int out_cap)
{
    if (!query || !query[0] || out_cap <= 0) return 0;

    AcquireSRWLockShared((PSRWLOCK)&qm->lock);

    int out_count = 0;

    for (int i = 0; i < qm->count; i++) {
        const QueryMemoryEntry *e = &qm->entries[i];
        if (!qm_starts_with_i(e->query, query)) continue;

        /* Warm boosts are always >= 1.0; anything below is the cold multiplier
         * (no launch within the warm window). A pin goes to the absolute top,
         * so a stale one must lapse rather than pin forever. */
        double strength = e->explicit_pin ? QUERY_PIN_EXPLICIT_STRENGTH
                                          : usage_compute_boost(e->timestamps, e->count, now_unix);
        if (strength < 1.0) continue;

        /* Aggregate by path: if this path is already in out[], keep max strength. */
        int existing = -1;
        for (int j = 0; j < out_count; j++) {
            if (_wcsicmp(out[j].path, e->path) == 0) { existing = j; break; }
        }

        if (existing >= 0) {
            if (strength > out[existing].strength) out[existing].strength = strength;
        } else if (out_count < out_cap) {
            out[out_count].path = e->path;
            out[out_count].strength = strength;
            out_count++;
        } else {
            /* Full: keep the strongest pins, not the first ones stored. */
            int weakest = 0;
            for (int j = 1; j < out_count; j++)
                if (out[j].strength < out[weakest].strength) weakest = j;
            if (strength > out[weakest].strength) {
                out[weakest].path = e->path;
                out[weakest].strength = strength;
            }
        }
    }

    ReleaseSRWLockShared((PSRWLOCK)&qm->lock);
    return out_count;
}
