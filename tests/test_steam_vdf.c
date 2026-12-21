#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "steam.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static int test_library_folders(void)
{
    int fails = 0;
    printf("  test_library_folders...\n");
    static const char vdf[] =
        "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\"C:\\\\Steam\"\n\t}\n"
        "\t\"1\"\n\t{\n\t\t\"path\"\t\"D:\\\\Games\\\\\"\n\t}\n"
        "\t\"2\"\t\"E:\\\\Old\"\n\t\"3\"\t\"12345\"\n"
        "\t\"path\"\t\"c:\\\\steam\"\n}\n";
    SteamLibrary libs[8];
    int n = steam_parse_library_folders(vdf, sizeof(vdf) - 1, libs, 8);
    ASSERT(n == 3, "two modern, one legacy; duplicate and non-path values ignored");
    ASSERT(n == 3 && wcscmp(libs[0].path, L"C:\\Steam") == 0 && wcscmp(libs[1].path, L"D:\\Games") == 0 &&
           wcscmp(libs[2].path, L"E:\\Old") == 0, "unescaped, trailing backslash stripped");
    ASSERT(steam_parse_library_folders(vdf, sizeof(vdf) - 1, libs, 2) == 2, "capped");

    static const char empty[] = "\"path\" \"\"\n\"path\" \"\\\\\"\n";
    ASSERT(steam_parse_library_folders(empty, sizeof(empty) - 1, libs, 8) == 0,
           "an empty path is not a library (it would mean the current drive's root)");
    return fails;
}

static int test_manifest(void)
{
    int fails = 0;
    printf("  test_manifest...\n");
    static const char acf[] = "\"AppState\"\n{\n\"appid\" \"1000001\"\n\"name\" \"A \\\"Game\\\"\"\n"
                              "\"installdir\" \"Game\"\n}\n";
    unsigned id;
    wchar_t name[260], dir[MAX_PATH];
    ASSERT(steam_parse_manifest(acf, sizeof(acf) - 1, &id, name, 260, dir, MAX_PATH) && id == 1000001 &&
           wcscmp(name, L"A \"Game\"") == 0 && wcscmp(dir, L"Game") == 0, "fields parsed");
    ASSERT(!steam_parse_manifest("\"appid\" \"5\"", 11, &id, name, 260, dir, MAX_PATH), "no name -> rejected");
    ASSERT(!steam_parse_manifest("", 0, &id, name, 260, dir, MAX_PATH), "empty -> rejected");
    return fails;
}

/* _snwprintf doesn't terminate on truncation: an install path near MAX_PATH used to
 * hand unterminated buffers to the file APIs (caught by ASan). */
static int test_overlong_paths(void)
{
    int fails = 0;
    printf("  test_overlong_paths...\n");
    wchar_t path[MAX_PATH];
    wcscpy_s(path, MAX_PATH, L"Q:\\");
    for (int i = 3; i < MAX_PATH - 1; i++) path[i] = L'a';
    path[MAX_PATH - 1] = L'\0';
    wchar_t out[4][MAX_PATH];
    ASSERT(steam_library_paths(path, out, 4) == 1 && wcscmp(out[0], path) == 0, "default library only");
    Segment seg;
    segment_init(&seg);
    steam_scan_games(&seg, path, NULL);
    ASSERT(seg.count == 0, "nothing scanned");
    segment_free(&seg);
    return fails;
}

int test_steam_vdf_run(void)
{
    int fails = 0;
    printf("[steam_vdf]\n");
    fails += test_library_folders();
    fails += test_manifest();
    fails += test_overlong_paths();
    printf("[steam_vdf] %d failures\n\n", fails);
    return fails;
}
