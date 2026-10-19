#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "aliases.h"
#include "search.h"

/* Internal helper exposed for tests via direct linkage. */
void parse_defaults_json(AliasData *ad, const char *json_text);

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_init_zero_count(void)
{
    int fails = 0;
    printf("  test_init_zero_count...\n");

    AliasData ad;
    aliases_init(&ad);
    ASSERT(ad.count == 0, "init -> count == 0");
    ASSERT(alias_lookup(&ad, L"ff") == NULL, "empty lookup -> NULL");

    return fails;
}

static int test_match_name_then_path(void)
{
    int fails = 0;
    printf("  test_match_name_then_path...\n");

    Alias a = { .key = L"ff", .target = L"Firefox" };

    IndexEntry e_name = {0};
    wcscpy(e_name.name, L"Mozilla Firefox");
    wcscpy(e_name.path, L"C:\\Program Files\\nope.exe");
    ASSERT(alias_matches_entry(&a, &e_name), "name contains target -> match");

    IndexEntry e_path = {0};
    wcscpy(e_path.name, L"Browser");
    wcscpy(e_path.path, L"C:\\Program Files\\Mozilla Firefox\\firefox.exe");
    ASSERT(alias_matches_entry(&a, &e_path), "path contains target -> match");

    IndexEntry e_neither = {0};
    wcscpy(e_neither.name, L"Notepad");
    wcscpy(e_neither.path, L"C:\\Windows\\notepad.exe");
    ASSERT(!alias_matches_entry(&a, &e_neither), "no contain -> no match");

    /* Case insensitive */
    Alias a_lower = { .key = L"ff", .target = L"firefox" };
    IndexEntry e_upper = {0};
    wcscpy(e_upper.name, L"FIREFOX");
    ASSERT(alias_matches_entry(&a_lower, &e_upper), "case-insensitive match");

    return fails;
}

static int test_load_defaults_from_text(void)
{
    int fails = 0;
    printf("  test_load_defaults_from_text...\n");

    const char *json =
        "[ { \"key\": \"ff\", \"target\": \"Firefox\" },"
        "  { \"key\": \"vsc\", \"target\": \"Visual Studio Code\" } ]";

    AliasData ad;
    aliases_init(&ad);
    aliases_load_from(&ad, json, NULL);

    ASSERT(ad.count == 2, "two defaults loaded");
    const Alias *a = alias_lookup(&ad, L"ff");
    ASSERT(a != NULL, "ff present");
    if (a) {
        ASSERT(wcscmp(a->target, L"Firefox") == 0, "ff target = Firefox");
        ASSERT(a->user_added == false, "default is not user-added");
        ASSERT(a->tombstoned == false, "default is not tombstoned");
    }
    return fails;
}

static int test_user_save_load_roundtrip(void)
{
    int fails = 0;
    printf("  test_user_save_load_roundtrip...\n");

    /* Resolve a writable path under %TEMP% to avoid trampling production state. */
    wchar_t tmpdir[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpdir);
    wchar_t json_path[MAX_PATH];
    _snwprintf(json_path, MAX_PATH, L"%sfren_aliases_test.json", tmpdir);
    DeleteFileW(json_path);

    /* Build a synthetic AliasData containing one default ("ff" -> Firefox)
     * a user entry, and a tombstone, then save and reload from the file. */
    AliasData a;
    aliases_init(&a);
    parse_defaults_json(&a,
        "[ { \"key\": \"ff\", \"target\": \"Firefox\" },"
        "  { \"key\": \"oldkey\", \"target\": \"Junk\" } ]");
    /* Mark second default tombstoned, add a user entry. */
    a.entries[1].tombstoned = true;
    aliases_add_user(&a, L"pw", L"Proton Pass");

    ASSERT(aliases_save_to(&a, json_path), "save_to ok");

    AliasData b;
    aliases_init(&b);
    aliases_load_from(&b,
        "[ { \"key\": \"ff\", \"target\": \"Firefox\" },"
        "  { \"key\": \"oldkey\", \"target\": \"Junk\" } ]",
        json_path);

    /* "ff" present, not tombstoned. */
    const Alias *ff = alias_lookup(&b, L"ff");
    ASSERT(ff != NULL && wcscmp(ff->target, L"Firefox") == 0, "ff survives");

    /* "oldkey" tombstoned -> alias_lookup returns NULL. */
    ASSERT(alias_lookup(&b, L"oldkey") == NULL, "oldkey tombstoned -> NULL");

    /* User entry "pw" survived. */
    const Alias *pw = alias_lookup(&b, L"pw");
    ASSERT(pw != NULL && wcscmp(pw->target, L"Proton Pass") == 0, "pw round-trip");
    if (pw) ASSERT(pw->user_added, "pw is user_added");

    DeleteFileW(json_path);
    return fails;
}

static int test_user_overrides_default_on_collision(void)
{
    int fails = 0;
    printf("  test_user_overrides_default_on_collision...\n");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]");
    aliases_add_user(&ad, L"ff", L"FastForward");

    const Alias *a = alias_lookup(&ad, L"ff");
    ASSERT(a != NULL, "ff still resolvable");
    if (a) ASSERT(wcscmp(a->target, L"FastForward") == 0,
                  "user override wins on key collision");
    return fails;
}

static int test_overlong_default_rejected_not_truncated(void)
{
    int fails = 0;
    printf("  test_overlong_default_rejected_not_truncated...\n");

    /* 40-char key exceeds ALIAS_KEY_MAX (32): a truncated copy would be a
     * different, unintended key, so the whole alias must be dropped. */
    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad,
        "[ { \"key\": \"abcdefghijabcdefghijabcdefghijabcdefghij\", \"target\": \"X\" },"
        "  { \"key\": \"ok\", \"target\": \"Y\" } ]");
    ASSERT(ad.count == 1, "only the in-range alias is kept");
    ASSERT(alias_lookup(&ad, L"abcdefghijabcdefghijabcdefghija") == NULL,
           "no truncated key was created");
    return fails;
}

static int test_malformed_user_json_is_ignored(void)
{
    int fails = 0;
    printf("  test_malformed_user_json_is_ignored...\n");

    wchar_t tmpdir[MAX_PATH], json_path[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpdir);
    _snwprintf(json_path, MAX_PATH, L"%sfren_aliases_bad.json", tmpdir);
    FILE *f = _wfopen(json_path, L"w");
    fputs("{ this is not valid json", f);
    fclose(f);

    AliasData ad;
    aliases_init(&ad);
    aliases_load_from(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]", json_path);
    ASSERT(ad.count == 1, "defaults loaded; bad user JSON ignored");
    DeleteFileW(json_path);
    return fails;
}

static int test_restore_defaults_clears_overrides(void)
{
    int fails = 0;
    printf("  test_restore_defaults_clears_overrides...\n");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad,
        "[ { \"key\": \"ff\", \"target\": \"Firefox\" },"
        "  { \"key\": \"vsc\", \"target\": \"Visual Studio Code\" } ]");
    aliases_add_user(&ad, L"ff", L"FastForward");  /* shadows default */
    aliases_add_user(&ad, L"pw", L"Proton Pass");  /* user-only, must survive */
    ad.entries[1].tombstoned = true;               /* tombstone vsc default */

    aliases_restore_defaults(&ad);

    const Alias *ff = alias_lookup(&ad, L"ff");
    ASSERT(ff != NULL && !ff->user_added &&
           wcscmp(ff->target, L"Firefox") == 0, "ff back to default");
    const Alias *vsc = alias_lookup(&ad, L"vsc");
    ASSERT(vsc != NULL, "vsc tombstone cleared");
    const Alias *pw = alias_lookup(&ad, L"pw");
    ASSERT(pw != NULL, "user-only entry pw survives restore");
    return fails;
}

static int test_commit_new_appends_user(void)
{
    int fails = 0;
    printf("  test_commit_new_appends_user...\n");

    AliasData ad;
    aliases_init(&ad);
    /* index out of range -> brand-new entry */
    ASSERT(aliases_commit_edit(&ad, -1, L"gh", L"GitHub Desktop"), "commit new ok");
    const Alias *a = alias_lookup(&ad, L"gh");
    ASSERT(a != NULL, "gh present after commit");
    if (a) {
        ASSERT(wcscmp(a->target, L"GitHub Desktop") == 0, "gh target set");
        ASSERT(a->user_added, "gh is user_added");
    }
    /* validation: empty key/target rejected, no mutation */
    ASSERT(!aliases_commit_edit(&ad, -1, L"", L"x"), "empty key rejected");
    ASSERT(!aliases_commit_edit(&ad, -1, L"x", L""), "empty target rejected");
    return fails;
}

static int test_commit_default_same_key_overrides(void)
{
    int fails = 0;
    printf("  test_commit_default_same_key_overrides...\n");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]");

    /* Edit the default at index 0, SAME key, new target. */
    int idx = -1;
    for (int i = 0; i < ad.count; i++) if (wcscmp(ad.entries[i].key, L"ff") == 0) idx = i;
    ASSERT(idx >= 0, "found ff default");
    ASSERT(aliases_commit_edit(&ad, idx, L"ff", L"FastForward"), "same-key edit ok");

    /* Observable contract: key still active, new target wins. */
    const Alias *a = alias_lookup(&ad, L"ff");
    ASSERT(a != NULL && wcscmp(a->target, L"FastForward") == 0, "ff overridden in place");
    return fails;
}

static int test_commit_default_key_change_tombstones_old(void)
{
    int fails = 0;
    printf("  test_commit_default_key_change_tombstones_old...\n");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]");

    int idx = -1;
    for (int i = 0; i < ad.count; i++) if (wcscmp(ad.entries[i].key, L"ff") == 0) idx = i;
    ASSERT(aliases_commit_edit(&ad, idx, L"fx", L"Firefox"), "key-change edit ok");

    ASSERT(alias_lookup(&ad, L"ff") == NULL, "old key ff no longer active (tombstoned)");
    const Alias *fx = alias_lookup(&ad, L"fx");
    ASSERT(fx != NULL && wcscmp(fx->target, L"Firefox") == 0, "new key fx active");
    return fails;
}

static int test_commit_user_key_change_removes_old(void)
{
    int fails = 0;
    printf("  test_commit_user_key_change_removes_old...\n");

    AliasData ad;
    aliases_init(&ad);
    aliases_add_user(&ad, L"pw", L"Proton Pass");
    int idx = -1;
    for (int i = 0; i < ad.count; i++) if (wcscmp(ad.entries[i].key, L"pw") == 0) idx = i;

    ASSERT(aliases_commit_edit(&ad, idx, L"pp", L"Proton Pass"), "user key-change ok");
    ASSERT(alias_lookup(&ad, L"pw") == NULL, "old user key pw removed");
    const Alias *pp = alias_lookup(&ad, L"pp");
    ASSERT(pp != NULL && pp->user_added, "new user key pp present");
    return fails;
}

int test_aliases_run(void)
{
    int fails = 0;
    printf("[aliases]\n");

    fails += test_init_zero_count();
    fails += test_match_name_then_path();
    fails += test_load_defaults_from_text();
    fails += test_user_save_load_roundtrip();
    fails += test_user_overrides_default_on_collision();
    fails += test_malformed_user_json_is_ignored();
    fails += test_restore_defaults_clears_overrides();
    fails += test_commit_new_appends_user();
    fails += test_commit_default_same_key_overrides();
    fails += test_commit_default_key_change_tombstones_old();
    fails += test_commit_user_key_change_removes_old();
    fails += test_overlong_default_rejected_not_truncated();

    printf("[aliases] %d failures\n\n", fails);
    return fails;
}
