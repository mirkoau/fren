#include <stdio.h>
#include <string.h>
#include "dedup.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_insert_and_collide(void)
{
    int fails = 0;
    printf("  test_insert_and_collide...\n");

    DedupSet *s = dedup_create();
    ASSERT(s != NULL, "dedup_create returned NULL");

    ASSERT(dedup_try_insert(s, L"C:\\Foo\\bar.exe") == true,  "first insert should succeed");
    ASSERT(dedup_try_insert(s, L"C:\\Foo\\bar.exe") == false, "second insert of same path should collide");
    ASSERT(dedup_try_insert(s, L"C:\\Foo\\baz.exe") == true,  "different path should insert");

    dedup_destroy(s);
    return fails;
}

static int test_case_insensitive(void)
{
    int fails = 0;
    printf("  test_case_insensitive...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert(s, L"C:\\Foo\\Bar.EXE") == true,  "first insert");
    ASSERT(dedup_try_insert(s, L"c:\\foo\\bar.exe") == false, "case-variant should collide");
    dedup_destroy(s);
    return fails;
}

static int test_strip_suffix(void)
{
    int fails = 0;
    printf("  test_strip_suffix...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert(s, L"C:\\Foo\\bar.exe,0")  == true,  "first insert with ,0 suffix");
    ASSERT(dedup_try_insert(s, L"C:\\Foo\\bar.exe")    == false, "same path without suffix should collide");
    ASSERT(dedup_try_insert(s, L"C:\\Foo\\bar.exe  ")  == false, "trailing whitespace should collide");
    dedup_destroy(s);
    return fails;
}

int test_dedup_run(void)
{
    int fails = 0;
    printf("[dedup]\n");
    fails += test_insert_and_collide();
    fails += test_case_insensitive();
    fails += test_strip_suffix();
    printf("[dedup] %d failures\n\n", fails);
    return fails;
}
