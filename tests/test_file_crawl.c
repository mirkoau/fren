#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "file_crawl.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static void mkdirs(const wchar_t *base, const wchar_t *rel)
{
    wchar_t p[MAX_PATH];
    swprintf(p, MAX_PATH, L"%ls\\%ls", base, rel);
    CreateDirectoryW(p, NULL);
}

static void mkfile(const wchar_t *base, const wchar_t *rel, DWORD attrs)
{
    wchar_t p[MAX_PATH];
    swprintf(p, MAX_PATH, L"%ls\\%ls", base, rel);
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (attrs) SetFileAttributesW(p, attrs);
}

static int run_cmd(const wchar_t *cmdline)
{
    wchar_t buf[1024];
    wcsncpy(buf, cmdline, 1023);
    buf[1023] = 0;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return -1;
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

static int cmp_wstr(const void *a, const void *b)
{
    return wcscmp(*(const wchar_t *const *)a, *(const wchar_t *const *)b);
}

static int test_crawl_tree(void)
{
    int fails = 0;
    printf("  test_crawl_tree...\n");

    wchar_t tmp[MAX_PATH], base[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(base, MAX_PATH, L"%lsfren_crawl_test_%lu", tmp, GetCurrentProcessId());
    CreateDirectoryW(base, NULL);

    mkdirs(base, L"a");
    mkdirs(base, L"a\\deep");
    mkdirs(base, L"b");
    mkdirs(base, L"c");
    mkdirs(base, L"$Recycle.Bin");
    mkdirs(base, L"Windows");
    mkdirs(base, L"Windows\\WinSxS");
    mkdirs(base, L"ex");
    mkdirs(base, L"ex\\skipme");
    mkdirs(base, L"b\\node_modules");
    mkfile(base, L"b\\node_modules\\pkg.js", 0);
    mkfile(base, L"top.txt", 0);
    mkfile(base, L"a\\x.txt", 0);
    mkfile(base, L"a\\deep\\y.txt", 0);
    mkfile(base, L"b\\.hidden.txt", FILE_ATTRIBUTE_HIDDEN);
    mkfile(base, L"b\\z.doc", 0);
    mkfile(base, L"$Recycle.Bin\\r.txt", 0);
    mkfile(base, L"Windows\\WinSxS\\w.txt", 0);
    mkfile(base, L"Windows\\ok.txt", 0);
    mkfile(base, L"ex\\skipme\\q.txt", 0);
    mkfile(base, L"ex\\keep.txt", 0);

    wchar_t link[MAX_PATH], target[MAX_PATH], cmd[1024];
    swprintf(link, MAX_PATH, L"%ls\\link", base);
    swprintf(target, MAX_PATH, L"%ls\\a", base);
    swprintf(cmd, 1024, L"cmd.exe /c mklink /J \"%ls\" \"%ls\"", link, target);
    bool have_junction = run_cmd(cmd) == 0;
    if (!have_junction) printf("    note: junction could not be created; skipping junction sub-check\n");

    wchar_t excl[MAX_PATH];
    swprintf(excl, MAX_PATH, L"%ls\\ex\\skipme", base);
    const wchar_t *excludes[1] = { excl };
    volatile LONG seen = 0;
    FileCrawlOpts opts = { .files_seen = &seen, .exclude = excludes, .n_exclude = 1, .threads = 3 };

    FileStore fs;
    fs_init(&fs);
    uint32_t root = FS_NONE;
    bool ok = file_crawl_root(&fs, base, &opts, &root);
    ASSERT(ok, "crawl succeeds");
    ASSERT(root == 0, "root rec is first");

    static const wchar_t *expected_core[] = {
        L"", L"a", L"a\\deep", L"a\\deep\\y.txt", L"a\\x.txt", L"b", L"b\\.hidden.txt", L"b\\z.doc",
        L"c", L"ex", L"ex\\keep.txt", L"top.txt", L"windows", L"windows\\ok.txt",
    };
    int n_core = (int)(sizeof(expected_core) / sizeof(expected_core[0]));
    int n_expected = n_core + (have_junction ? 1 : 0);

    size_t blen = wcslen(base);
    wchar_t **got = (wchar_t **)calloc(fs.count, sizeof(wchar_t *));
    int ngot = 0;
    for (uint32_t i = 0; i < fs.count; i++) {
        if (fs_deleted(&fs, i)) continue;
        wchar_t p[1024];
        if (fs_full_path(&fs, i, p, 1024) < 0) continue;
        _wcslwr(p);
        wchar_t lb[MAX_PATH];
        wcscpy(lb, base);
        _wcslwr(lb);
        if (wcsncmp(p, lb, blen) != 0) { ASSERT(0, "path under root"); continue; }
        got[ngot++] = _wcsdup(p[blen] == L'\\' ? p + blen + 1 : p + blen);
    }
    qsort(got, (size_t)ngot, sizeof(wchar_t *), cmp_wstr);

    int missing = 0;
    for (int i = 0; i < n_core; i++) {
        bool found = false;
        for (int k = 0; k < ngot; k++)
            if (wcscmp(got[k], expected_core[i]) == 0) { found = true; break; }
        if (!found) { printf("    missing: %ls\n", expected_core[i]); missing++; }
    }
    ASSERT(missing == 0, "all expected paths present");
    if (ngot != n_expected) {
        for (int k = 0; k < ngot; k++) printf("    got: %ls\n", got[k]);
    }
    ASSERT(ngot == n_expected, "exact path set (no skipped/excluded/junction-child extras)");
    if (have_junction) {
        bool link_rec = false, link_child = false;
        for (int k = 0; k < ngot; k++) {
            if (wcscmp(got[k], L"link") == 0) link_rec = true;
            if (wcsncmp(got[k], L"link\\", 5) == 0) link_child = true;
        }
        ASSERT(link_rec && !link_child, "junction recorded but not followed");
    }

    for (uint32_t i = 0; i < fs.count; i++) {
        wchar_t name[64];
        fs_name(&fs, i, name, 64);
        if (wcscmp(name, L".hidden.txt") == 0)
            ASSERT(fs.recs[i].flags & FILE_REC_HIDDEN, "hidden flag set");
    }
    ASSERT(seen >= (LONG)(fs.count - 1), "progress counter covers the records");

    ASSERT(file_crawl_skip_path(L"C:\\a\\Node_Modules\\x.js") && file_crawl_skip_path(L"C:\\a\\node_modules"),
           "paths in node_modules are recognised");
    ASSERT(!file_crawl_skip_path(L"C:\\a\\node_modules2\\x") && !file_crawl_skip_path(L"C:\\my_node_modules"),
           "similar names are not");

    FileCrawlOpts cancelled_opts = { 0 };
    volatile LONG cancel = 1;
    cancelled_opts.cancel = &cancel;
    FileStore fs2;
    fs_init(&fs2);
    ASSERT(!file_crawl_root(&fs2, base, &cancelled_opts, NULL), "pre-cancelled crawl reports failure");
    fs_free(&fs2);

    FileStore fs3;
    fs_init(&fs3);
    ASSERT(!file_crawl_root(&fs3, L"Z:\\definitely\\not\\here", NULL, NULL), "missing root fails");
    fs_free(&fs3);

    for (int k = 0; k < ngot; k++) free(got[k]);
    free(got);
    fs_free(&fs);

    if (have_junction) RemoveDirectoryW(link);
    swprintf(cmd, 1024, L"cmd.exe /c rmdir /s /q \"%ls\"", base);
    run_cmd(cmd);
    return fails;
}

int test_file_crawl_run(void)
{
    int fails = 0;
    printf("[file_crawl]\n");
    fails += test_crawl_tree();
    printf("[file_crawl] %d failures\n\n", fails);
    return fails;
}
