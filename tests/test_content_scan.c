#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "content_scan.h"
#include "test_tree.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static int test_roots(void)
{
    int fails = 0;
    printf("  test_roots...\n");
    static FrenConfig cfg;
    static wchar_t out[MAX_CONTENT_ROOTS][MAX_PATH];
    static const wchar_t *const PATHS[] = { L"C:\\Docs\\Work", L"C:/docs/", L"C:\\Docs2", L"D:\\", L"D:\\x", L"C:\\DOCS2\\\\" };
    config_defaults(&cfg);
    for (int i = 0; i < ARRAYSIZE(PATHS); i++) wcscpy_s(cfg.content_roots[i], MAX_PATH, PATHS[i]);
    cfg.content_root_count = ARRAYSIZE(PATHS);
    int n = content_collapse_roots(&cfg, out);
    ASSERT(n == 3 && !wcscmp(out[0], L"C:\\docs") && !wcscmp(out[1], L"C:\\Docs2") && !wcscmp(out[2], L"D:\\"),
           "nested and duplicate folders go");
    cfg.content_root_count = 0;
    ASSERT(content_collapse_roots(&cfg, out) == 0, "none");
    ASSERT(content_path_under(L"c:\\DOCS\\a", L"C:\\docs") && content_path_under(L"C:\\docs", L"C:\\docs\\") &&
           content_path_under(L"C:\\x", L"C:\\") && content_path_under(L"C:\\\x00C9t\x00E9\\a", L"C:\\\x00E9T\x00C9"), "under");
    ASSERT(!content_path_under(L"C:\\docs2\\a", L"C:\\docs") && !content_path_under(L"C:\\doc", L"C:\\docs"), "not under");
    return fails;
}

static int test_file_rules(void)
{
    int fails = 0;
    printf("  test_file_rules...\n");
    const DWORD A = FILE_ATTRIBUTE_ARCHIVE;
    ASSERT(content_file_wanted(L"C:\\a\\x.txt", A, 5u << 20) && content_file_wanted(L"C:\\a\\x.docx", A, 50u << 20), "wanted");
    ASSERT(!content_file_wanted(L"C:\\a\\x.txt", A, (5u << 20) + 1) && !content_file_wanted(L"C:\\a\\x.pdf", A, (50u << 20) + 1),
           "too large");
    ASSERT(!content_file_wanted(L"C:\\a\\x.exe", A, 9) && !content_file_wanted(L"C:\\a\\.env", A, 9) &&
           !content_file_wanted(L"C:\\a\\a.min.js", A, 9) && !content_file_wanted(L"C:\\a\\~$x.docx", A, 9), "other files");
    static const DWORD NO[] = { FILE_ATTRIBUTE_HIDDEN, FILE_ATTRIBUTE_SYSTEM, FILE_ATTRIBUTE_OFFLINE, FILE_ATTRIBUTE_DIRECTORY,
                                FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS, FILE_ATTRIBUTE_RECALL_ON_OPEN };
    for (int i = 0; i < ARRAYSIZE(NO); i++) ASSERT(!content_file_wanted(L"C:\\a\\x.txt", A | NO[i], 9), "hidden, system or cloud-only");
    return fails;
}

typedef struct { wchar_t seen[64][MAX_PATH]; int n, stop_after; } Seen;

static bool on_file(void *ctx, const wchar_t *path, uint64_t size, int64_t mtime)
{
    Seen *s = (Seen *)ctx;
    if (s->n < 64) wcscpy_s(s->seen[s->n++], MAX_PATH, path);
    return size > 0 && mtime > 0 && s->n != s->stop_after;
}

static bool saw(const Seen *s, const wchar_t *rel)
{
    for (int i = 0; i < s->n; i++) if (!wcscmp(s->seen[i], tree_path(rel))) return true;
    return false;
}

static int test_walk(void)
{
    int fails = 0;
    printf("  test_walk...\n");
    static const wchar_t *const YES[] = {
        L"a.txt", L"sub\\b.md", L"sub\\deep\\er\\c.c", L"photos\\out\\list.txt", L"photos\\target\\x.txt",
        L"proj\\src\\m.py", L"proj\\package.json", L"net\\code\\p.cs", L"my build\\x.txt",
    };
    static const wchar_t *const NO[] = {
        L"proj\\node_modules\\x\\i.js", L"proj\\out\\gen.txt", L"proj\\.git\\d.txt", L"net\\bin\\x.txt", L"net\\obj\\x.txt",
        L"py\\__pycache__\\x.txt", L"py\\.venv\\x.txt", L"py\\VENV\\x.txt", L".svn\\x.txt", L".hg\\x.txt", L".tox\\x.txt",
        L".gradle\\x.txt", L"private\\x.txt", L"private\\in\\x.txt", L"hiddendir\\x.txt", L"hidden.txt", L"a.exe",
    };
    static wchar_t roots[1][MAX_PATH], ex[1][MAX_PATH];
    static Seen s;
    for (int i = 0; i < ARRAYSIZE(YES); i++) tree_write(YES[i], "x");
    for (int i = 0; i < ARRAYSIZE(NO); i++) tree_write(NO[i], "x");
    tree_write(L"net\\App.csproj", "x");
    SetFileAttributesW(tree_path(L"hiddendir"), FILE_ATTRIBUTE_HIDDEN);
    SetFileAttributesW(tree_path(L"hidden.txt"), FILE_ATTRIBUTE_HIDDEN);
    wcscpy_s(roots[0], MAX_PATH, tree_path(L""));
    wcscpy_s(ex[0], MAX_PATH, tree_path(L"PRIVATE\\"));
    ContentScope scope = { roots, 1, ex, 1 };

    ASSERT(content_scan(roots[0], &scope, NULL, on_file, &s), "complete");
    for (int i = 0; i < ARRAYSIZE(YES); i++) {
        bool ok = saw(&s, YES[i]) && content_path_in_scope(tree_path(YES[i]), &scope);
        if (!ok) printf("    %ls\n", YES[i]);
        ASSERT(ok, "visited, and in scope");
    }
    for (int i = 0; i < ARRAYSIZE(NO); i++) {
        bool seen = saw(&s, NO[i]);
        if (seen) printf("    %ls\n", NO[i]);
        ASSERT(!seen, "skipped");
        if (wcschr(NO[i], L'\\')) ASSERT(!content_path_in_scope(tree_path(NO[i]), &scope), "out of scope");
    }
    ASSERT(s.n == ARRAYSIZE(YES) + 1, "nothing else (but the .csproj)");
    wchar_t beside[MAX_PATH];
    swprintf(beside, MAX_PATH, L"%s2\\a.txt", roots[0]);
    ASSERT(!content_path_in_scope(beside, &scope) && !content_path_in_scope(L"C:\\Windows\\win.ini", &scope),
           "outside the folders");
    ASSERT(!content_path_in_scope(tree_path(L"gone\\x.txt"), &scope), "in a folder that is gone");

    memset(&s, 0, sizeof s);
    s.stop_after = 2;
    ASSERT(!content_scan(roots[0], &scope, NULL, on_file, &s) && s.n == 2, "the callback can stop it");
    memset(&s, 0, sizeof s);
    volatile LONG cancel = 1;
    ASSERT(!content_scan(roots[0], &scope, &cancel, on_file, &s) && s.n == 0, "cancelled");
    ASSERT(!content_scan(tree_path(L"gone"), &scope, NULL, on_file, &s) && s.n == 0, "a missing folder isn't an empty one");
    tree_write(L"nothing\\", "");
    ASSERT(content_scan(tree_path(L"nothing"), &scope, NULL, on_file, &s) && s.n == 0, "an empty folder is complete");
    tree_remove();
    ASSERT(GetFileAttributesW(roots[0]) == INVALID_FILE_ATTRIBUTES, "cleaned up");
    return fails;
}

int test_content_scan_run(void)
{
    int fails = 0;
    printf("[content_scan]\n");
    fails += test_roots();
    fails += test_file_rules();
    fails += test_walk();
    printf("[content_scan] %d failures\n\n", fails);
    return fails;
}
