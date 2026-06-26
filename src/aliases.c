#include "aliases.h"
#include "search.h"
#include "cJSON.h"
#include <wchar.h>
#include <wctype.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <shlobj.h>

void aliases_init(AliasData *ad)
{
    memset(ad, 0, sizeof(*ad));
    InitializeSRWLock(&ad->lock);
}

void aliases_load(AliasData *ad, HINSTANCE hInstance)
{
    (void)ad; (void)hInstance;
    /* Filled in by Tasks 3-5. */
}

static void wcs_to_lower_buf(const wchar_t *src, wchar_t *dst, int dst_max)
{
    int i = 0;
    if (src == NULL || dst_max <= 0) { if (dst_max > 0) dst[0] = L'\0'; return; }
    for (; i < dst_max - 1 && src[i]; i++) dst[i] = (wchar_t)towlower(src[i]);
    dst[i] = L'\0';
}

static bool contains_ci(const wchar_t *haystack, const wchar_t *needle_lower)
{
    if (haystack == NULL || needle_lower == NULL) return false;
    if (haystack[0] == L'\0' || needle_lower[0] == L'\0') return false;
    wchar_t hbuf[1024];
    wcs_to_lower_buf(haystack, hbuf, 1024);
    return wcsstr(hbuf, needle_lower) != NULL;
}

static void utf8_to_wide_buf(const char *s, wchar_t *dst, int dst_max)
{
    if (dst_max <= 0) return;
    if (s == NULL) { dst[0] = L'\0'; return; }
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, dst, dst_max);
    if (n <= 0) dst[0] = L'\0';
    dst[dst_max - 1] = L'\0';
}

static void normalise_key_lower(wchar_t *key)
{
    for (int i = 0; key[i]; i++) key[i] = (wchar_t)towlower(key[i]);
}

static bool ad_has_key(const AliasData *ad, const wchar_t *key_lower)
{
    for (int i = 0; i < ad->count; i++)
        if (wcscmp(ad->entries[i].key, key_lower) == 0) return true;
    return false;
}

void parse_defaults_json(AliasData *ad, const char *json_text)
{
    if (json_text == NULL || ad->count >= MAX_ALIASES) return;
    cJSON *root = cJSON_Parse(json_text);
    if (root == NULL || !cJSON_IsArray(root)) { cJSON_Delete(root); return; }

    int n = cJSON_GetArraySize(root);
    for (int i = 0; i < n && ad->count < MAX_ALIASES; i++) {
        cJSON *item = cJSON_GetArrayItem(root, i);
        if (!cJSON_IsObject(item)) continue;
        cJSON *k = cJSON_GetObjectItem(item, "key");
        cJSON *t = cJSON_GetObjectItem(item, "target");
        if (!cJSON_IsString(k) || !cJSON_IsString(t)) continue;

        Alias *a = &ad->entries[ad->count];
        memset(a, 0, sizeof(*a));
        utf8_to_wide_buf(k->valuestring, a->key, ALIAS_KEY_MAX);
        utf8_to_wide_buf(t->valuestring, a->target, ALIAS_TARGET_MAX);
        normalise_key_lower(a->key);
        if (a->key[0] == L'\0' || a->target[0] == L'\0') continue;
        if (ad_has_key(ad, a->key)) continue;
        a->user_added = false;
        a->tombstoned = false;
        ad->count++;
    }
    cJSON_Delete(root);
}

static bool aliases_user_path(wchar_t *out, size_t cch)
{
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, out)))
        return false;
    wcsncat_s(out, cch, L"\\fren\\aliases.json", _TRUNCATE);
    return true;
}

static char *wide_to_utf8_alloc(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *buf = (char *)malloc(n);
    if (!buf) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, n, NULL, NULL);
    return buf;
}

void aliases_load_from(AliasData *ad, const char *defaults_json, const wchar_t *user_json_path)
{
    parse_defaults_json(ad, defaults_json);

    if (user_json_path == NULL) return;
    FILE *f = _wfopen(user_json_path, L"r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) { fclose(f); return; }
    char *buf = (char *)malloc((size_t)len + 1);
    if (!buf) { fclose(f); return; }
    size_t got = fread(buf, 1, (size_t)len, f);
    buf[got] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;  /* malformed -> defaults only, per spec */

    /* Tombstones first, so adding user entries afterward doesn't accidentally
     * step on a freshly-marked default. */
    cJSON *tomb = cJSON_GetObjectItem(root, "tombstoned_defaults");
    if (cJSON_IsArray(tomb)) {
        int n = cJSON_GetArraySize(tomb);
        for (int i = 0; i < n; i++) {
            cJSON *s = cJSON_GetArrayItem(tomb, i);
            if (!cJSON_IsString(s)) continue;
            wchar_t key_w[ALIAS_KEY_MAX];
            utf8_to_wide_buf(s->valuestring, key_w, ALIAS_KEY_MAX);
            normalise_key_lower(key_w);
            for (int j = 0; j < ad->count; j++) {
                if (!ad->entries[j].user_added &&
                    wcscmp(ad->entries[j].key, key_w) == 0) {
                    ad->entries[j].tombstoned = true;
                    break;
                }
            }
        }
    }

    cJSON *user = cJSON_GetObjectItem(root, "user_aliases");
    if (cJSON_IsArray(user)) {
        int n = cJSON_GetArraySize(user);
        for (int i = 0; i < n; i++) {
            cJSON *o = cJSON_GetArrayItem(user, i);
            if (!cJSON_IsObject(o)) continue;
            cJSON *k = cJSON_GetObjectItem(o, "key");
            cJSON *t = cJSON_GetObjectItem(o, "target");
            if (!cJSON_IsString(k) || !cJSON_IsString(t)) continue;
            wchar_t key_w[ALIAS_KEY_MAX], target_w[ALIAS_TARGET_MAX];
            utf8_to_wide_buf(k->valuestring, key_w, ALIAS_KEY_MAX);
            utf8_to_wide_buf(t->valuestring, target_w, ALIAS_TARGET_MAX);
            aliases_add_user(ad, key_w, target_w);
        }
    }

    cJSON_Delete(root);
}

bool aliases_save_to(const AliasData *ad, const wchar_t *path)
{
    if (ad == NULL || path == NULL) return false;

    /* Ensure parent dir exists. */
    wchar_t dir[MAX_PATH];
    wcsncpy(dir, path, MAX_PATH);
    dir[MAX_PATH - 1] = L'\0';
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) { *slash = L'\0'; CreateDirectoryW(dir, NULL); }

    cJSON *root = cJSON_CreateObject();
    cJSON *user_arr = cJSON_AddArrayToObject(root, "user_aliases");
    cJSON *tomb_arr = cJSON_AddArrayToObject(root, "tombstoned_defaults");

    for (int i = 0; i < ad->count; i++) {
        const Alias *a = &ad->entries[i];
        if (a->user_added) {
            cJSON *o = cJSON_CreateObject();
            char *k = wide_to_utf8_alloc(a->key);
            char *t = wide_to_utf8_alloc(a->target);
            if (k && t) {
                cJSON_AddStringToObject(o, "key", k);
                cJSON_AddStringToObject(o, "target", t);
                cJSON_AddItemToArray(user_arr, o);
            } else {
                cJSON_Delete(o);
            }
            free(k); free(t);
        } else if (a->tombstoned) {
            char *k = wide_to_utf8_alloc(a->key);
            if (k) cJSON_AddItemToArray(tomb_arr, cJSON_CreateString(k));
            free(k);
        }
    }

    char *json_str = cJSON_Print(root);
    cJSON_Delete(root);
    if (!json_str) return false;

    FILE *f = _wfopen(path, L"w");
    if (!f) { free(json_str); return false; }
    fputs(json_str, f);
    fclose(f);
    free(json_str);
    return true;
}

bool aliases_save(const AliasData *ad)
{
    wchar_t path[MAX_PATH];
    if (!aliases_user_path(path, MAX_PATH)) return false;
    return aliases_save_to(ad, path);
}

const Alias *alias_lookup(const AliasData *ad, const wchar_t *query_lower)
{
    if (ad == NULL || query_lower == NULL) return NULL;
    for (int i = 0; i < ad->count; i++) {
        if (ad->entries[i].tombstoned) continue;
        if (wcscmp(ad->entries[i].key, query_lower) == 0)
            return &ad->entries[i];
    }
    return NULL;
}

bool alias_matches_entry(const Alias *alias, const struct IndexEntry *entry)
{
    if (alias == NULL || entry == NULL) return false;
    wchar_t target_lower[ALIAS_TARGET_MAX];
    wcs_to_lower_buf(alias->target, target_lower, ALIAS_TARGET_MAX);
    if (target_lower[0] == L'\0') return false;
    if (contains_ci(entry->name, target_lower)) return true;
    if (contains_ci(entry->path, target_lower)) return true;
    return false;
}

bool aliases_add_user(AliasData *ad, const wchar_t *key, const wchar_t *target)
{
    if (ad == NULL || key == NULL || target == NULL) return false;
    if (key[0] == L'\0' || target[0] == L'\0') return false;
    if (wcslen(key) >= ALIAS_KEY_MAX) return false;
    if (wcslen(target) >= ALIAS_TARGET_MAX) return false;

    wchar_t key_lower[ALIAS_KEY_MAX];
    wcsncpy(key_lower, key, ALIAS_KEY_MAX);
    key_lower[ALIAS_KEY_MAX - 1] = L'\0';
    normalise_key_lower(key_lower);

    /* If a default already has this key, mark default tombstoned and add user
     * override (user_added=true). If a user entry with same key exists, update
     * its target in place. */
    for (int i = 0; i < ad->count; i++) {
        if (wcscmp(ad->entries[i].key, key_lower) == 0) {
            if (ad->entries[i].user_added) {
                wcsncpy(ad->entries[i].target, target, ALIAS_TARGET_MAX);
                ad->entries[i].target[ALIAS_TARGET_MAX - 1] = L'\0';
                ad->entries[i].tombstoned = false;
                return true;
            }
            /* Default with same key: tombstone it, then append a user override. */
            ad->entries[i].tombstoned = true;
            break;
        }
    }
    if (ad->count >= MAX_ALIASES) return false;
    Alias *a = &ad->entries[ad->count++];
    memset(a, 0, sizeof(*a));
    wcsncpy(a->key, key_lower, ALIAS_KEY_MAX);
    a->key[ALIAS_KEY_MAX - 1] = L'\0';
    wcsncpy(a->target, target, ALIAS_TARGET_MAX);
    a->target[ALIAS_TARGET_MAX - 1] = L'\0';
    a->user_added = true;
    a->tombstoned = false;
    return true;
}

bool aliases_remove_at(AliasData *ad, int index)
{
    if (ad == NULL || index < 0 || index >= ad->count) return false;
    if (ad->entries[index].user_added) {
        for (int j = index; j < ad->count - 1; j++) ad->entries[j] = ad->entries[j+1];
        memset(&ad->entries[ad->count - 1], 0, sizeof(Alias));
        ad->count--;
    } else {
        ad->entries[index].tombstoned = true;
    }
    return true;
}

void aliases_restore_defaults(AliasData *ad)
{
    if (ad == NULL) return;
    /* Clear tombstones on defaults; remove user entries that shadow defaults. */
    for (int i = 0; i < ad->count; i++)
        if (!ad->entries[i].user_added) ad->entries[i].tombstoned = false;

    int dst = 0;
    for (int src = 0; src < ad->count; src++) {
        if (ad->entries[src].user_added) {
            bool shadows_default = false;
            for (int j = 0; j < ad->count; j++) {
                if (j == src) continue;
                if (!ad->entries[j].user_added &&
                    wcscmp(ad->entries[j].key, ad->entries[src].key) == 0) {
                    shadows_default = true;
                    break;
                }
            }
            if (shadows_default) continue;
        }
        if (dst != src) ad->entries[dst] = ad->entries[src];
        dst++;
    }
    for (int i = dst; i < ad->count; i++) memset(&ad->entries[i], 0, sizeof(Alias));
    ad->count = dst;
}

bool aliases_commit_edit(AliasData *ad, int index,
                         const wchar_t *new_key, const wchar_t *new_target)
{
    if (ad == NULL || new_key == NULL || new_target == NULL) return false;
    if (new_key[0] == L'\0' || new_target[0] == L'\0') return false;
    if (wcslen(new_key) >= ALIAS_KEY_MAX) return false;
    if (wcslen(new_target) >= ALIAS_TARGET_MAX) return false;

    /* Lowercase the new key so the unchanged/changed comparison matches the
     * already-lowercased stored keys. */
    wchar_t key_lower[ALIAS_KEY_MAX];
    wcsncpy(key_lower, new_key, ALIAS_KEY_MAX);
    key_lower[ALIAS_KEY_MAX - 1] = L'\0';
    for (int i = 0; key_lower[i]; i++) key_lower[i] = (wchar_t)towlower(key_lower[i]);

    /* Brand-new row. */
    if (index < 0 || index >= ad->count)
        return aliases_add_user(ad, key_lower, new_target);

    /* Existing row: only remove-old when the key actually changed; otherwise
     * aliases_add_user overrides the target and keeps the key active. */
    if (wcscmp(ad->entries[index].key, key_lower) != 0) {
        if (!aliases_remove_at(ad, index)) return false;
    }
    return aliases_add_user(ad, key_lower, new_target);
}
