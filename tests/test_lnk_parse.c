#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "lnk_parse.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_squirrel_discord(void)
{
    int fails = 0;
    printf("  test_squirrel_discord...\n");

    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(
        L"--processStart Discord.exe",
        L"C:\\Users\\u\\AppData\\Local\\Discord\\app-1.0.9234",
        out, 260);
    ASSERT(ok, "discord parsed");
    ASSERT(_wcsicmp(out,
        L"C:\\Users\\u\\AppData\\Local\\Discord\\app-1.0.9234\\Discord.exe") == 0,
        "discord path joined");

    return fails;
}

static int test_squirrel_processstart_and_wait(void)
{
    int fails = 0;
    printf("  test_squirrel_processstart_and_wait...\n");

    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(
        L"--processStartAndWait Slack.exe",
        L"C:\\app",
        out, 260);
    ASSERT(ok, "processStartAndWait parsed");
    ASSERT(_wcsicmp(out, L"C:\\app\\Slack.exe") == 0, "slack path joined");

    return fails;
}

static int test_first_exe_token_wins(void)
{
    int fails = 0;
    printf("  test_first_exe_token_wins...\n");

    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(
        L"--processStart First.exe --secondary Second.exe",
        L"C:\\d", out, 260);
    ASSERT(ok, "parsed");
    ASSERT(_wcsicmp(out, L"C:\\d\\First.exe") == 0, "first .exe wins");

    return fails;
}

static int test_quoted_token(void)
{
    int fails = 0;
    printf("  test_quoted_token...\n");

    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(
        L"--processStart \"Discord.exe\"",
        L"C:\\d", out, 260);
    ASSERT(ok, "quoted parsed");
    ASSERT(_wcsicmp(out, L"C:\\d\\Discord.exe") == 0, "quotes stripped");

    return fails;
}

static int test_extra_whitespace(void)
{
    int fails = 0;
    printf("  test_extra_whitespace...\n");

    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(
        L"   \t--processStart\t  Discord.exe   ",
        L"C:\\d", out, 260);
    ASSERT(ok, "ws parsed");
    ASSERT(_wcsicmp(out, L"C:\\d\\Discord.exe") == 0, "whitespace tolerant");

    return fails;
}

static int test_no_exe_token(void)
{
    int fails = 0;
    printf("  test_no_exe_token...\n");

    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(L"--config foo --bar baz",
                                L"C:\\d", out, 260);
    ASSERT(!ok, "rejected: no .exe");
    ASSERT(out[0] == L'\0', "out cleared");

    return fails;
}

static int test_token_with_path_separators_skipped(void)
{
    int fails = 0;
    printf("  test_token_with_path_separators_skipped...\n");

    /* Qualified paths shouldn't be joined to workdir — they may already be
       absolute. We skip them; in this case there's no other .exe so reject. */
    wchar_t out[260];
    bool ok = lnk_parse_arg_exe(L"--start sub\\Discord.exe",
                                L"C:\\d", out, 260);
    ASSERT(!ok, "rejected: token has separator");

    /* Forward slash also a separator */
    ok = lnk_parse_arg_exe(L"--start sub/App.exe", L"C:\\d", out, 260);
    ASSERT(!ok, "rejected: forward-slash separator");

    /* But a bare .exe later in the same args should still parse */
    ok = lnk_parse_arg_exe(L"--start sub\\Foo.exe Bar.exe",
                           L"C:\\d", out, 260);
    ASSERT(ok, "later bare .exe wins");
    ASSERT(_wcsicmp(out, L"C:\\d\\Bar.exe") == 0, "Bar.exe joined");

    return fails;
}

static int test_empty_inputs(void)
{
    int fails = 0;
    printf("  test_empty_inputs...\n");

    wchar_t out[260];
    ASSERT(!lnk_parse_arg_exe(NULL, L"C:\\d", out, 260), "null args rejected");
    ASSERT(!lnk_parse_arg_exe(L"", L"C:\\d", out, 260), "empty args rejected");
    ASSERT(!lnk_parse_arg_exe(L"--processStart App.exe", NULL, out, 260),
           "null workdir rejected");
    ASSERT(!lnk_parse_arg_exe(L"--processStart App.exe", L"", out, 260),
           "empty workdir rejected");
    ASSERT(!lnk_parse_arg_exe(L"--processStart App.exe", L"C:\\d", NULL, 260),
           "null out rejected");

    return fails;
}

static int test_short_token_rejected(void)
{
    int fails = 0;
    printf("  test_short_token_rejected...\n");

    /* ".exe" alone (4 chars) has no name → reject */
    wchar_t out[260];
    ASSERT(!lnk_parse_arg_exe(L"--start .exe", L"C:\\d", out, 260),
           "bare .exe rejected");

    /* "a.exe" (5 chars) is the minimum acceptable */
    ASSERT(lnk_parse_arg_exe(L"a.exe", L"C:\\d", out, 260),
           "a.exe accepted");

    return fails;
}

static int test_case_insensitive_extension(void)
{
    int fails = 0;
    printf("  test_case_insensitive_extension...\n");

    wchar_t out[260];
    ASSERT(lnk_parse_arg_exe(L"App.EXE", L"C:\\d", out, 260),
           ".EXE accepted");
    ASSERT(lnk_parse_arg_exe(L"App.Exe", L"C:\\d", out, 260),
           ".Exe accepted");

    return fails;
}

static int test_buffer_too_small(void)
{
    int fails = 0;
    printf("  test_buffer_too_small...\n");

    wchar_t small[8];
    ASSERT(!lnk_parse_arg_exe(L"App.exe",
                              L"C:\\some\\very\\long\\path",
                              small, 8),
           "rejected: buffer too small");
    ASSERT(small[0] == L'\0', "out cleared on overflow");

    return fails;
}

static int test_alt_name(void)
{
    int fails = 0;
    printf("  test_alt_name...\n");

    wchar_t out[64];
    ASSERT(lnk_alt_name(L"C:\\Apps\\VS\\Code.exe", L"Visual Studio Code", out, 64), "exe base name used");
    ASSERT(wcscmp(out, L"Code") == 0, "extension stripped");

    ASSERT(!lnk_alt_name(L"C:\\Apps\\Notepad.exe", L"notepad", out, 64), "same as the name (any case) -> none");
    ASSERT(out[0] == L'\0', "out cleared when equal");
    ASSERT(!lnk_alt_name(L"C:\\Apps\\readme.txt", L"Readme", out, 64), "non-exe target -> none");
    ASSERT(!lnk_alt_name(L"", L"X", out, 64), "empty target -> none");
    ASSERT(!lnk_alt_name(L"Code.exe", L"Y", out, 3), "buffer too small -> none");
    ASSERT(lnk_alt_name(L"Plain.EXE", L"Other", out, 64) && wcscmp(out, L"Plain") == 0, ".EXE case-insensitive");
    return fails;
}

int test_lnk_parse_run(void)
{
    int fails = 0;
    printf("[lnk_parse]\n");
    fails += test_squirrel_discord();
    fails += test_squirrel_processstart_and_wait();
    fails += test_first_exe_token_wins();
    fails += test_quoted_token();
    fails += test_extra_whitespace();
    fails += test_no_exe_token();
    fails += test_token_with_path_separators_skipped();
    fails += test_empty_inputs();
    fails += test_short_token_rejected();
    fails += test_case_insensitive_extension();
    fails += test_buffer_too_small();
    fails += test_alt_name();
    printf("[lnk_parse] %d failures\n\n", fails);
    return fails;
}
