#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "strconv.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static int test_round_trip(void)
{
    int fails = 0;
    printf("  test_round_trip...\n");

    const wchar_t *src = L"Caf\x00e9 \x65e5\x672c \xD83D\xDE00";   /* é, 日本, 😀 */
    char *u = utf8_from_wide(src);
    ASSERT(u != NULL, "utf8_from_wide succeeds");

    wchar_t back[64];
    wide_from_utf8_buf(u, back, 64);
    ASSERT(wcscmp(back, src) == 0, "UTF-8 round trip preserves text");
    free(u);
    return fails;
}

static int test_truncates_when_too_long(void)
{
    int fails = 0;
    printf("  test_truncates_when_too_long...\n");

    wchar_t out[5];
    wide_from_utf8_buf("abcdefgh", out, 5);
    ASSERT(wcscmp(out, L"abcd") == 0, "overlong input truncates, not empties");

    wide_from_utf8_buf("abcd", out, 5);
    ASSERT(wcscmp(out, L"abcd") == 0, "exact fit is kept whole");
    return fails;
}

static int test_never_splits_surrogate_pair(void)
{
    int fails = 0;
    printf("  test_never_splits_surrogate_pair...\n");

    char *u = utf8_from_wide(L"ab\xD83D\xDE00");   /* ab😀 = 4 UTF-16 units */
    wchar_t out[4];                                /* room for 3 units */
    wide_from_utf8_buf(u, out, 4);
    ASSERT(wcscmp(out, L"ab") == 0, "truncation drops the whole pair");
    free(u);
    return fails;
}

static int test_exact_rejects_overflow(void)
{
    int fails = 0;
    printf("  test_exact_rejects_overflow...\n");

    wchar_t out[5];
    ASSERT(!wide_from_utf8_exact("abcdefgh", out, 5), "overlong value rejected");
    ASSERT(out[0] == L'\0', "rejected value leaves output empty");
    ASSERT(wide_from_utf8_exact("abcd", out, 5), "exact fit accepted");
    ASSERT(wcscmp(out, L"abcd") == 0, "exact fit copied whole");
    ASSERT(!wide_from_utf8_exact(NULL, out, 5) && out[0] == L'\0', "NULL rejected");
    return fails;
}

static int test_null_and_empty(void)
{
    int fails = 0;
    printf("  test_null_and_empty...\n");

    wchar_t out[8] = L"junk";
    wide_from_utf8_buf(NULL, out, 8);
    ASSERT(out[0] == L'\0', "NULL input yields empty string");

    wcscpy(out, L"junk");
    wide_from_utf8_buf("", out, 8);
    ASSERT(out[0] == L'\0', "empty input yields empty string");

    char *u = utf8_from_wide(L"");
    ASSERT(u && u[0] == '\0', "empty wide string converts to empty UTF-8");
    free(u);
    return fails;
}

int test_strconv_run(void)
{
    int fails = 0;
    printf("[strconv]\n");
    fails += test_round_trip();
    fails += test_truncates_when_too_long();
    fails += test_never_splits_surrogate_pair();
    fails += test_exact_rejects_overflow();
    fails += test_null_and_empty();
    printf("[strconv] %d failures\n\n", fails);
    return fails;
}
