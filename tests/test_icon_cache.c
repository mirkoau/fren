#include <stdio.h>
#include <stdlib.h>
#include "icon_util.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_hash_case_insensitive(void)
{
    int fails = 0;
    printf("  test_hash_case_insensitive...\n");
    ASSERT(icon_path_hash(L"C:\\A.exe") == icon_path_hash(L"c:\\a.EXE"), "hash ignores case");
    ASSERT(icon_path_hash(L"C:\\A.exe") != icon_path_hash(L"C:\\B.exe"), "different paths differ");
    return fails;
}

static int test_lru_keeps_hot_entry(void)
{
    int fails = 0;
    printf("  test_lru_keeps_hot_entry...\n");
    IconCache *c = (IconCache *)malloc(sizeof(IconCache));
    icon_cache_init(c);
    wchar_t p[MAX_PATH], hot[MAX_PATH];
    swprintf(hot, MAX_PATH, L"C:\\fake\\app%d.exe", 0);
    icon_cache_put(c, hot, NULL);
    for (int i = 1; i < 600; i++) {
        swprintf(p, MAX_PATH, L"C:\\fake\\app%d.exe", i);
        icon_cache_put(c, p, NULL);
        if (i % 10 == 0) icon_cache_put(c, hot, NULL);   /* touch */
    }
    ASSERT(icon_cache_contains(c, hot), "hot entry survives eviction");
    ASSERT(icon_cache_contains(c, L"C:\\FAKE\\APP599.EXE"), "newest present (case-insensitive)");
    ASSERT(!icon_cache_contains(c, L"C:\\fake\\app1.exe"), "cold old entry evicted");
    ASSERT(c->count == ICON_CACHE_CAP, "cache is full, not over");
    icon_cache_free(c);
    free(c);
    return fails;
}

int test_icon_cache_run(void)
{
    printf("[icon_cache]\n");
    int fails = test_hash_case_insensitive() + test_lru_keeps_hot_entry();
    printf("[icon_cache] %d failures\n", fails);
    return fails;
}
