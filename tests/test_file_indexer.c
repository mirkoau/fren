#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "file_indexer.h"
#include "file_search.h"
#include "file_persist.h"
#include "file_search_worker.h"
#include "resource.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static void touch(const wchar_t *dir, const wchar_t *name)
{
    wchar_t p[MAX_PATH];
    swprintf(p, MAX_PATH, L"%ls\\%ls", dir, name);
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
}

/* tie_00 .. tie_29 score the same; the higher the number, the newer the file. */
#define TIES 30
static void tie_files(const wchar_t *dir, bool create)
{
    for (int i = 0; i < TIES; i++) {
        wchar_t p[MAX_PATH];
        swprintf(p, MAX_PATH, L"%ls\\tie_%02d.txt", dir, i);
        if (!create) { DeleteFileW(p); continue; }
        HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        ULONGLONG t = 132000000000000000ULL + (ULONGLONG)i * 864000000000ULL;
        FILETIME ft = { (DWORD)t, (DWORD)(t >> 32) };
        SetFileTime(h, NULL, NULL, &ft);
        CloseHandle(h);
    }
}

/* Best hit path for query, empty if none. */
static bool top_path(const wchar_t *q, wchar_t *out)
{
    FileHit hits[8];
    uint32_t epoch;
    const FileStore *fs = file_indexer_lock_read(&epoch);
    int n = file_search_run(fs, q, hits, 8, NULL);
    bool ok = n > 0 && fs_full_path(fs, hits[0].rec, out, MAX_PATH) > 0;
    file_indexer_unlock_read();
    if (!ok) out[0] = L'\0';
    return ok;
}

static bool wait_for(const wchar_t *q, bool want, int ms)
{
    wchar_t p[MAX_PATH];
    for (int t = 0; t < ms; t += 50) {
        if (top_path(q, p) == want) return true;
        Sleep(50);
    }
    return false;
}

static FileResultSet *g_got;

static LRESULT CALLBACK result_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_FREN_FILE_RESULTS) {
        free(g_got);
        g_got = (FileResultSet *)l;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static bool pump_for_gen(uint32_t gen, int ms)
{
    for (int t = 0; t < ms; t += 20) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (g_got && g_got->gen == gen) return true;
        Sleep(20);
    }
    return false;
}

static int test_indexer_and_worker(void)
{
    int fails = 0;
    printf("  test_indexer_and_worker...\n");

    wchar_t tmp[MAX_PATH], dir[MAX_PATH], sub[MAX_PATH], state[MAX_PATH], p[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(dir, MAX_PATH, L"%lsfren_fi_%lu", tmp, GetCurrentProcessId());
    swprintf(sub, MAX_PATH, L"%ls\\sub", dir);
    swprintf(state, MAX_PATH, L"%ls.bin", dir);
    CreateDirectoryW(dir, NULL);
    CreateDirectoryW(sub, NULL);
    touch(dir, L"alpha_report.txt");
    touch(sub, L"beta_notes.txt");
    tie_files(dir, true);

    FileIndexerOpts *o = (FileIndexerOpts *)calloc(1, sizeof(FileIndexerOpts));
    if (!o) return 1;
    wcscpy(o->roots[0], dir);
    o->root_count = 1;
    wcscpy(o->state_path, state);
    file_indexer_start(o);
    free(o);

    ASSERT(wait_for(L"alpha", true, 15000), "crawl indexes the tree");
    ASSERT(top_path(L"beta_notes", p) && wcsstr(p, L"sub\\beta_notes.txt"), "nested file found with full path");

    touch(dir, L"gamma_live.txt");
    ASSERT(wait_for(L"gamma_live", true, 5000), "watcher adds a new file");
    swprintf(p, MAX_PATH, L"%ls\\gamma_live.txt", dir);
    DeleteFileW(p);
    ASSERT(wait_for(L"gamma_live", false, 5000), "watcher removes a deleted file");

    /* search worker over the live store, posting to a message-only window */
    WNDCLASSEXW wc = { .cbSize = sizeof(wc), .lpfnWndProc = result_proc,
                       .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"FrenTestFiles" };
    RegisterClassExW(&wc);
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    ASSERT(hw != NULL, "test window");
    file_search_worker_start(hw, WM_FREN_FILE_RESULTS, NULL);
    file_search_worker_set_parallel_min(1);   /* exercise the pool on a tiny store */

    file_search_submit(L"alpha", 7);
    ASSERT(pump_for_gen(7, 5000), "result posted for gen 7");
    ASSERT(g_got && g_got->count >= 1 && wcsstr(g_got->rows[0].path, L"alpha_report.txt"), "worker finds alpha");
    ASSERT(g_got && !g_got->rows[0].is_dir && wcscmp(g_got->rows[0].name, L"alpha_report.txt") == 0, "row name/is_dir");

    file_search_submit(L"alpha_r", 8);   /* refinement of the previous scan */
    ASSERT(pump_for_gen(8, 5000) && g_got->count >= 1, "refined query still matches");
    file_search_submit(L"alpha_rx", 9);
    ASSERT(pump_for_gen(9, 5000) && g_got->count == 0, "refinement to nothing is empty");

    file_search_submit(L"tie_", 10);
    ASSERT(pump_for_gen(10, 5000) && g_got->count == FILE_RESULT_MAX, "ties fill the rows");
    ASSERT(g_got && wcscmp(g_got->rows[0].name, L"tie_29.txt") == 0 &&
           wcscmp(g_got->rows[FILE_RESULT_MAX - 1].name, L"tie_04.txt") == 0,
           "ties are newest first, also those past the last row");

    file_search_worker_stop();
    free(g_got);
    g_got = NULL;
    DestroyWindow(hw);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    file_indexer_stop();
    wchar_t slot[2][MAX_PATH];
    int files = 0;
    for (int i = 0; i < 2; i++) {
        file_persist_slot_path(state, i, slot[i], MAX_PATH);
        files += GetFileAttributesW(slot[i]) != INVALID_FILE_ATTRIBUTES;
    }
    ASSERT(files == 1, "one index file left on stop");

    for (int i = 0; i < 2; i++) DeleteFileW(slot[i]);
    tie_files(dir, false);
    swprintf(p, MAX_PATH, L"%ls\\alpha_report.txt", dir);
    DeleteFileW(p);
    swprintf(p, MAX_PATH, L"%ls\\beta_notes.txt", sub);
    DeleteFileW(p);
    RemoveDirectoryW(sub);
    RemoveDirectoryW(dir);
    return fails;
}

int test_file_indexer_run(void)
{
    int fails = 0;
    printf("[file_indexer]\n");
    fails += test_indexer_and_worker();
    printf("[file_indexer] %d failures\n\n", fails);
    return fails;
}
