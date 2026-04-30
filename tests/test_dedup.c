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

static int test_named_conflict_rejects(void)
{
    int fails = 0;
    printf("  test_named_conflict_rejects...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\over.exe", L"Overwolf") == true,
           "first named insert should succeed");
    ASSERT(dedup_try_insert_named(s, L"C:\\B\\over.exe", L"Overwolf") == false,
           "same name, different path should collide");
    dedup_destroy(s);
    return fails;
}

static int test_named_case_and_whitespace(void)
{
    int fails = 0;
    printf("  test_named_case_and_whitespace...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\one.exe", L"Overwolf") == true,
           "first insert");
    ASSERT(dedup_try_insert_named(s, L"C:\\B\\two.exe", L"  overwolf ") == false,
           "case-variant + whitespace name should collide");
    dedup_destroy(s);
    return fails;
}

static int test_named_null_name_falls_back(void)
{
    int fails = 0;
    printf("  test_named_null_name_falls_back...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\x.exe", NULL) == true,
           "NULL name should not block insert");
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\x.exe", NULL) == false,
           "same path + NULL name still path-dedupes");
    ASSERT(dedup_try_insert_named(s, L"C:\\B\\y.exe", L"") == true,
           "empty name behaves like NULL");
    dedup_destroy(s);
    return fails;
}

static int test_named_path_collision_still_rejects(void)
{
    int fails = 0;
    printf("  test_named_path_collision_still_rejects...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\x.exe", L"FirstName") == true,
           "first insert");
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\x.exe", L"DifferentName") == false,
           "same path should still collide even with different name");
    dedup_destroy(s);
    return fails;
}

static int test_named_both_unique_inserts(void)
{
    int fails = 0;
    printf("  test_named_both_unique_inserts...\n");

    DedupSet *s = dedup_create();
    ASSERT(dedup_try_insert_named(s, L"C:\\A\\a.exe", L"Alpha") == true,
           "first insert");
    ASSERT(dedup_try_insert_named(s, L"C:\\B\\b.exe", L"Beta") == true,
           "different path + different name should insert");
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
    fails += test_named_conflict_rejects();
    fails += test_named_case_and_whitespace();
    fails += test_named_null_name_falls_back();
    fails += test_named_path_collision_still_rejects();
    fails += test_named_both_unique_inserts();
    printf("[dedup] %d failures\n\n", fails);
    return fails;
}
