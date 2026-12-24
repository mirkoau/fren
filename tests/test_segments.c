#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "segments.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static void push(Segment *s, const wchar_t *name, const wchar_t *path, int type)
{
    IndexEntry *e = segment_push(s);
    if (!e) return;
    wcscpy_s(e->name, 260, name);
    wcscpy_s(e->path, MAX_PATH, path);
    e->type = type;
}

static const IndexEntry *find_path(const Index *ix, const wchar_t *path)
{
    for (int i = 0; i < ix->count; i++)
        if (_wcsicmp(ix->entries[i].path, path) == 0) return &ix->entries[i];
    return NULL;
}

static int test_push_grows_and_caps(void)
{
    int fails = 0;
    printf("  test_push_grows_and_caps...\n");
    Segment s;
    segment_init(&s);
    for (int i = 0; i < 1000; i++) {
        wchar_t p[MAX_PATH];
        swprintf(p, MAX_PATH, L"C:\\a\\%d.exe", i);
        push(&s, L"x", p, INDEX_TYPE_APP);
    }
    ASSERT(s.count == 1000, "segment grows past its start capacity");
    ASSERT(wcscmp(s.entries[999].path, L"C:\\a\\999.exe") == 0, "entries survive reallocation");
    ASSERT(s.entries[0].icon_src[0] == L'\0', "pushed entry is zeroed");
    segment_clear(&s);
    ASSERT(s.count == 0 && s.cap >= 1000, "clear keeps the allocation");
    segment_free(&s);
    ASSERT(s.entries == NULL && s.count == 0, "free resets");
    return fails;
}

static int test_priority_dedup(void)
{
    int fails = 0;
    printf("  test_priority_dedup...\n");

    Segment segs[SRC_COUNT];
    for (int i = 0; i < SRC_COUNT; i++) segment_init(&segs[i]);

    /* Same display name from three sources: the earliest source wins. */
    push(&segs[SRC_UNINSTALL],    L"Overwolf", L"C:\\ow\\uninstall.exe", INDEX_TYPE_APP);
    push(&segs[SRC_START_MENU],   L"Overwolf", L"C:\\Menu\\Overwolf.lnk", INDEX_TYPE_APP);
    push(&segs[SRC_UWP],          L"Overwolf", L"shell:AppsFolder\\ow!App", INDEX_TYPE_APP);
    /* Same path from two sources (different names): first source wins. */
    push(&segs[SRC_UNINSTALL],    L"Tool B", L"C:\\t\\tool.exe", INDEX_TYPE_APP);
    push(&segs[SRC_STEAM],        L"Tool A", L"C:\\t\\TOOL.exe", INDEX_TYPE_APP);
    /* Files dedupe by path only: same name in different dirs both survive. */
    push(&segs[SRC_INDEXED_DIRS], L"notes.txt", L"D:\\a\\notes.txt", INDEX_TYPE_FILE);
    push(&segs[SRC_INDEXED_DIRS], L"notes.txt", L"D:\\b\\notes.txt", INDEX_TYPE_FILE);
    push(&segs[SRC_PROGRAM_FILES], L"notes.txt", L"D:\\a\\NOTES.txt", INDEX_TYPE_FILE);
    /* A later source adds a genuinely new entry. */
    push(&segs[SRC_SYSTEM_SHORTCUTS], L"Display", L"ms-settings:display", INDEX_TYPE_APP);

    Index *ix = merge_segments(segs);
    ASSERT(ix != NULL, "merge succeeds");
    if (ix) {
        ASSERT(ix->count == 5, "5 distinct entries survive");
        ASSERT(ix->cap <= 16, "index is sized to its contents");
        ASSERT(find_path(ix, L"C:\\Menu\\Overwolf.lnk") != NULL, "Start Menu wins the name");
        ASSERT(find_path(ix, L"C:\\ow\\uninstall.exe") == NULL, "registry duplicate dropped");
        ASSERT(find_path(ix, L"shell:AppsFolder\\ow!App") == NULL, "UWP duplicate dropped");
        const IndexEntry *t = find_path(ix, L"C:\\t\\tool.exe");
        ASSERT(t && wcscmp(t->name, L"Tool A") == 0, "Steam beats Uninstall on a shared path");
        ASSERT(find_path(ix, L"D:\\b\\notes.txt") != NULL, "same-named file in another dir kept");
        ASSERT(ix->entries[0].path[0] == L'C' && wcscmp(ix->entries[0].path, L"C:\\Menu\\Overwolf.lnk") == 0,
               "entries are in source priority order");
        ASSERT(ix->keys[0].name_len == 8, "search keys built");
        index_free(ix);
    }
    for (int i = 0; i < SRC_COUNT; i++) segment_free(&segs[i]);
    return fails;
}

static int test_store_and_uninstaller_filters(void)
{
    int fails = 0;
    printf("  test_store_and_uninstaller_filters...\n");

    Segment segs[SRC_COUNT];
    for (int i = 0; i < SRC_COUNT; i++) segment_init(&segs[i]);

    push(&segs[SRC_UWP], L"Calculator", L"shell:AppsFolder\\Calc!App", INDEX_TYPE_APP);
    /* Raw exe of the same packaged app, found by a later source. */
    push(&segs[SRC_PROGRAM_FILES], L"calculator",
         L"C:\\Program Files\\WindowsApps\\Calc_1.0\\Calc.exe", INDEX_TYPE_APP);
    /* Same name outside WindowsApps is a real duplicate-by-name, handled by dedup. */
    push(&segs[SRC_PROGRAM_FILES], L"Paint Pro", L"C:\\Program Files\\WindowsApps\\Paint\\p.exe", INDEX_TYPE_APP);
    push(&segs[SRC_START_MENU], L"Uninstall Foo", L"C:\\Menu\\Uninstall Foo.lnk", INDEX_TYPE_APP);
    push(&segs[SRC_START_MENU], L"Foo", L"C:\\Menu\\Foo.lnk", INDEX_TYPE_APP);
    push(&segs[SRC_PROGRAM_FILES], L"Foo Cleaner", L"C:\\Program Files\\Foo\\unins000.exe", INDEX_TYPE_APP);
    /* Indexed-dir files are never filtered. */
    push(&segs[SRC_INDEXED_DIRS], L"uninstall notes.txt", L"D:\\docs\\uninstall notes.txt", INDEX_TYPE_FILE);

    Index *ix = merge_segments(segs);
    ASSERT(ix != NULL, "merge succeeds");
    if (ix) {
        ASSERT(find_path(ix, L"shell:AppsFolder\\Calc!App") != NULL, "UWP entry kept");
        ASSERT(find_path(ix, L"C:\\Program Files\\WindowsApps\\Calc_1.0\\Calc.exe") == NULL,
               "WindowsApps Win32 duplicate of a UWP app dropped");
        ASSERT(find_path(ix, L"C:\\Program Files\\WindowsApps\\Paint\\p.exe") != NULL,
               "WindowsApps exe with no UWP twin kept");
        ASSERT(find_path(ix, L"C:\\Menu\\Uninstall Foo.lnk") == NULL, "uninstaller shortcut hidden");
        ASSERT(find_path(ix, L"C:\\Menu\\Foo.lnk") != NULL, "real app kept");
        ASSERT(find_path(ix, L"C:\\Program Files\\Foo\\unins000.exe") == NULL, "unins000.exe hidden");
        ASSERT(find_path(ix, L"D:\\docs\\uninstall notes.txt") != NULL, "files are not filtered");
        index_free(ix);
    }
    for (int i = 0; i < SRC_COUNT; i++) segment_free(&segs[i]);
    return fails;
}

int test_segments_run(void)
{
    int fails = 0;
    printf("[segments]\n");
    fails += test_push_grows_and_caps();
    fails += test_priority_dedup();
    fails += test_store_and_uninstaller_filters();
    printf("[segments] %d failures\n\n", fails);
    return fails;
}
