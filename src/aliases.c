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

static void parse_defaults_json(AliasData *ad, const char *json_text)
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

void aliases_load_from(AliasData *ad, const char *defaults_json, const wchar_t *user_json_path)
{
    parse_defaults_json(ad, defaults_json);
    /* User overlay implemented in Task 4. */
    (void)user_json_path;
}

bool aliases_save(const AliasData *ad)        { (void)ad; return false; }
bool aliases_save_to(const AliasData *ad, const wchar_t *p) { (void)ad; (void)p; return false; }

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
    (void)ad; (void)key; (void)target;
    return false;
}

bool aliases_remove_at(AliasData *ad, int index) { (void)ad; (void)index; return false; }
void aliases_restore_defaults(AliasData *ad)     { (void)ad; }
