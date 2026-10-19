#include "query_memory.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>
#include <shlobj.h>

/* Reuse boost math from usage.c without duplicating. */
double usage_compute_boost(const ULONGLONG *timestamps, int count, ULONGLONG now_unix);

/* ---- helpers ----------------------------------------------------------- */

static bool qm_get_json_path(wchar_t *out, size_t cch)
{
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, out)))
        return false;
    wcsncat_s(out, cch, L"\\fren\\query_memory.json", _TRUNCATE);
    return true;
}

static char *wchar_to_utf8(const wchar_t *w)
{
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (len <= 0) return NULL;
    char *buf = (char *)malloc(len);
    if (!buf) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, len, NULL, NULL);
    return buf;
}

static wchar_t *utf8_to_wchar(const char *s)
{
    int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (len <= 0) return NULL;
    wchar_t *buf = (wchar_t *)malloc(len * sizeof(wchar_t));
    if (!buf) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, buf, len);
    return buf;
}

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
    double min_boost = usage_compute_boost(qm->entries[0].timestamps,
                                            qm->entries[0].count, now_unix);
    for (int i = 1; i < qm->count; i++) {
        double b = usage_compute_boost(qm->entries[i].timestamps,
                                        qm->entries[i].count, now_unix);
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
    memset(qm, 0, sizeof(*qm));
    InitializeSRWLock(&qm->lock);
}

void query_memory_load_from(QueryMemory *qm, const wchar_t *json_path)
{
    FILE *f = _wfopen(json_path, L"rb");
    if (!f) return;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return; }

    char *buf = (char *)malloc(sz + 1);
    if (!buf) { fclose(f); return; }
    fread(buf, 1, sz, f);
    buf[sz] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return; }

    AcquireSRWLockExclusive(&qm->lock);
    qm->count = 0;

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (qm->count >= MAX_QUERY_MEMORY_ENTRIES) break;

        cJSON *jq = cJSON_GetObjectItemCaseSensitive(item, "query");
        cJSON *jp = cJSON_GetObjectItemCaseSensitive(item, "path");
        if (!cJSON_IsString(jq) || !cJSON_IsString(jp)) continue;

        wchar_t *wq = utf8_to_wchar(jq->valuestring);
        wchar_t *wp = utf8_to_wchar(jp->valuestring);
        if (!wq || !wp) { free(wq); free(wp); continue; }

        QueryMemoryEntry *e = &qm->entries[qm->count];
        memset(e, 0, sizeof(*e));
        wcsncpy_s(e->query, MAX_PIN_QUERY_LEN, wq, _TRUNCATE);
        wcsncpy_s(e->path, MAX_PATH, wp, _TRUNCATE);
        free(wq);
        free(wp);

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

        if (e->count > 0) qm->count++;
    }

    ReleaseSRWLockExclusive(&qm->lock);
    cJSON_Delete(root);
}

void query_memory_load(QueryMemory *qm)
{
    wchar_t json_path[MAX_PATH];
    if (!qm_get_json_path(json_path, MAX_PATH)) return;
    query_memory_load_from(qm, json_path);
}

void query_memory_save(const QueryMemory *qm)
{
    wchar_t json_path[MAX_PATH];
    if (!qm_get_json_path(json_path, MAX_PATH)) return;

    wchar_t dir[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, dir))) {
        wcsncat_s(dir, MAX_PATH, L"\\fren", _TRUNCATE);
        CreateDirectoryW(dir, NULL);
    }

    AcquireSRWLockShared((PSRWLOCK)&qm->lock);

    cJSON *root = cJSON_CreateObject();
    cJSON *arr  = cJSON_AddArrayToObject(root, "entries");

    for (int i = 0; i < qm->count; i++) {
        const QueryMemoryEntry *e = &qm->entries[i];
        if (e->count <= 0) continue;

        cJSON *obj = cJSON_CreateObject();

        char *uq = wchar_to_utf8(e->query);
        char *up = wchar_to_utf8(e->path);
        if (uq) { cJSON_AddStringToObject(obj, "query", uq); free(uq); }
        if (up) { cJSON_AddStringToObject(obj, "path",  up); free(up); }

        cJSON *tsa = cJSON_AddArrayToObject(obj, "timestamps");
        for (int k = 0; k < e->count; k++) {
            cJSON_AddItemToArray(tsa, cJSON_CreateNumber((double)e->timestamps[k]));
        }

        cJSON_AddItemToArray(arr, obj);
    }

    ReleaseSRWLockShared((PSRWLOCK)&qm->lock);

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return;

    FILE *f = _wfopen(json_path, L"wb");
    if (f) {
        fwrite(json_str, 1, strlen(json_str), f);
        fclose(f);
    }
    free(json_str);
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
        double strength = usage_compute_boost(e->timestamps, e->count, now_unix);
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
