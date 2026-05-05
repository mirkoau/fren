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

bool alias_matches_entry(const Alias *alias, const struct IndexEntry *entry)
{
    (void)alias; (void)entry;
    return false;
}

bool aliases_add_user(AliasData *ad, const wchar_t *key, const wchar_t *target)
{
    (void)ad; (void)key; (void)target;
    return false;
}

bool aliases_remove_at(AliasData *ad, int index) { (void)ad; (void)index; return false; }
void aliases_restore_defaults(AliasData *ad)     { (void)ad; }
