#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "installed_apps.h"
#include "segments.h"
#include "dedup.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_should_include(void)
{
    int fails = 0;
    printf("  test_should_include...\n");

    UninstallEntry ok = {
        .display_name = L"Visual Studio Code",
        .system_component = 0,
    };
    ASSERT(installed_apps_should_include(&ok) == true, "normal app included");

    UninstallEntry no_name = { .display_name = NULL };
    ASSERT(installed_apps_should_include(&no_name) == false, "missing name excluded");
    UninstallEntry empty_name = { .display_name = L"" };
    ASSERT(installed_apps_should_include(&empty_name) == false, "empty name excluded");

    UninstallEntry syscomp = {
        .display_name = L"Some System Thing",
        .system_component = 1,
    };
    ASSERT(installed_apps_should_include(&syscomp) == false, "SystemComponent=1 excluded");

    UninstallEntry child = {
        .display_name = L"Some Sub Feature",
        .parent_key_name = L"{GUID}",
    };
    ASSERT(installed_apps_should_include(&child) == false, "ParentKeyName excluded");

    UninstallEntry child2 = {
        .display_name = L"Some Sub Feature",
        .parent_display_name = L"Parent App",
    };
    ASSERT(installed_apps_should_include(&child2) == false, "ParentDisplayName excluded");

    const wchar_t *updates[] = {
        L"Update", L"UPDATE", L"Hotfix", L"Security Update", L"ServicePack"
    };
    for (int i = 0; i < 5; i++) {
        UninstallEntry u = { .display_name = L"x", .release_type = updates[i] };
        if (installed_apps_should_include(&u) != false) {
            printf("  FAIL: release_type %ls should be excluded\n", updates[i]);
            fails++;
        }
    }

    UninstallEntry steam = {
        .display_name = L"Half-Life 2",
        .uninstall_string = L"\"C:\\Program Files (x86)\\Steam\\Steam.exe\" steam://uninstall/220",
    };
    ASSERT(installed_apps_should_include(&steam) == false, "Steam-uninstall excluded");

    return fails;
}

static int test_parse_display_icon(void)
{
    int fails = 0;
    printf("  test_parse_display_icon...\n");

    wchar_t out[MAX_PATH];

    ASSERT(installed_apps_parse_display_icon(L"C:\\Foo\\bar.exe", out, MAX_PATH) == true,
           "plain .exe accepted");
    ASSERT(_wcsicmp(out, L"C:\\Foo\\bar.exe") == 0, "plain .exe preserved");

    ASSERT(installed_apps_parse_display_icon(L"C:\\Foo\\bar.exe,0", out, MAX_PATH) == true,
           ",0 accepted");
    ASSERT(_wcsicmp(out, L"C:\\Foo\\bar.exe") == 0, ",0 stripped");

    ASSERT(installed_apps_parse_display_icon(L"C:\\Foo\\bar.exe,-15", out, MAX_PATH) == true,
           ",-15 accepted");
    ASSERT(_wcsicmp(out, L"C:\\Foo\\bar.exe") == 0, ",-15 stripped");

    ASSERT(installed_apps_parse_display_icon(L"C:\\Foo\\bar.ico", out, MAX_PATH) == false,
           ".ico rejected");

    ASSERT(installed_apps_parse_display_icon(L"C:\\Foo\\bar.dll,0", out, MAX_PATH) == false,
           ".dll rejected");

    ASSERT(installed_apps_parse_display_icon(NULL, out, MAX_PATH) == false, "NULL rejected");
    ASSERT(installed_apps_parse_display_icon(L"", out, MAX_PATH) == false, "empty rejected");

    ASSERT(installed_apps_parse_display_icon(L"\"C:\\Foo\\bar.exe\"", out, MAX_PATH) == true,
           "quoted .exe accepted");
    ASSERT(_wcsicmp(out, L"C:\\Foo\\bar.exe") == 0, "quotes stripped");

    ASSERT(installed_apps_parse_display_icon(L"\"C:\\Foo\\bar.exe\",0", out, MAX_PATH) == true,
           "quoted .exe with ,0 accepted");
    ASSERT(_wcsicmp(out, L"C:\\Foo\\bar.exe") == 0, "quotes + ,0 stripped");

    ASSERT(installed_apps_parse_display_icon(
        L"\"C:\\Program Files\\qBittorrent\\qbittorrent.exe\",0", out, MAX_PATH) == true,
        "qBittorrent-style DisplayIcon accepted");
    ASSERT(_wcsicmp(out, L"C:\\Program Files\\qBittorrent\\qbittorrent.exe") == 0,
        "qBittorrent path extracted");

    ASSERT(installed_apps_parse_display_icon(L"\"C:\\Foo\\bar.exe\",-1", out, MAX_PATH) == true,
           "quoted .exe with ,-1 accepted");
    ASSERT(_wcsicmp(out, L"C:\\Foo\\bar.exe") == 0, "quotes + negative index stripped");

    return fails;
}

static int test_is_junk_exe(void)
{
    int fails = 0;
    printf("  test_is_junk_exe...\n");

    ASSERT(installed_apps_is_junk_exe(L"C:\\Program Files\\App\\unins000.exe"),
           "Inno Setup uninstaller is junk");
    ASSERT(installed_apps_is_junk_exe(L"C:\\Program Files\\App\\Uninstall.exe"),
           "NSIS uninstaller is junk");
    ASSERT(installed_apps_is_junk_exe(L"C:\\App\\AppUninstaller.exe"),
           "embedded 'uninst' is junk");
    ASSERT(installed_apps_is_junk_exe(L"C:\\App\\Update.exe"), "updater is junk");
    ASSERT(!installed_apps_is_junk_exe(L"C:\\Program Files\\App\\app.exe"),
           "main exe is not junk");
    ASSERT(!installed_apps_is_junk_exe(L"C:\\Program Files\\qBittorrent\\qbittorrent.exe"),
           "ordinary app exe is not junk");

    return fails;
}

/* The scan used to bump count again after segment_push, so every app was followed by
 * a phantom entry holding whatever the segment's buffer contained. */
static int test_scan_has_no_phantom_entries(void)
{
    int fails = 0;
    printf("  test_scan_has_no_phantom_entries...\n");

    Segment seg;
    segment_init(&seg);
    IndexEntry *stale;
    while (seg.count < 4096 && (stale = segment_push(&seg)) != NULL)
        wcscpy_s(stale->name, 260, L"stale");
    segment_clear(&seg);

    DedupSet *dedup = dedup_create();
    installed_apps_scan(&seg, dedup);   /* read-only registry walk */
    int bad = 0;
    for (int i = 0; i < seg.count; i++)
        if (seg.entries[i].path[0] == L'\0' || wcscmp(seg.entries[i].name, L"stale") == 0) bad++;
    ASSERT(bad == 0, "every counted entry was written by the scan");
    dedup_destroy(dedup);
    segment_free(&seg);
    return fails;
}

int test_installed_apps_run(void)
{
    int fails = 0;
    printf("[installed_apps]\n");
    fails += test_should_include();
    fails += test_parse_display_icon();
    fails += test_is_junk_exe();
    fails += test_scan_has_no_phantom_entries();
    printf("[installed_apps] %d failures\n\n", fails);
    return fails;
}
