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

void aliases_load_from(AliasData *ad, const char *defaults_json, const wchar_t *user_json_path)
{
    (void)ad; (void)defaults_json; (void)user_json_path;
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
