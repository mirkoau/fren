#include "blocklist.h"
#include "cJSON.h"
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ---- helpers ----------------------------------------------------------- */

static bool bl_get_json_path(wchar_t *out, size_t cch)
{
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, out)))
        return false;
    wcsncat_s(out, cch, L"\\fren\\blocklist.json", _TRUNCATE);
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

/* ---- public API -------------------------------------------------------- */

void blocklist_init(BlockList *bl)
{
    memset(bl, 0, sizeof(*bl));
}

bool blocklist_contains(const BlockList *bl, const wchar_t *path)
{
    if (!bl || !path || !path[0]) return false;
    for (int i = 0; i < bl->count; i++) {
        if (_wcsicmp(bl->entries[i].path, path) == 0) return true;
    }
    return false;
}

bool blocklist_add(BlockList *bl, const wchar_t *path, const wchar_t *name)
{
    if (!bl || !path || !path[0]) return false;
    if (blocklist_contains(bl, path)) return false;
    if (bl->count >= MAX_BLOCKED_ENTRIES) return false;

    BlockEntry *e = &bl->entries[bl->count];
    memset(e, 0, sizeof(*e));
    wcsncpy_s(e->path, MAX_PATH, path, _TRUNCATE);
    if (name) wcsncpy_s(e->name, 260, name, _TRUNCATE);
    bl->count++;
    return true;
}

bool blocklist_remove_at(BlockList *bl, int index)
{
    if (!bl || index < 0 || index >= bl->count) return false;
    for (int i = index; i < bl->count - 1; i++)
        bl->entries[i] = bl->entries[i + 1];
    bl->count--;
    return true;
}

void blocklist_load_from(BlockList *bl, const wchar_t *json_path)
{
    if (!bl) return;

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

    bl->count = 0;

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (bl->count >= MAX_BLOCKED_ENTRIES) break;

        cJSON *jp = cJSON_GetObjectItemCaseSensitive(item, "path");
        cJSON *jn = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (!cJSON_IsString(jp)) continue;

        wchar_t *wp = utf8_to_wchar(jp->valuestring);
        if (!wp || !wp[0]) { free(wp); continue; }

        BlockEntry *e = &bl->entries[bl->count];
        memset(e, 0, sizeof(*e));
        wcsncpy_s(e->path, MAX_PATH, wp, _TRUNCATE);
        free(wp);

        if (cJSON_IsString(jn)) {
            wchar_t *wn = utf8_to_wchar(jn->valuestring);
            if (wn) { wcsncpy_s(e->name, 260, wn, _TRUNCATE); free(wn); }
        }

        bl->count++;
    }

    cJSON_Delete(root);
}

void blocklist_load(BlockList *bl)
{
    wchar_t json_path[MAX_PATH];
    if (!bl_get_json_path(json_path, MAX_PATH)) return;
    blocklist_load_from(bl, json_path);
}

void blocklist_save_to(const BlockList *bl, const wchar_t *json_path)
{
    if (!bl) return;

    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");

    for (int i = 0; i < bl->count; i++) {
        const BlockEntry *e = &bl->entries[i];
        cJSON *obj = cJSON_CreateObject();
        char *up = wchar_to_utf8(e->path);
        char *un = wchar_to_utf8(e->name);
        if (up) { cJSON_AddStringToObject(obj, "path", up); free(up); }
        if (un) { cJSON_AddStringToObject(obj, "name", un); free(un); }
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

void blocklist_save(const BlockList *bl)
{
    wchar_t json_path[MAX_PATH];
    if (!bl_get_json_path(json_path, MAX_PATH)) return;

    /* Ensure %APPDATA%\fren exists (mirrors query_memory_save). */
    wchar_t dir[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, dir))) {
        wcsncat_s(dir, MAX_PATH, L"\\fren", _TRUNCATE);
        CreateDirectoryW(dir, NULL);
    }

    blocklist_save_to(bl, json_path);
}
