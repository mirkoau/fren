#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "file_watch.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static uint32_t child(const FileStore *fs, uint32_t parent, const wchar_t *n)
{
    return fs_find_child(fs, parent, n, (int)wcslen(n));
}

static int test_add_creates_intermediates(void)
{
    int fails = 0;
    printf("  test_add_creates_intermediates...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = fs_add(&fs, FS_NONE, L"C:\\", 3, FILE_REC_DIR);
    uint32_t rec;

    ASSERT(fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"a\\b\\c.txt", 0, &rec), "add applies");
    uint32_t a = child(&fs, root, L"a");
    uint32_t b = a == FS_NONE ? FS_NONE : child(&fs, a, L"b");
    uint32_t c = b == FS_NONE ? FS_NONE : child(&fs, b, L"c.txt");
    ASSERT(a != FS_NONE && b != FS_NONE && c == rec, "intermediates + file created");
    ASSERT(a != FS_NONE && (fs.recs[a].flags & FILE_REC_DIR), "intermediate is a dir");
    ASSERT(c != FS_NONE && !(fs.recs[c].flags & FILE_REC_DIR), "leaf is a file");

    uint32_t before = fs.count;
    ASSERT(!fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"A\\B\\C.TXT", 0, &rec), "duplicate add is a no-op");
    ASSERT(fs.count == before && rec == c, "duplicate resolves to existing rec");

    ASSERT(fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"a\\newdir", FILE_REC_DIR | FILE_REC_HIDDEN, &rec), "dir add");
    ASSERT((fs.recs[rec].flags & FILE_REC_DIR) && (fs.recs[rec].flags & FILE_REC_HIDDEN), "flags honoured");

    ASSERT(!fs_apply_event(&fs, root, FILE_ACTION_MODIFIED, L"a\\b\\c.txt", 0, NULL), "modified ignored");
    ASSERT(!fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"$Recycle.Bin\\x", 0, NULL), "skipped dirs ignored");
    ASSERT(!fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"", 0, NULL), "empty path ignored");
    fs_free(&fs);
    return fails;
}

static int test_remove_subtree_and_rename(void)
{
    int fails = 0;
    printf("  test_remove_subtree_and_rename...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = fs_add(&fs, FS_NONE, L"C:\\", 3, FILE_REC_DIR);
    fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"d\\sub\\f1.txt", 0, NULL);
    fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"d\\f2.txt", 0, NULL);
    fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"keep.txt", 0, NULL);
    uint32_t live0 = fs.live;

    ASSERT(!fs_apply_event(&fs, root, FILE_ACTION_REMOVED, L"nope\\x", 0, NULL), "removing unknown path is a no-op");
    ASSERT(fs_apply_event(&fs, root, FILE_ACTION_REMOVED, L"d", 0, NULL), "remove dir");
    ASSERT(fs.live == live0 - 4, "dir + 3 descendants gone");
    ASSERT(child(&fs, root, L"d") == FS_NONE, "dir not findable");
    ASSERT(child(&fs, root, L"keep.txt") != FS_NONE, "sibling kept");

    /* rename file: old removed, new added */
    ASSERT(fs_apply_event(&fs, root, FILE_ACTION_RENAMED_OLD_NAME, L"keep.txt", 0, NULL), "rename old");
    uint32_t rec;
    ASSERT(fs_apply_event(&fs, root, FILE_ACTION_RENAMED_NEW_NAME, L"kept.txt", 0, &rec), "rename new");
    ASSERT(child(&fs, root, L"keep.txt") == FS_NONE && child(&fs, root, L"kept.txt") == rec, "renamed");

    /* recreate a removed dir name: fresh record, old subtree stays dead */
    ASSERT(fs_apply_event(&fs, root, FILE_ACTION_ADDED, L"d\\again.txt", 0, NULL), "re-add under removed dir");
    uint32_t d = child(&fs, root, L"d");
    ASSERT(d != FS_NONE && child(&fs, d, L"sub") == FS_NONE && child(&fs, d, L"again.txt") != FS_NONE,
           "new d has only new contents");

    wchar_t p[260];
    ASSERT(fs_full_path(&fs, rec, p, 260) > 0 && wcscmp(p, L"C:\\kept.txt") == 0, "path of renamed");
    fs_free(&fs);
    return fails;
}

typedef struct Seen {
    int  n;
    bool found;
} Seen;

static void on_event(void *ctx, DWORD action, const wchar_t *rel)
{
    Seen *s = (Seen *)ctx;
    s->n++;
    if (action == FILE_ACTION_ADDED && wcscmp(rel, L"sub\\watched.txt") == 0) s->found = true;
}

static int test_watcher_roundtrip(void)
{
    int fails = 0;
    printf("  test_watcher_roundtrip...\n");
    wchar_t tmp[MAX_PATH], dir[MAX_PATH], sub[MAX_PATH], file[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(dir, MAX_PATH, L"%lsfren_watch_test_%lu", tmp, GetCurrentProcessId());
    swprintf(sub, MAX_PATH, L"%ls\\sub", dir);
    swprintf(file, MAX_PATH, L"%ls\\watched.txt", sub);
    CreateDirectoryW(dir, NULL);
    CreateDirectoryW(sub, NULL);

    FileWatch *w = (FileWatch *)malloc(sizeof(FileWatch));
    ASSERT(w && file_watch_open(w, dir, FILE_WATCH_NAMES), "watch opens");
    if (w) {
        Seen seen = { 0, false };
        ASSERT(file_watch_wait(w, 0, on_event, &seen) == 0, "arming wait times out");
        HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        int r = file_watch_wait(w, 5000, on_event, &seen);
        ASSERT(r > 0 && seen.found, "creation reported with relative path");
        file_watch_close(w);
        free(w);
    }
    DeleteFileW(file);
    RemoveDirectoryW(sub);
    RemoveDirectoryW(dir);
    return fails;
}

int test_file_watch_run(void)
{
    int fails = 0;
    printf("[file_watch]\n");
    fails += test_add_creates_intermediates();
    fails += test_remove_subtree_and_rename();
    fails += test_watcher_roundtrip();
    printf("[file_watch] %d failures\n\n", fails);
    return fails;
}
