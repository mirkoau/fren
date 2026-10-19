#ifndef FREN_ALIASES_H
#define FREN_ALIASES_H

#include <windows.h>
#include <stdbool.h>

#define MAX_ALIASES       256
#define ALIAS_KEY_MAX      32
#define ALIAS_TARGET_MAX  260

#define ALIASES_FILE      L"aliases.json"   /* in the fren data dir */

/* Forward decl to avoid pulling search.h into aliases.h */
struct IndexEntry;

typedef struct {
    wchar_t key[ALIAS_KEY_MAX];
    wchar_t target[ALIAS_TARGET_MAX];
    bool user_added;
    bool tombstoned;
} Alias;

typedef struct AliasData {
    Alias entries[MAX_ALIASES];
    int count;
    SRWLOCK lock;
} AliasData;

/* Lifecycle */
void aliases_init(AliasData *ad);

/* Build the merged set: load embedded defaults from RT_RCDATA via hInstance,
 * then overlay %APPDATA%\fren\aliases.json (user + tombstones).
 * hInstance may be NULL in tests; defaults will be skipped. */
void aliases_load(AliasData *ad, HINSTANCE hInstance);

/* Same as aliases_load but reads from explicit JSON paths instead of %APPDATA%
 * and embedded resource. Either may be NULL. Used in tests. */
void aliases_load_from(AliasData *ad,
                       const char *defaults_json,    /* nullable; raw JSON text */
                       const wchar_t *user_json_path /* nullable */);

/* Save user_aliases + tombstones to %APPDATA%\fren\aliases.json.
 * Defaults are not written; only entries with user_added=true and the keys
 * of tombstoned defaults are persisted. */
bool aliases_save(const AliasData *ad);
bool aliases_save_to(const AliasData *ad, const wchar_t *path);

/* Lookup: exact lowercase match on the full query. Returns NULL if no
 * non-tombstoned alias key matches. Caller must hold the read lock if
 * the data may change concurrently. */
const Alias *alias_lookup(const AliasData *ad, const wchar_t *query_lower);

/* Match: case-insensitive substring of alias->target against entry->name,
 * falling back to entry->path. Returns true on match. */
bool alias_matches_entry(const Alias *alias, const struct IndexEntry *entry);

/* Mutating helpers used by the settings dialog (no lock held internally —
 * callers should serialise). */
bool aliases_add_user(AliasData *ad, const wchar_t *key, const wchar_t *target);
bool aliases_remove_at(AliasData *ad, int index);   /* tombstones default, else removes outright */
void aliases_restore_defaults(AliasData *ad);       /* clears tombstones, removes user entries that shadow defaults */

/* Commit an add/edit from the settings inline editor. `index` identifies the
 * row being edited (<0 or out of range = brand-new). Key unchanged -> override
 * target; key changed -> remove old (tombstone default / delete user) then add
 * new. Returns false on validation failure (empty/too-long key or target). */
bool aliases_commit_edit(AliasData *ad, int index,
                         const wchar_t *new_key, const wchar_t *new_target);

#endif /* FREN_ALIASES_H */
