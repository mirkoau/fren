#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>
#include <windows.h>
#include "blocklist.h"
#include "search.h"
#include "search_test_util.h"
#include "query_memory.h"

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

    BlockList bl;
    blocklist_init(&bl);
    ASSERT(bl.count == 0, "init -> count == 0");
    ASSERT(!blocklist_contains(&bl, L"C:\\anything.exe"), "empty -> not contained");
    ASSERT(!blocklist_contains(NULL, L"C:\\x.exe"), "NULL list -> false");

    return fails;
}

static int test_add_contains_dedup(void)
{
    int fails = 0;
    printf("  test_add_contains_dedup...\n");

    BlockList bl;
    blocklist_init(&bl);

    ASSERT(blocklist_add(&bl, L"C:\\a\\app.lnk", L"App"), "add returns true");
    ASSERT(bl.count == 1, "count == 1 after add");
    ASSERT(blocklist_contains(&bl, L"C:\\a\\app.lnk"), "added path is contained");

    /* Case-insensitive match (paths compare like everywhere else). */
    ASSERT(blocklist_contains(&bl, L"c:\\A\\APP.LNK"), "contains is case-insensitive");

    /* Duplicate add is a no-op. */
    ASSERT(!blocklist_add(&bl, L"C:\\a\\app.lnk", L"App"), "duplicate add -> false");
    ASSERT(bl.count == 1, "duplicate does not grow the list");

    /* Empty path rejected. */
    ASSERT(!blocklist_add(&bl, L"", L"x"), "empty path -> false");

    return fails;
}

static int test_remove_at(void)
{
    int fails = 0;
    printf("  test_remove_at...\n");

    BlockList bl;
    blocklist_init(&bl);
    blocklist_add(&bl, L"C:\\one.exe",   L"One");
    blocklist_add(&bl, L"C:\\two.exe",   L"Two");
    blocklist_add(&bl, L"C:\\three.exe", L"Three");

    ASSERT(!blocklist_remove_at(&bl, 5), "out-of-range remove -> false");
    ASSERT(blocklist_remove_at(&bl, 1), "remove middle -> true");
    ASSERT(bl.count == 2, "count drops to 2");
    ASSERT(!blocklist_contains(&bl, L"C:\\two.exe"), "removed entry gone");
    ASSERT(blocklist_contains(&bl, L"C:\\one.exe"), "first survives");
    ASSERT(blocklist_contains(&bl, L"C:\\three.exe"), "tail shifted down, still present");

    return fails;
}

static int test_save_load_roundtrip(void)
{
    int fails = 0;
    printf("  test_save_load_roundtrip...\n");

    wchar_t tmpdir[MAX_PATH], json_path[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpdir);
    _snwprintf(json_path, MAX_PATH, L"%sfren_blocklist_test.json", tmpdir);
    DeleteFileW(json_path);

    BlockList a;
    blocklist_init(&a);
    blocklist_add(&a, L"C:\\Users\\me\\Firefox Web Apps\\Eckeroline Youtuwww.lnk",
                  L"Eckeroline Youtuwww");
    blocklist_add(&a, L"shell:AppsFolder\\Foo_abc!App", L"Foo");
    blocklist_save_to(&a, json_path);

    BlockList b;
    blocklist_init(&b);
    blocklist_load_from(&b, json_path);

    ASSERT(b.count == 2, "two entries reloaded");
    ASSERT(blocklist_contains(&b,
        L"C:\\Users\\me\\Firefox Web Apps\\Eckeroline Youtuwww.lnk"),
        "lnk path survives round-trip");
    ASSERT(blocklist_contains(&b, L"shell:AppsFolder\\Foo_abc!App"),
        "uri path survives round-trip");
    /* Display name preserved. */
    bool name_ok = false;
    for (int i = 0; i < b.count; i++)
        if (wcscmp(b.entries[i].name, L"Eckeroline Youtuwww") == 0) name_ok = true;
    ASSERT(name_ok, "display name survives round-trip");

    DeleteFileW(json_path);
    return fails;
}

static int test_search_skips_blocked(void)
{
    int fails = 0;
    printf("  test_search_skips_blocked...\n");

    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Firefox");
    wcscpy(entries[0].path, L"C:\\apps\\firefox.exe");
    entries[0].type = INDEX_TYPE_APP;
    wcscpy(entries[1].name, L"Firefox Nightly");
    wcscpy(entries[1].path, L"C:\\apps\\nightly.exe");
    entries[1].type = INDEX_TYPE_APP;

    SearchResult results[MAX_RESULTS];

    /* No blocklist: both match. */
    int n = search_query_ek(L"firefox", entries, 2, NULL, NULL, NULL, NULL, results);
    ASSERT(n == 2, "both match without blocklist");

    /* Block the first: only the second should remain. */
    BlockList bl;
    blocklist_init(&bl);
    blocklist_add(&bl, L"C:\\apps\\firefox.exe", L"Firefox");

    n = search_query_ek(L"firefox", entries, 2, NULL, NULL, NULL, &bl, results);
    ASSERT(n == 1, "blocked entry is filtered out");
    if (n >= 1)
        ASSERT(wcscmp(entries[results[0].index].name, L"Firefox Nightly") == 0,
               "remaining result is the unblocked entry");

    return fails;
}

static int test_blocked_pin_not_resurrected(void)
{
    int fails = 0;
    printf("  test_blocked_pin_not_resurrected...\n");

    /* An entry that doesn't match the query but has a query_memory pin would
     * normally be resurrected. If it's blocked, the pin must not bring it back. */
    IndexEntry entries[1];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Some Unrelated App");
    wcscpy(entries[0].path, L"C:\\fake\\unrelated.exe");
    entries[0].type = INDEX_TYPE_APP;

    /* QueryMemory is ~4.9 MB — must be heap-allocated, not on the stack.
     * Populate the pin in-memory (not via query_memory_record_at, which would
     * write to %APPDATA%\fren\query_memory.json and stomp real user data). */
    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) return fails;
    query_memory_init(qm);
    wcscpy(qm->entries[0].query, L"xyzpin");
    wcscpy(qm->entries[0].path, entries[0].path);
    qm->entries[0].timestamps[0] = (ULONGLONG)time(NULL);
    qm->entries[0].count = 1;
    qm->count = 1;

    SearchResult results[MAX_RESULTS];

    /* Pin alone resurrects it. */
    int n = search_query_ek(L"xyzpin", entries, 1, NULL, qm, NULL, NULL, results);
    ASSERT(n == 1, "pin resurrects the entry when not blocked");

    /* Blocked: pin must not resurrect. */
    BlockList bl;
    blocklist_init(&bl);
    blocklist_add(&bl, entries[0].path, entries[0].name);
    n = search_query_ek(L"xyzpin", entries, 1, NULL, qm, NULL, &bl, results);
    ASSERT(n == 0, "blocked entry is not resurrected by a stale pin");

    free(qm);
    return fails;
}

static int test_hash_set_membership(void)
{
    int fails = 0;
    printf("  test_hash_set_membership...\n");

    BlockList *bl = (BlockList *)malloc(sizeof(BlockList));
    blocklist_init(bl);
    wchar_t p[MAX_PATH];
    for (int i = 0; i < MAX_BLOCKED_ENTRIES; i++) {
        swprintf(p, MAX_PATH, L"C:\\apps\\app%d.exe", i);
        ASSERT(blocklist_add(bl, p, L"x"), "add fills to capacity");
    }
    ASSERT(blocklist_contains(bl, L"c:\\APPS\\APP137.EXE"), "case-insensitive hit");
    ASSERT(!blocklist_contains(bl, L"C:\\apps\\app999.exe"), "miss");

    /* Removing from the middle keeps every other entry reachable. */
    ASSERT(blocklist_remove_at(bl, 100), "remove");
    ASSERT(!blocklist_contains(bl, L"C:\\apps\\app100.exe"), "removed entry gone");
    int found = 0;
    for (int i = 0; i < MAX_BLOCKED_ENTRIES; i++) {
        if (i == 100) continue;
        swprintf(p, MAX_PATH, L"C:\\apps\\app%d.exe", i);
        if (blocklist_contains(bl, p)) found++;
    }
    ASSERT(found == MAX_BLOCKED_ENTRIES - 1, "all remaining entries still found");

    blocklist_clear(bl);
    ASSERT(!blocklist_contains(bl, L"C:\\apps\\app1.exe"), "clear empties the set");
    free(bl);
    return fails;
}

static int test_uninstaller_filter(void)
{
    int fails = 0;
    printf("  test_uninstaller_filter...\n");

    ASSERT(blocklist_is_uninstaller(L"Uninstall Foo", L"C:\\a\\foo.lnk"), "english 'Uninstall'");
    ASSERT(blocklist_is_uninstaller(L"FOO UNINSTALLER", L"C:\\a\\x.exe"), "case-insensitive 'Uninstaller'");
    ASSERT(blocklist_is_uninstaller(L"Foo deinstallieren", NULL), "german");
    ASSERT(blocklist_is_uninstaller(L"D\u00e9sinstaller Foo", NULL), "french with accent folded");
    ASSERT(blocklist_is_uninstaller(L"Desinstalar Foo", NULL), "spanish");
    ASSERT(blocklist_is_uninstaller(L"Disinstalla Foo", NULL), "italian");
    ASSERT(blocklist_is_uninstaller(L"Foo verwijderen", NULL), "dutch");
    ASSERT(blocklist_is_uninstaller(L"\u0423\u0434\u0430\u043b\u0438\u0442\u044c Foo", NULL), "russian (case-folded)");
    ASSERT(blocklist_is_uninstaller(L"\u5378\u8f7d Foo", NULL), "chinese");
    ASSERT(blocklist_is_uninstaller(L"\u30a2\u30f3\u30a4\u30f3\u30b9\u30c8\u30fc\u30eb Foo", NULL), "japanese");
    ASSERT(blocklist_is_uninstaller(L"Foo", L"C:\\Program Files\\Foo\\unins000.exe"), "unins0 exe prefix");
    ASSERT(blocklist_is_uninstaller(L"Setup", L"C:\\x\\Uninstall.exe"), "exe base name contains 'uninstall'");

    ASSERT(!blocklist_is_uninstaller(L"Firefox", L"C:\\apps\\firefox.exe"), "ordinary app kept");
    ASSERT(!blocklist_is_uninstaller(L"Union Settings", L"C:\\apps\\union.exe"), "'unin' alone is not enough");
    ASSERT(!blocklist_is_uninstaller(L"", NULL), "empty -> false");
    return fails;
}

int test_blocklist_run(void)
{
    int fails = 0;
    printf("[blocklist]\n");

    fails += test_init_zero_count();
    fails += test_add_contains_dedup();
    fails += test_remove_at();
    fails += test_save_load_roundtrip();
    fails += test_search_skips_blocked();
    fails += test_blocked_pin_not_resurrected();
    fails += test_hash_set_membership();
    fails += test_uninstaller_filter();

    printf("[blocklist] %d failures\n\n", fails);
    return fails;
}
