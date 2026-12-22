#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content_indexer.h"
#include "fixtures/docs.h"
#include "test_tree.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)
#define SOON(cond, msg) do { \
    ULONGLONG end_ = GetTickCount64() + 5000; \
    while (!(cond) && GetTickCount64() < end_) Sleep(5); \
    ASSERT(cond, msg); \
} while(0)

static FrenConfig g_cfg;

/* What the database holds for a file: -1 nothing, else its status; *text gets its text. */
static int stored(const wchar_t *rel, char *text, size_t cap)
{
    wchar_t p[MAX_PATH];
    ContentMeta m;
    int st = -1;
    if (text) text[0] = 0;
    if (!content_indexer_db_path(p, MAX_PATH)) return -1;
    ContentDb *db = content_db_open(p, false);
    if (!db) return -1;
    if (content_db_lookup(db, tree_path(rel), &m)) {
        st = m.status;
        DocText t;
        if (text && content_db_get_text(db, m.id, &t)) {
            size_t n = t.len < cap - 1 ? t.len : cap - 1;
            memcpy(text, t.text, n);
            text[n] = 0;
            doc_text_free(&t);
        }
    }
    content_db_close(db);
    return st;
}

static bool has(const wchar_t *rel, const char *want)
{
    char t[256];
    return stored(rel, t, sizeof t) == EX_OK && !strcmp(t, want);
}

static bool gone(const wchar_t *rel) { return stored(rel, NULL, 0) == -1; }

static bool idle(void)
{
    ContentStatus s;
    content_indexer_status(&s);
    return s.state == CI_IDLE;
}

static void start(const wchar_t *root_a, const wchar_t *root_b)
{
    config_defaults(&g_cfg);
    g_cfg.content_search = true;
    g_cfg.content_root_count = 0;
    if (root_a) wcscpy_s(g_cfg.content_roots[g_cfg.content_root_count++], MAX_PATH, tree_path(root_a));
    if (root_b) wcscpy_s(g_cfg.content_roots[g_cfg.content_root_count++], MAX_PATH, tree_path(root_b));
    content_indexer_start(&g_cfg);
}

static int test_changes(void)
{
    int fails = 0;
    printf("  test_changes...\n");
    ContentStatus s;
    tree_write(L"a\\one.txt", "first");
    tree_write(L"a\\sub\\two.md", "second");
    tree_write(L"a\\node_modules\\x.js", "no");
    start(L"a", NULL);
    SOON(idle() && has(L"a\\one.txt", "first") && has(L"a\\sub\\two.md", "second"), "existing files");
    ASSERT(gone(L"a\\node_modules\\x.js"), "skip rules apply");
    content_indexer_status(&s);
    ASSERT(s.stats.indexed == 2 && s.stats.skipped == 0 && s.stats.bytes > 0 && !s.first_run && !s.pdf_missing, "status");

    tree_write(L"a\\three.txt", "new");
    SOON(has(L"a\\three.txt", "new"), "created");
    tree_write(L"a\\one.txt", "edited");
    SOON(has(L"a\\one.txt", "edited"), "edited");
    MoveFileW(tree_path(L"a\\three.txt"), tree_path(L"a\\four.txt"));
    SOON(has(L"a\\four.txt", "new") && gone(L"a\\three.txt"), "renamed");
    DeleteFileW(tree_path(L"a\\four.txt"));
    SOON(gone(L"a\\four.txt"), "deleted");
    MoveFileW(tree_path(L"a\\sub"), tree_path(L"a\\moved"));
    SOON(has(L"a\\moved\\two.md", "second") && gone(L"a\\sub\\two.md"), "folder renamed");
    tree_write(L"outside\\deep\\in.txt", "came in");
    MoveFileW(tree_path(L"outside"), tree_path(L"a\\inside"));
    SOON(has(L"a\\inside\\deep\\in.txt", "came in"), "folder moved in");
    tree_write(L"a\\node_modules\\y.js", "no");
    tree_write(L"a\\last.txt", "last");
    SOON(has(L"a\\last.txt", "last"), "and another");
    ASSERT(gone(L"a\\node_modules\\y.js"), "skip rules apply to changes");

    SOON(idle(), "idle");
    int n = content_indexer_extractions();
    for (int i = 0; i < 8; i++) {
        char t[16];
        sprintf_s(t, sizeof t, "burst %d", i);
        tree_write(L"a\\last.txt", t);
        Sleep(10);
    }
    SOON(has(L"a\\last.txt", "burst 7"), "the last state counts");
    ASSERT(content_indexer_extractions() - n <= 2, "a burst of saves isn't read each time");

    SOON(idle(), "idle");
    content_indexer_lose_events();
    tree_write(L"a\\lost.txt", "found anyway");
    SOON(has(L"a\\lost.txt", "found anyway"), "lost notifications cause a scan");
    content_indexer_stop();
    content_indexer_status(&s);
    ASSERT(s.state == CI_OFF, "off");
    return fails;
}

/* With the real 30 s between looks at the folders: nothing may wait for the next one. */
static int test_prompt(void)
{
    int fails = 0;
    printf("  test_prompt...\n");
    content_indexer_set_timing(30, 200, 30000);
    tree_write(L"p\\one.txt", "first");
    start(L"p", NULL);
    SOON(idle() && has(L"p\\one.txt", "first"), "the last file is stored at once");
    tree_write(L"p\\two.txt", "second");
    SOON(idle() && has(L"p\\two.txt", "second"), "and so is a later one");
    content_indexer_stop();
    content_indexer_set_timing(30, 200, 100);
    return fails;
}

static int test_restart(void)
{
    int fails = 0;
    printf("  test_restart...\n");
    tree_write(L"a\\broken.docx", "not a zip");
    tree_write(L"a\\offline.txt", "while off");
    DeleteFileW(tree_path(L"a\\lost.txt"));
    start(L"a", NULL);
    SOON(idle() && has(L"a\\offline.txt", "while off") && gone(L"a\\lost.txt"), "catches up on changes while off");
    ASSERT(stored(L"a\\broken.docx", NULL, 0) == EX_FAILED, "failed");
    content_indexer_stop();

    int n = content_indexer_extractions();
    start(L"a", NULL);
    SOON(idle(), "idle");
    ASSERT(content_indexer_extractions() == n, "nothing is read again, not even the broken file");
    HANDLE h = CreateFileW(tree_path(L"a\\broken.docx"), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD w;
    WriteFile(h, FX_DOCX, sizeof FX_DOCX, &w, NULL);
    CloseHandle(h);
    SOON(stored(L"a\\broken.docx", NULL, 0) == EX_OK, "until it changes");
    content_indexer_stop();
    return fails;
}

static int test_locked(void)
{
    int fails = 0;
    printf("  test_locked...\n");
    start(L"a", NULL);
    SOON(idle(), "idle");
    HANDLE h = CreateFileW(tree_path(L"a\\one.txt"), GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    DWORD w;
    WriteFile(h, "locked", 6, &w, NULL);
    FlushFileBuffers(h);
    Sleep(150);
    ASSERT(has(L"a\\one.txt", "edited"), "a locked file keeps its text");
    CloseHandle(h);
    SOON(has(L"a\\one.txt", "locked"), "and is read once it is free");
    content_indexer_stop();

    tree_write(L"a\\one.txt", "while off");
    h = CreateFileW(tree_path(L"a\\one.txt"), GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    start(L"a", NULL);
    Sleep(800);   /* the first attempt and three more, 100 ms apart */
    CloseHandle(h);
    Sleep(250);
    ASSERT(has(L"a\\one.txt", "locked"), "gives up after a few attempts");
    content_indexer_stop();
    start(L"a", NULL);
    SOON(has(L"a\\one.txt", "while off"), "until the next scan");
    content_indexer_stop();
    return fails;
}

static int test_roots(void)
{
    int fails = 0;
    printf("  test_roots...\n");
    tree_write(L"b\\bee.txt", "bee");
    start(L"a", L"b");
    SOON(idle() && has(L"b\\bee.txt", "bee"), "a second folder");
    ASSERT(content_indexer_path_available(tree_path(L"b\\bee.txt")), "available");

    /* A folder that vanishes as a whole stands for an unplugged drive. */
    BOOL moved = FALSE;
    for (int i = 0; i < 100 && !(moved = MoveFileW(tree_path(L"b"), tree_path(L"unplugged"))); i++) Sleep(10);
    ASSERT(moved, "move away");
    SOON(!content_indexer_path_available(tree_path(L"b\\bee.txt")), "unavailable");
    ASSERT(content_indexer_path_available(tree_path(L"a\\one.txt")), "the other folder isn't affected");
    content_indexer_queue_check(tree_path(L"b\\bee.txt"));
    Sleep(100);
    ASSERT(has(L"b\\bee.txt", "bee"), "its documents are kept");
    content_indexer_stop();
    start(L"a", L"b");
    SOON(idle(), "idle");
    ASSERT(has(L"b\\bee.txt", "bee") && !content_indexer_path_available(tree_path(L"b\\bee.txt")), "also after a restart");
    tree_write(L"unplugged\\new.txt", "new");
    MoveFileW(tree_path(L"unplugged"), tree_path(L"b"));
    SOON(has(L"b\\new.txt", "new") && content_indexer_path_available(tree_path(L"b\\bee.txt")), "back again");
    tree_write(L"b\\later.txt", "later");
    SOON(has(L"b\\later.txt", "later"), "and watched again");
    content_indexer_stop();

    start(L"a", NULL);
    SOON(idle() && gone(L"b\\bee.txt") && gone(L"b\\new.txt"), "a removed folder's documents go");
    ASSERT(!gone(L"a\\one.txt"), "the others stay");
    content_indexer_stop();
    return fails;
}

static int test_database(void)
{
    int fails = 0;
    printf("  test_database...\n");
    wchar_t p[MAX_PATH];
    ASSERT(content_indexer_db_path(p, MAX_PATH), "path");
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    char junk[8192];
    DWORD w;
    memset(junk, 'z', sizeof junk);
    WriteFile(h, junk, sizeof junk, &w, NULL);
    CloseHandle(h);
    start(L"a", NULL);
    SOON(idle() && has(L"a\\offline.txt", "while off"), "a damaged database is rebuilt");

    int n = content_indexer_extractions();
    content_indexer_rebuild();
    SOON(content_indexer_extractions() > n + 2 && idle() && has(L"a\\offline.txt", "while off"), "rebuild reads everything again");
    ASSERT(!content_indexer_delete_index(), "can't delete while running");

    tree_write(L"a\\x.hang.txt", "hangs");
    Sleep(150);
    ULONGLONG t0 = GetTickCount64();
    content_indexer_stop();
    ASSERT(GetTickCount64() - t0 < 2000, "stops while a file hangs");
    ASSERT(gone(L"a\\x.hang.txt"), "which isn't recorded as failed");
    ASSERT(content_indexer_delete_index() && GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "delete the index");
    return fails;
}

int test_content_indexer_run(void)
{
    int fails = 0;
    printf("[content_indexer]\n");
    content_indexer_set_timing(30, 200, 100);
    fails += test_prompt();
    fails += test_changes();
    fails += test_restart();
    fails += test_locked();
    fails += test_roots();
    fails += test_database();
    tree_remove();
    printf("[content_indexer] %d failures\n\n", fails);
    return fails;
}
