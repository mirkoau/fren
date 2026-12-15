#include "index_cache.h"
#include "file_util.h"
#include "indexer.h"
#include "json_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INDEX_CACHE_VERSION 2   /* v1 (no icon_src) still loads */
#define INDEX_CACHE_FILE    L"index.json"

/* ------------------------------------------------------------------ */
/*  save                                                              */
/* ------------------------------------------------------------------ */

void index_cache_save_to(const Index *idx, const wchar_t *json_path)
{
    if (!idx) return;

    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddNumberToObject(root, "version", INDEX_CACHE_VERSION);
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");
    if (!arr) { cJSON_Delete(root); return; }

    for (int i = 0; i < idx->count; i++) {
        const IndexEntry *e = &idx->entries[i];
        cJSON *obj = cJSON_CreateObject();
        if (!obj) continue;
        json_add_wstring(obj, "name", e->name);
        json_add_wstring(obj, "path", e->path);
        json_add_wstring(obj, "company", e->company);
        json_add_wstring(obj, "description", e->description);
        if (e->icon_src[0]) json_add_wstring(obj, "icon_src", e->icon_src);
        cJSON_AddNumberToObject(obj, "type", e->type);
        cJSON_AddNumberToObject(obj, "source", (int)e->source);
        cJSON_AddItemToArray(arr, obj);
    }

    json_write_file(root, json_path, false);
}

void index_cache_save(const Index *idx)
{
    wchar_t path[MAX_PATH];
    if (!file_data_path(INDEX_CACHE_FILE, path, MAX_PATH)) return;
    index_cache_save_to(idx, path);
}

/* ------------------------------------------------------------------ */
/*  load                                                              */
/* ------------------------------------------------------------------ */

bool index_cache_load_from(Index *idx, const wchar_t *json_path)
{
    if (!idx) return false;
    idx->count = 0;   /* reset up front so all fail-soft paths land at 0 */

    cJSON *root = json_read_file(json_path);
    if (!root) return false;

    cJSON *jver = cJSON_GetObjectItemCaseSensitive(root, "version");
    if (!cJSON_IsNumber(jver) || (jver->valueint != INDEX_CACHE_VERSION && jver->valueint != 1)) {
        cJSON_Delete(root);
        return false;
    }

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return false; }

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (idx->count >= MAX_INDEX_ENTRIES) break;

        IndexEntry *e = &idx->entries[idx->count];
        memset(e, 0, sizeof(*e));   /* clean slate (icon_src empty) */

        /* path is the launch unit; skip the entry if it's missing or empty */
        if (!json_get_wstring(item, "path", e->path, MAX_PATH) || !e->path[0])
            continue;

        json_get_wstring(item, "name", e->name, 260);
        json_get_wstring(item, "company", e->company, 128);
        json_get_wstring(item, "description", e->description, 256);
        json_get_wstring(item, "icon_src", e->icon_src, MAX_PATH);

        cJSON *jt = cJSON_GetObjectItemCaseSensitive(item, "type");
        cJSON *js = cJSON_GetObjectItemCaseSensitive(item, "source");
        if (cJSON_IsNumber(jt)) e->type = jt->valueint;
        if (cJSON_IsNumber(js)) e->source = (EntrySource)js->valueint;

        idx->count++;
    }

    cJSON_Delete(root);
    index_finalize(idx);
    return idx->count > 0;
}

bool index_cache_load(Index *idx)
{
    wchar_t path[MAX_PATH];
    if (!file_data_path(INDEX_CACHE_FILE, path, MAX_PATH)) return false;
    return index_cache_load_from(idx, path);
}
