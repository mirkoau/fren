#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_paths.h"
#include "dedup.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static int test_clean_value(void)
{
    int fails = 0;
    printf("  test_clean_value...\n");
    wchar_t out[MAX_PATH];

    ASSERT(app_paths_clean_value(L"C:\\Apps\\tool.exe", out, MAX_PATH), "plain path");
    ASSERT(wcscmp(out, L"C:\\Apps\\tool.exe") == 0, "plain path unchanged");

    ASSERT(app_paths_clean_value(L"\"C:\\Program Files\\Tool\\tool.exe\"", out, MAX_PATH), "quoted path");
    ASSERT(wcscmp(out, L"C:\\Program Files\\Tool\\tool.exe") == 0, "quotes stripped");

    ASSERT(app_paths_clean_value(L"\"C:\\Program Files\\Tool\\tool.exe\" --flag \"x y\"", out, MAX_PATH),
           "quoted path with args");
    ASSERT(wcscmp(out, L"C:\\Program Files\\Tool\\tool.exe") == 0, "args after the closing quote dropped");

    ASSERT(app_paths_clean_value(L"C:\\Apps\\tool.exe /silent", out, MAX_PATH), "unquoted path with args");
    ASSERT(wcscmp(out, L"C:\\Apps\\tool.exe") == 0, "unquoted args dropped");

    ASSERT(app_paths_clean_value(L"%ProgramFiles%\\Tool\\tool.exe", out, MAX_PATH), "env var path");
    ASSERT(wcschr(out, L'%') == NULL, "%ProgramFiles% expanded");
    ASSERT(wcsstr(out, L"\\Tool\\tool.exe") != NULL, "tail preserved after expansion");

    ASSERT(!app_paths_clean_value(L"", out, MAX_PATH), "empty rejected");
    ASSERT(!app_paths_clean_value(L"   ", out, MAX_PATH), "blank rejected");
    ASSERT(!app_paths_clean_value(L"\"\"", out, MAX_PATH), "empty quotes rejected");
    ASSERT(!app_paths_clean_value(NULL, out, MAX_PATH), "NULL rejected");

    wchar_t tiny[8];
    ASSERT(!app_paths_clean_value(L"C:\\Apps\\tool.exe", tiny, 8), "too-small buffer rejected");
    return fails;
}

static int test_scan_smoke(void)
{
    int fails = 0;
    printf("  test_scan_smoke...\n");
    Segment seg;
    segment_init(&seg);
    DedupSet *dedup = dedup_create();
    app_paths_scan(&seg, dedup);
    dedup_destroy(dedup);
    /* Every machine has some App Paths entries, but don't depend on that:
     * just check what was produced is well-formed. */
    for (int i = 0; i < seg.count; i++) {
        ASSERT(seg.entries[i].name[0] != L'\0', "entry has a name");
        ASSERT(wcslen(seg.entries[i].path) > 4, "entry has a path");
        ASSERT(seg.entries[i].type == INDEX_TYPE_APP, "entry is an app");
    }
    segment_free(&seg);
    return fails;
}

int test_app_paths_run(void)
{
    int fails = 0;
    printf("[app_paths]\n");
    fails += test_clean_value();
    fails += test_scan_smoke();
    printf("[app_paths] %d failures\n\n", fails);
    return fails;
}
