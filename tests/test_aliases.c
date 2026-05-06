#include <stdio.h>
#include <string.h>
#include "aliases.h"
#include "search.h"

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

int test_aliases_run(void)
{
    int fails = 0;
    printf("[aliases]\n");

    fails += test_init_zero_count();
    fails += test_match_name_then_path();
    fails += test_load_defaults_from_text();

    printf("[aliases] %d failures\n\n", fails);
    return fails;
}
