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

int test_aliases_run(void)
{
    int fails = 0;
    printf("[aliases]\n");

    fails += test_init_zero_count();

    printf("[aliases] %d failures\n\n", fails);
    return fails;
}
