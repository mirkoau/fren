#include "content_scan.h"
#include <stdio.h>
#include "extract.h"

static bool same_text(const wchar_t *a, const wchar_t *b, int n)
{
    return CompareStringOrdinal(a, n, b, n, TRUE) == CSTR_EQUAL;
}

bool content_path_under(const wchar_t *path, const wchar_t *folder)
{
    int n = (int)wcslen(folder);
    while (n > 0 && folder[n - 1] == L'\\') n--;
    return n > 0 && (int)wcslen(path) >= n && same_text(path, folder, n) && (path[n] == L'\\' || path[n] == L'\0');
}

/* Backslashes only, and none at the end except in "C:\". */
static void normalize(wchar_t *p)
{
    for (wchar_t *s = p; *s; s++) if (*s == L'/') *s = L'\\';
    size_t n = wcslen(p);
    while (n > 1 && p[n - 1] == L'\\' && !(n == 3 && p[1] == L':')) p[--n] = L'\0';
}

int content_collapse_roots(const FrenConfig *cfg, wchar_t out[][MAX_PATH])
{
    int n = 0;
    for (int i = 0; i < cfg->content_root_count; i++) {
        wchar_t root[MAX_PATH];
        wcscpy_s(root, MAX_PATH, cfg->content_roots[i]);
        normalize(root);
        bool covered = !root[0];
        for (int k = 0; k < n && !covered; k++) covered = content_path_under(root, out[k]);
        if (covered) continue;
        int kept = 0;
        for (int k = 0; k < n; k++)
            if (!content_path_under(out[k], root)) {
                if (kept != k) wcscpy_s(out[kept], MAX_PATH, out[k]);
                kept++;
            }
        n = kept;
        wcscpy_s(out[n++], MAX_PATH, root);
    }
    return n;
}

/* Junctions and symlinks lead elsewhere, or in circles. Cloud files and folders are reparse
 * points too, but real ones. */
static bool is_link(const wchar_t *path, DWORD attrs)
{
    if (!(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(path, &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    FindClose(h);
    return fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT || fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK;
}

bool content_file_wanted(const wchar_t *path, DWORD attrs, uint64_t size)
{
    /* Reading a cloud-only file would download it. */
    const DWORD SKIP = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE |
                       FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if (attrs & SKIP) return false;
    DocFormat f = doc_format_for_path(path);
    return f != DOC_NONE && size <= doc_format_max_bytes(f) && !is_link(path, attrs);
}

static bool join(wchar_t *out, const wchar_t *dir, const wchar_t *name)
{
    size_t n = wcslen(dir);
    int w = _snwprintf(out, MAX_PATH, n && dir[n - 1] == L'\\' ? L"%s%s" : L"%s\\%s", dir, name);
    return w >= 0 && w < MAX_PATH;
}

static bool one_of(const wchar_t *name, const wchar_t *const *list, int n)
{
    for (int i = 0; i < n; i++) if (!_wcsicmp(name, list[i])) return true;
    return false;
}

static bool has_project_file(const wchar_t *dir)
{
    static const wchar_t *const FILES[] = { L"package.json", L"Cargo.toml", L"CMakeLists.txt", L"Makefile", L"pyproject.toml",
                                            L"pom.xml", L"build.gradle", L"*.sln", L"*.csproj" };
    for (int i = 0; i < ARRAYSIZE(FILES); i++) {
        wchar_t p[MAX_PATH];
        WIN32_FIND_DATAW fd;
        if (!join(p, dir, FILES[i])) continue;
        HANDLE h = FindFirstFileW(p, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        FindClose(h);
        return true;
    }
    return false;
}

static bool excluded(const wchar_t *path, const ContentScope *s)
{
    for (int i = 0; i < s->exclude_count; i++) if (content_path_under(path, s->excludes[i])) return true;
    return false;
}

bool content_dir_wanted(const wchar_t *dir, DWORD attrs, const ContentScope *s)
{
    static const wchar_t *const NEVER[] = { L"node_modules", L".git", L".svn", L".hg", L"__pycache__", L".venv", L"venv",
                                            L".tox", L".gradle" };
    static const wchar_t *const OUTPUT[] = { L"build", L"dist", L"out", L"target", L"bin", L"obj" };
    /* RECALL_ON_OPEN: a cloud folder that isn't on this PC at all. */
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_RECALL_ON_OPEN))) return false;
    const wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash || one_of(slash + 1, NEVER, ARRAYSIZE(NEVER)) || excluded(dir, s) || is_link(dir, attrs)) return false;
    if (one_of(slash + 1, OUTPUT, ARRAYSIZE(OUTPUT))) {
        wchar_t parent[MAX_PATH];
        wcsncpy_s(parent, MAX_PATH, dir, (size_t)(slash - dir));
        if (has_project_file(parent)) return false;
    }
    return true;
}

bool content_path_in_scope(const wchar_t *path, const ContentScope *s)
{
    if (wcslen(path) >= MAX_PATH || excluded(path, s)) return false;
    for (int i = 0; i < s->root_count; i++) {
        if (!content_path_under(path, s->roots[i])) continue;
        wchar_t dir[MAX_PATH];
        wcscpy_s(dir, MAX_PATH, path);
        size_t root_len = wcslen(s->roots[i]);
        for (wchar_t *p = dir + root_len + 1; root_len + 1 < wcslen(path) && (p = wcschr(p, L'\\')) != NULL; p++) {
            *p = L'\0';
            DWORD attrs = GetFileAttributesW(dir);
            if (attrs == INVALID_FILE_ATTRIBUTES || !content_dir_wanted(dir, attrs, s)) return false;
            *p = L'\\';
        }
        return true;
    }
    return false;
}

typedef struct {
    const ContentScope *scope;
    volatile LONG *cancel;
    bool (*cb)(void *, const wchar_t *, uint64_t, int64_t);
    void *ctx;
    bool stop, complete;
} Walk;

static void walk(Walk *w, const wchar_t *dir)
{
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    if (!join(p, dir, L"*")) return;
    HANDLE h = FindFirstFileExW(p, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        /* An empty drive root lists nothing at all, not even ".". */
        if (GetLastError() != ERROR_FILE_NOT_FOUND) w->complete = false;
        return;
    }
    do {
        if (w->cancel && *w->cancel) { w->stop = true; break; }
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..") || !join(p, dir, fd.cFileName)) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (content_dir_wanted(p, fd.dwFileAttributes, w->scope)) walk(w, p);
            continue;
        }
        uint64_t size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
        if (!content_file_wanted(p, fd.dwFileAttributes, size)) continue;
        int64_t mtime = (int64_t)((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime);
        if (!w->cb(w->ctx, p, size, mtime)) w->stop = true;
    } while (!w->stop && FindNextFileW(h, &fd));
    if (!w->stop && GetLastError() != ERROR_NO_MORE_FILES) w->complete = false;
    FindClose(h);
}

bool content_scan(const wchar_t *dir, const ContentScope *s, volatile LONG *cancel,
                  bool (*cb)(void *, const wchar_t *, uint64_t, int64_t), void *ctx)
{
    Walk w = { s, cancel, cb, ctx, false, true };
    if (excluded(dir, s)) return true;
    walk(&w, dir);
    return w.complete && !w.stop;
}
