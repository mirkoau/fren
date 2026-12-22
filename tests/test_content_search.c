#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content_indexer.h"
#include "content_search.h"
#include "test_tree.h"
#include "usage.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)
#define WM_RESULTS (WM_APP + 77)

static HWND g_hwnd;
static UsageData g_usage;
static uint32_t g_gen;

static ContentResultSet *answer(DWORD ms)
{
    ULONGLONG end = GetTickCount64() + ms;
    MSG m;
    do {
        if (PeekMessageW(&m, g_hwnd, WM_RESULTS, WM_RESULTS, PM_REMOVE)) {
            ContentResultSet *s = (ContentResultSet *)m.lParam;
            if (s && s->gen == (uint32_t)m.wParam) return s;
            printf("    generation mismatch\n");
        }
        Sleep(1);
    } while (GetTickCount64() < end);
    return NULL;
}

/* The names found for a query, in order. */
static bool gives(const wchar_t *query, int limit, const wchar_t *want)
{
    wchar_t got[512] = L"";
    content_search_submit(query, ++g_gen, limit, 2);
    ContentResultSet *s = answer(5000);
    if (!s) { printf("    no answer\n"); return false; }
    for (int i = 0; i < s->count; i++) { if (i) wcscat_s(got, 512, L" "); wcscat_s(got, 512, s->docs[i].name); }
    bool ok = s->gen == g_gen && !s->failed && !wcscmp(got, want);
    if (!ok) printf("    %ls: failed=%d \"%ls\"\n", query, s->failed, got);
    content_result_free(s);
    return ok;
}

static bool settled(void)
{
    ContentStatus s;
    for (int i = 0; i < 1000; i++) {
        content_indexer_status(&s);
        if (s.state == CI_IDLE) return true;
        Sleep(5);
    }
    return false;
}

static void set_age(const wchar_t *rel, int days)
{
    HANDLE h = CreateFileW(tree_path(rel), FILE_WRITE_ATTRIBUTES, 7, NULL, OPEN_EXISTING, 0, NULL);
    ULARGE_INTEGER t;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    t.LowPart = ft.dwLowDateTime; t.HighPart = ft.dwHighDateTime;
    t.QuadPart -= (ULONGLONG)days * 864000000000ull;
    ft.dwLowDateTime = t.LowPart; ft.dwHighDateTime = t.HighPart;
    SetFileTime(h, NULL, NULL, &ft);
    CloseHandle(h);
}

int test_content_search_run(void)
{
    int fails = 0;
    static FrenConfig cfg;
    printf("[content_search]\n");
    g_hwnd = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    usage_init(&g_usage);
    content_search_start(g_hwnd, WM_RESULTS, &g_usage);
    ASSERT(gives(L"apple", 5, L""), "no database gives an empty answer");

    tree_write(L"s\\strong.txt", "apple apple pie");
    tree_write(L"s\\weak.txt", "one apple among a good many other words that thin it out a lot, as you can see here");
    tree_write(L"s\\old.txt", "twin text");
    tree_write(L"s\\new.txt", "twin text");
    tree_write(L"s\\both.md", "# apple\n\nfar away: Banana\n\nbanana split with apple");
    tree_write(L"t\\other.txt", "cherry apple");
    set_age(L"s\\old.txt", 9);
    set_age(L"s\\new.txt", 2);
    config_defaults(&cfg);
    cfg.content_root_count = 2;
    wcscpy_s(cfg.content_roots[0], MAX_PATH, tree_path(L"s"));
    wcscpy_s(cfg.content_roots[1], MAX_PATH, tree_path(L"t"));
    content_indexer_set_timing(30, 200, 100);
    content_indexer_start(&cfg);
    ASSERT(settled(), "indexed");

    printf("  ranking...\n");
    ASSERT(gives(L"twin", 5, L"new.txt old.txt"), "ties: the newest first");
    ASSERT(gives(L"apple among", 5, L"weak.txt"), "all words are needed");
    ASSERT(gives(L"apple pie", 5, L"strong.txt") && gives(L"\"apple pie\"", 5, L"strong.txt") && gives(L"\"pie apple\"", 5, L""), "phrases");
    content_search_submit(L"apple", ++g_gen, 2, 2);
    ContentResultSet *s = answer(5000);
    ASSERT(s && s->count == 2 && !wcscmp(s->docs[0].name, L"strong.txt"), "the limit, and the best first");
    content_result_free(s);
    for (int i = 0; i < 10; i++) usage_record_launch(&g_usage, tree_path(L"t\\other.txt"));
    content_search_submit(L"apple", ++g_gen, 5, 2);
    s = answer(5000);
    ASSERT(s && s->count == 4 && !wcscmp(s->docs[0].name, L"other.txt"), "files opened often move up");
    content_result_free(s);

    content_search_submit(L"apple banana", ++g_gen, 5, 2);
    s = answer(5000);
    ASSERT(s && s->count == 1 && s->docs[0].format == DOC_MARKDOWN && s->docs[0].doc.len > 40 && s->docs[0].match_count == 4 &&
           !_wcsicmp(s->docs[0].path, tree_path(L"s\\both.md")), "the answer has the text and its matches");
    ASSERT(s && s->count == 1 && s->docs[0].current == 0, "and starts at the best match");
    content_result_free(s);
    ASSERT(gives(L"a", 5, L"") && gives(L"", 5, L""), "too short");

    printf("  latest wins...\n");
    HANDLE hold = CreateEventW(NULL, TRUE, FALSE, NULL);
    content_search_hold(hold);
    content_search_submit(L"twin", ++g_gen, 5, 2);
    Sleep(50);
    content_search_submit(L"cherry", ++g_gen, 5, 2);
    SetEvent(hold);
    s = answer(5000);
    ASSERT(s && s->gen == g_gen && s->count == 1, "only the latest is answered");
    content_result_free(s);
    ASSERT(answer(100) == NULL, "nothing else arrives");
    content_search_hold(NULL);
    CloseHandle(hold);

    printf("  files that went away...\n");
    content_indexer_set_timing(60000, 60000, 100);   /* it won't notice by itself */
    DeleteFileW(tree_path(L"s\\old.txt"));
    ASSERT(gives(L"twin", 5, L"new.txt"), "a deleted file is dropped");
    wchar_t db_path[MAX_PATH];
    ContentMeta m;
    bool there = true;
    content_indexer_db_path(db_path, MAX_PATH);
    for (int i = 0; i < 400 && there; i++) {
        ContentDb *db = content_db_open(db_path, false);
        there = !db || content_db_lookup(db, tree_path(L"s\\old.txt"), &m);
        content_db_close(db);
        Sleep(5);
    }
    ASSERT(!there, "and removed from the index");
    BOOL moved = FALSE;
    for (int i = 0; i < 100 && !(moved = MoveFileW(tree_path(L"t"), tree_path(L"away"))); i++) Sleep(10);
    for (int i = 0; i < 400 && content_indexer_path_available(tree_path(L"t\\other.txt")); i++) Sleep(5);
    ASSERT(moved && gives(L"cherry", 5, L""), "documents of a missing folder are hidden");
    MoveFileW(tree_path(L"away"), tree_path(L"t"));
    for (int i = 0; i < 400 && !content_indexer_path_available(tree_path(L"t\\other.txt")); i++) Sleep(5);
    ASSERT(gives(L"cherry", 5, L"other.txt"), "and return with it");

    printf("  rebuild...\n");
    int n = content_indexer_extractions();
    content_indexer_rebuild();
    for (int i = 0; i < 1000 && content_indexer_extractions() < n + 5; i++) Sleep(5);
    ASSERT(content_indexer_extractions() >= n + 5 && settled(), "the index can be replaced while searching");
    ASSERT(gives(L"cherry", 5, L"other.txt"), "searching goes on with the new one");

    content_search_submit(L"apple", ++g_gen, 5, 2);
    content_search_stop();
    content_indexer_stop();
    while ((s = answer(0)) != NULL) content_result_free(s);
    ASSERT(content_indexer_delete_index(), "no one holds the database any more");
    DestroyWindow(g_hwnd);
    tree_remove();
    printf("[content_search] %d failures\n\n", fails);
    return fails;
}
