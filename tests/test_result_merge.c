#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "result_merge.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static SearchResult app(int index, int base, bool pinned)
{
    SearchResult r = { index, base, base, pinned };
    return r;
}

static FileResult file(const wchar_t *path, int score)
{
    FileResult f;
    memset(&f, 0, sizeof(f));
    wcscpy(f.path, path);
    wcscpy(f.name, L"x");
    f.score = score;
    return f;
}

static int test_top_group_and_ordering(void)
{
    int fails = 0;
    printf("  test_top_group_and_ordering...\n");

    /* weak app first (pinned), strong app, weak app, calc is rule-1 too */
    SearchResult apps[4] = {
        app(CALC_SENTINEL, 0, false),
        app(4, 1, true),                       /* pinned, tiny score */
        app(1, SCORE_WORD_BOUNDARY, false),    /* strong */
        app(2, 300, false),                    /* weak */
    };
    FileResult files[3] = {
        file(L"C:\\a\\loose.txt", 500),
        file(L"C:\\a\\exact.txt", 1000),
        file(L"C:\\a\\noext", 950),
    };
    MergedRow out[MAX_RESULTS];
    int n = merge_results(apps, NULL, 4, files, 3, 6, out);

    ASSERT(n == 6, "capped at max_rows");
    ASSERT(out[0].kind == MERGED_APP && out[0].src == 0, "calc row stays first");
    ASSERT(out[1].kind == MERGED_APP && out[1].src == 1, "pin next");
    ASSERT(out[2].kind == MERGED_APP && out[2].src == 2, "word-boundary app next");
    ASSERT(out[3].kind == MERGED_FILE && out[3].src == 1, "exact-name file above the weak app");
    ASSERT(out[4].kind == MERGED_FILE && out[4].src == 2, "exact-noext file keeps file order");
    ASSERT(out[5].kind == MERGED_FILE && out[5].src == 0, "a better loose file above the weak app");
    return fails;
}

static int test_remaining_order_and_cap(void)
{
    int fails = 0;
    printf("  test_remaining_order_and_cap...\n");

    SearchResult apps[2] = { app(1, 400, false), app(2, 397, false) };
    FileResult files[6];
    for (int i = 0; i < 6; i++) files[i] = file(L"C:\\f", 400 - i);
    files[0] = file(L"C:\\f0", 400); files[1] = file(L"C:\\f1", 399); files[2] = file(L"C:\\f2", 398);
    files[3] = file(L"C:\\f3", 397); files[4] = file(L"C:\\f4", 396); files[5] = file(L"C:\\f5", 395);
    MergedRow out[MAX_RESULTS];
    int n = merge_results(apps, NULL, 2, files, 6, 6, out);

    ASSERT(n == 6, "fills exactly max_rows");
    ASSERT(out[0].kind == MERGED_APP && out[0].src == 0, "an app wins a tie");
    ASSERT(out[1].kind == MERGED_FILE && out[1].src == 0 && out[3].kind == MERGED_FILE && out[3].src == 2,
           "better files go above a weaker app");
    ASSERT(out[4].kind == MERGED_APP && out[4].src == 1 && out[5].kind == MERGED_FILE && out[5].src == 3,
           "which then takes its place by score");

    n = merge_results(NULL, NULL, 0, files, 6, 6, out);
    ASSERT(n == 6 && out[0].kind == MERGED_FILE, "files alone fill the list");
    n = merge_results(apps, NULL, 2, NULL, 0, 6, out);
    ASSERT(n == 2, "apps alone unchanged");
    n = merge_results(apps, NULL, 2, files, 6, 3, out);
    ASSERT(n == 3 && out[2].kind == MERGED_FILE && out[2].src == 1, "a smaller max_rows keeps the best rows");
    n = merge_results(apps, NULL, 2, files, 6, 99, out);
    ASSERT(n == 8, "max_rows above the capacity is safe");
    return fails;
}

static int test_dedup(void)
{
    int fails = 0;
    printf("  test_dedup...\n");

    SearchResult apps[2] = { app(1, 900, false), app(2, 900, false) };
    MergeAppInfo info[2] = {
        { L"C:\\Users\\me\\Start Menu\\Chrome.lnk", L"" },
        { L"shell:AppsFolder\\Foo!App", L"C:\\Program Files\\Foo\\foo.exe" },
    };
    FileResult files[3] = {
        file(L"c:\\users\\ME\\start menu\\chrome.LNK", 1000),   /* same as app path */
        file(L"C:\\program files\\foo\\FOO.exe", 800),          /* same as app icon_src */
        file(L"C:\\other\\file.txt", 700),
    };
    MergedRow out[MAX_RESULTS];
    int n = merge_results(apps, info, 2, files, 3, MAX_RESULTS, out);
    ASSERT(n == 3, "two duplicate files dropped");
    ASSERT(out[2].kind == MERGED_FILE && out[2].src == 2, "unrelated file kept");

    /* an empty icon_src must not match an empty path */
    SearchResult one[1] = { app(1, 900, false) };
    MergeAppInfo blank[1] = { { L"", L"" } };
    FileResult f2[1] = { file(L"", 100) };
    n = merge_results(one, blank, 1, f2, 1, MAX_RESULTS, out);
    ASSERT(n == 2, "empty strings never count as duplicates");
    return fails;
}

static int test_selection(void)
{
    int fails = 0;
    printf("  test_selection...\n");

    ASSERT(merge_selection_after(false, 3, 2, 6) == 0, "untouched: stays on the top row");
    ASSERT(merge_selection_after(true, 3, 1, 6) == 3, "touched: follows its item");
    ASSERT(merge_selection_after(true, -1, 4, 6) == 4, "touched, item gone: keeps index");
    ASSERT(merge_selection_after(true, -1, 5, 3) == 2, "touched, item gone: clamped");
    ASSERT(merge_selection_after(true, 0, 0, 0) == 0, "empty list");
    return fails;
}

static int test_content(void)
{
    int fails = 0;
    printf("  test_content...\n");
    const wchar_t *paths[4] = { L"C:\\a.lnk", NULL, L"C:\\docs\\Tax.md", L"C:\\z.txt" };
    const wchar_t *docs[3] = { L"c:\\DOCS\\tax.md", L"C:\\docs\\one.txt", L"C:\\docs\\two.txt" };
    const bool none[4] = { false }, last[4] = { false, false, false, true };
    const MergedRow start[4] = { { MERGED_APP, 0 }, { MERGED_APP, 1 }, { MERGED_FILE, 0 }, { MERGED_FILE, 1 } };
    MergedRow r[MAX_RESULTS];

    memcpy(r, start, sizeof(start));
    ASSERT(merge_content(r, 4, none, paths, docs, 3, 6) == 6 && !memcmp(r, start, sizeof(start)), "listed rows stay as they are");
    ASSERT(r[4].kind == MERGED_CONTENT && r[4].src == 1 && r[5].src == 2, "free rows are filled, without a file listed by name");

    memcpy(r, start, sizeof(start));
    ASSERT(merge_content(r, 4, none, paths, docs, 3, 4) == 4 && r[3].kind == MERGED_CONTENT && r[3].src == 1 &&
           !memcmp(r, start, 3 * sizeof(*r)), "a full list gives its last row to the best new text match");
    memcpy(r, start, sizeof(start));
    ASSERT(merge_content(r, 4, last, paths, docs, 3, 4) == 4 && !memcmp(r, start, sizeof(start)), "but not a pinned one or the calculator's");
    ASSERT(merge_content(r, 4, none, paths, docs, 1, 4) == 4 && !memcmp(r, start, sizeof(start)), "nor for a file that is listed");
    ASSERT(merge_content(r, 4, none, paths, docs, 0, 6) == 4 && !memcmp(r, start, sizeof(start)), "nothing found: nothing changes");
    ASSERT(merge_content(r, 0, none, paths, docs, 3, 2) == 2 && r[0].src == 0 && r[1].src == 1, "text matches alone");
    ASSERT(merge_content(r, 0, none, paths, docs, 3, 0) == 0, "no room at all");

    const wchar_t *twice[2] = { L"C:\\z.txt", L"C:\\docs\\one.txt" };
    memcpy(r, start, sizeof(start));
    ASSERT(merge_content(r, 4, none, paths, twice, 2, 4) == 4 && r[3].src == 1, "the row given up still counts as listed");
    ASSERT(merge_selection_after(false, -1, 0, 4) == 0 && merge_selection_after(true, 2, 2, 6) == 2, "the highlight stays");
    return fails;
}

int test_result_merge_run(void)
{
    int fails = 0;
    printf("[result_merge]\n");
    fails += test_top_group_and_ordering();
    fails += test_remaining_order_and_cap();
    fails += test_dedup();
    fails += test_selection();
    fails += test_content();
    printf("[result_merge] %d failures\n\n", fails);
    return fails;
}
