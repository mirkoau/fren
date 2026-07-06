#include "index_cache.h"
#include "cJSON.h"
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INDEX_CACHE_VERSION 1

/* ------------------------------------------------------------------ */
/*  helpers (mirror pe_cache.c / usage.c)                             */
/* ------------------------------------------------------------------ */

static char *wchar_to_utf8(const wchar_t *w)
{
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (len <= 0) return NULL;
    char *buf = (char *)malloc(len);
    if (!buf) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, len, NULL, NULL);
    return buf;
}

static void utf8_to_wchar_buf(const char *s, wchar_t *out, int out_cch)
{
    out[0] = L'\0';
    if (!s) return;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, out_cch);
    out[out_cch - 1] = L'\0';
}

static void add_string(cJSON *obj, const char *key, const wchar_t *w)
{
    char *u = wchar_to_utf8(w);
    if (u) { cJSON_AddStringToObject(obj, key, u); free(u); }
    else   { cJSON_AddStringToObject(obj, key, ""); }
}

static bool default_cache_path(wchar_t *out, size_t cch)
{
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, out)))
        return false;
    wcsncat_s(out, cch, L"\\fren\\index.json", _TRUNCATE);
    return true;
}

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
        add_string(obj, "name", e->name);
        add_string(obj, "path", e->path);
        add_string(obj, "company", e->company);
        add_string(obj, "description", e->description);
        cJSON_AddNumberToObject(obj, "type", e->type);
        cJSON_AddNumberToObject(obj, "source", (int)e->source);
        cJSON_AddItemToArray(arr, obj);
    }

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

void index_cache_save(const Index *idx)
{
    wchar_t path[MAX_PATH];
    if (!default_cache_path(path, MAX_PATH)) return;

    /* Ensure %APPDATA%\fren exists (mirrors usage_save / pe_cache_save). */
    wchar_t dir[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, dir))) {
        wcsncat_s(dir, MAX_PATH, L"\\fren", _TRUNCATE);
        CreateDirectoryW(dir, NULL);
    }

    index_cache_save_to(idx, path);
}

/* ------------------------------------------------------------------ */
/*  load                                                              */
/* ------------------------------------------------------------------ */

bool index_cache_load_from(Index *idx, const wchar_t *json_path)
{
    if (!idx) return false;
    idx->count = 0;   /* reset up front so all fail-soft paths land at 0 */

    FILE *f = _wfopen(json_path, L"rb");
    if (!f) return false;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return false; }

    char *buf = (char *)malloc(sz + 1);
    if (!buf) { fclose(f); return false; }
    fread(buf, 1, sz, f);
    buf[sz] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return false;

    cJSON *jver = cJSON_GetObjectItemCaseSensitive(root, "version");
    if (!cJSON_IsNumber(jver) || jver->valueint != INDEX_CACHE_VERSION) {
        cJSON_Delete(root);
        return false;
    }

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return false; }

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (idx->count >= MAX_INDEX_ENTRIES) break;

        cJSON *jp = cJSON_GetObjectItemCaseSensitive(item, "path");
        if (!cJSON_IsString(jp)) continue;

        IndexEntry *e = &idx->entries[idx->count];
        memset(e, 0, sizeof(*e));   /* icon = NULL, plus a clean slate */

        utf8_to_wchar_buf(jp->valuestring, e->path, MAX_PATH);
        if (!e->path[0]) continue;  /* path is the launch unit; skip if empty */

        cJSON *jn = cJSON_GetObjectItemCaseSensitive(item, "name");
        cJSON *jc = cJSON_GetObjectItemCaseSensitive(item, "company");
        cJSON *jd = cJSON_GetObjectItemCaseSensitive(item, "description");
        cJSON *jt = cJSON_GetObjectItemCaseSensitive(item, "type");
        cJSON *js = cJSON_GetObjectItemCaseSensitive(item, "source");

        if (cJSON_IsString(jn)) utf8_to_wchar_buf(jn->valuestring, e->name, 260);
        if (cJSON_IsString(jc)) utf8_to_wchar_buf(jc->valuestring, e->company, 128);
        if (cJSON_IsString(jd)) utf8_to_wchar_buf(jd->valuestring, e->description, 256);
        if (cJSON_IsNumber(jt)) e->type = jt->valueint;
        if (cJSON_IsNumber(js)) e->source = (EntrySource)js->valueint;

        idx->count++;
    }

    cJSON_Delete(root);
    return idx->count > 0;
}

bool index_cache_load(Index *idx)
{
    wchar_t path[MAX_PATH];
    if (!default_cache_path(path, MAX_PATH)) return false;
    return index_cache_load_from(idx, path);
}
