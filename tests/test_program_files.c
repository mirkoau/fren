#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "program_files.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

#define KB 1024ULL
#define MB (1024ULL * 1024ULL)

static int test_include_real_app(void)
{
    int fails = 0;
    printf("  test_include_real_app...\n");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\qBittorrent\\qbittorrent.exe",
               30 * MB, L"qBittorrent", L"qBittorrent") == true,
           "qBittorrent main exe included");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\Mozilla Firefox\\firefox.exe",
               500 * KB, L"Mozilla", L"Firefox") == true,
           "Firefox main exe included");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\VideoLAN\\VLC\\vlc.exe",
               2 * MB, L"VideoLAN", L"VLC media player") == true,
           "VLC at depth 2 included");

    return fails;
}

static int test_rule1_extension(void)
{
    int fails = 0;
    printf("  test_rule1_extension...\n");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\qBittorrent\\qt.conf",
               1 * KB, L"", L"Qt config") == false,
           "non-exe excluded");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\App\\readme.txt",
               1 * KB, L"", L"Readme") == false,
           ".txt excluded");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\App\\app.dll",
               500 * KB, L"Co", L"Desc") == false,
           ".dll excluded (only .exe indexed)");

    return fails;
}

static int test_rule2_size(void)
{
    int fails = 0;
    printf("  test_rule2_size...\n");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\App\\stub.exe",
               20 * KB, L"Co", L"Stub") == false,
           "under 64KB excluded");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\App\\tiny.exe",
               63 * KB, L"Co", L"Desc") == false,
           "just under 64KB excluded");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\App\\app.exe",
               64 * KB, L"Co", L"Desc") == true,
           "64KB exactly included");

    return fails;
}

static int test_rule3_filename_blacklist(void)
{
    int fails = 0;
    printf("  test_rule3_filename_blacklist...\n");

    const wchar_t *blocked[] = {
        L"C:\\Program Files\\qBittorrent\\uninst.exe",
        L"C:\\Program Files\\App\\uninstall.exe",
        L"C:\\Program Files\\App\\Uninstall.exe",
        L"C:\\Program Files\\App\\setup.exe",
        L"C:\\Program Files\\App\\vcredist_x64.exe",
        L"C:\\Program Files\\App\\vc_redist.x64.exe",
        L"C:\\Program Files\\App\\update.exe",
        L"C:\\Program Files\\App\\MyUpdater.exe",
        L"C:\\Program Files\\App\\crashreporter.exe",
        L"C:\\Program Files\\App\\crashpad_handler.exe",
        L"C:\\Program Files\\App\\some_helper.exe",
        L"C:\\Program Files\\App\\com_broker.exe",
        L"C:\\Program Files\\App\\myservice.exe",
        L"C:\\Program Files\\App\\python.exe",
        L"C:\\Program Files\\App\\python3.exe",
        L"C:\\Program Files\\App\\node.exe",
        L"C:\\Program Files\\App\\dotnet.exe",
        L"C:\\Program Files\\App\\regsvr32.exe",
        L"C:\\Program Files\\App\\msiexec.exe",
        L"C:\\Program Files\\App\\rundll32.exe",
    };
    int n = sizeof(blocked) / sizeof(blocked[0]);
    for (int i = 0; i < n; i++) {
        if (program_files_should_include(blocked[i], 1 * MB, L"Co", L"Desc") != false) {
            printf("  FAIL: basename should be excluded: %ls\n", blocked[i]);
            fails++;
        }
    }

    return fails;
}

static int test_rule4_ancestor_blacklist(void)
{
    int fails = 0;
    printf("  test_rule4_ancestor_blacklist...\n");

    const wchar_t *blocked[] = {
        L"C:\\Program Files\\AMD\\Drivers\\install.exe",
        L"C:\\Program Files\\App\\Redist\\runtime_installer.exe",
        L"C:\\Program Files\\App\\runtime\\thing.exe",
        L"C:\\Program Files\\App\\updates\\patcher.exe",
        L"C:\\Program Files\\App\\crash\\reporter.exe",
        L"C:\\Program Files\\App\\helpers\\tool.exe",
        L"C:\\Program Files\\App\\prerequisites\\installer.exe",
        L"C:\\Program Files\\App\\Locales\\en.exe",
        L"C:\\Program Files\\App\\resources\\stuff.exe",
    };
    int n = sizeof(blocked) / sizeof(blocked[0]);
    for (int i = 0; i < n; i++) {
        if (program_files_should_include(blocked[i], 1 * MB, L"Co", L"Desc") != false) {
            printf("  FAIL: ancestor should exclude: %ls\n", blocked[i]);
            fails++;
        }
    }

    return fails;
}

static int test_rule5_steamapps(void)
{
    int fails = 0;
    printf("  test_rule5_steamapps...\n");

    ASSERT(program_files_should_include(
               L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Portal\\portal.exe",
               5 * MB, L"Valve", L"Portal") == false,
           "steamapps path excluded");

    ASSERT(program_files_should_include(
               L"D:\\SteamLibrary\\steamapps\\common\\Game\\game.exe",
               10 * MB, L"Studio", L"Game") == false,
           "steamapps on other drive excluded");

    return fails;
}

static int test_rule6_filedescription_required(void)
{
    int fails = 0;
    printf("  test_rule6_filedescription_required...\n");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\SomeApp\\app.exe",
               1 * MB, L"X", L"") == false,
           "empty FileDescription excluded");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\SomeApp\\app.exe",
               1 * MB, L"X", NULL) == false,
           "NULL FileDescription excluded");

    ASSERT(program_files_should_include(
               L"C:\\Program Files\\SomeApp\\app.exe",
               1 * MB, L"", L"Real App") == true,
           "empty CompanyName but non-empty FileDescription included");

    return fails;
}

int test_program_files_run(void)
{
    int fails = 0;
    printf("[test_program_files]\n");
    fails += test_include_real_app();
    fails += test_rule1_extension();
    fails += test_rule2_size();
    fails += test_rule3_filename_blacklist();
    fails += test_rule4_ancestor_blacklist();
    fails += test_rule5_steamapps();
    fails += test_rule6_filedescription_required();
    printf("[test_program_files] %d failures\n", fails);
    return fails;
}
