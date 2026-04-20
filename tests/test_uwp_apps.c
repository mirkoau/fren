#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "uwp_apps.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_is_parsing_name(void)
{
    int fails = 0;
    printf("  test_is_parsing_name...\n");

    ASSERT(uwp_is_parsing_name(L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App") == true,
           "valid UWP parsing name");
    ASSERT(uwp_is_parsing_name(L"C:\\Program Files\\Foo\\foo.exe") == false,
           "classic exe path is not UWP");
    ASSERT(uwp_is_parsing_name(L"") == false, "empty string");
    ASSERT(uwp_is_parsing_name(NULL) == false, "NULL");

    return fails;
}

static int test_build_launch_uri(void)
{
    int fails = 0;
    printf("  test_build_launch_uri...\n");

    wchar_t out[MAX_PATH];
    uwp_build_launch_uri(L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", out, MAX_PATH);
    ASSERT(wcscmp(out, L"shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App") == 0,
           "prepends shell:AppsFolder\\");

    wchar_t tiny[10];
    uwp_build_launch_uri(L"a!b", tiny, 10);
    ASSERT(tiny[9] == L'\0' || wcslen(tiny) < 10, "null-terminates within cap");

    return fails;
}

int test_uwp_apps_run(void)
{
    int fails = 0;
    printf("[uwp_apps]\n");
    fails += test_is_parsing_name();
    fails += test_build_launch_uri();
    printf("[uwp_apps] %d failures\n\n", fails);
    return fails;
}
