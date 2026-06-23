#include "program_files.h"
#include "pe_metadata.h"
#include "dir_scan.h"
#include "dedup.h"
#include "icon_util.h"
#include "search.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <string.h>
#include <stdlib.h>

/* Filename globs (case-insensitive) that signal "not the main app".
   Matched via PathMatchSpecW against the basename. */
static const wchar_t *BASENAME_BLACKLIST[] = {
    L"unins*.exe",        L"uninstall*.exe",
    L"setup*.exe",
    L"vcredist*.exe",     L"vc_redist*.exe",
    L"update*.exe",       L"*updater*.exe",
    L"crash*.exe",        L"*crashpad*.exe",
    L"*helper*.exe",
    L"*broker*.exe",
    L"*service*.exe",
    L"python*.exe",       L"node.exe",
    L"dotnet*.exe",       L"regsvr*.exe",
    L"msiexec*.exe",      L"rundll32.exe",
};
static const int BASENAME_BLACKLIST_N =
    sizeof(BASENAME_BLACKLIST) / sizeof(BASENAME_BLACKLIST[0]);

/* Directory names (case-insensitive, exact match) that mark noise subtrees. */
static const wchar_t *ANCESTOR_BLACKLIST[] = {
    L"redist", L"runtime",
    L"driver", L"drivers",
    L"update", L"updates",
    L"crash",  L"crashreports",
    L"helper", L"helpers",
    L"prerequisites",
    L"locales", L"resources",
};
static const int ANCESTOR_BLACKLIST_N =
    sizeof(ANCESTOR_BLACKLIST) / sizeof(ANCESTOR_BLACKLIST[0]);

/* Walks ancestor directory segments of `full_path` (excluding the basename)
   and calls `check` with each lowercased segment. Returns true as soon as
   any check returns true. */
static bool any_ancestor_matches(const wchar_t *full_path,
                                 bool (*check)(const wchar_t *seg))
{
    wchar_t buf[MAX_PATH];
    wcsncpy(buf, full_path, MAX_PATH - 1);
    buf[MAX_PATH - 1] = L'\0';

    wchar_t *last = wcsrchr(buf, L'\\');
    if (!last) return false;
    *last = L'\0';

    wchar_t *start = buf;
    for (wchar_t *p = buf; ; p++) {
        if (*p == L'\\' || *p == L'\0') {
            wchar_t saved = *p;
            *p = L'\0';
            if (start != buf || saved == L'\0') {
                /* non-empty segment? */
                if (*start) {
                    wchar_t lower[MAX_PATH];
                    wcsncpy(lower, start, MAX_PATH - 1);
                    lower[MAX_PATH - 1] = L'\0';
                    _wcslwr(lower);
                    if (check(lower)) return true;
                }
            }
            if (saved == L'\0') break;
            *p = saved;
            start = p + 1;
        }
    }
    return false;
}

static bool ancestor_is_blacklisted(const wchar_t *seg)
{
    for (int i = 0; i < ANCESTOR_BLACKLIST_N; i++) {
        if (wcscmp(seg, ANCESTOR_BLACKLIST[i]) == 0) return true;
    }
    return false;
}

static bool ancestor_contains_steamapps(const wchar_t *seg)
{
    return wcsstr(seg, L"steamapps") != NULL;
}

/* Cheap rules 1-5 — does not touch PE metadata. Shared by the pure filter
   and by the scanner callback (to gate the expensive version-info read). */
static bool prefilter_path_and_size(const wchar_t *full_path,
                                    ULONGLONG file_size)
{
    const wchar_t *ext = PathFindExtensionW(full_path);
    if (_wcsicmp(ext, L".exe") != 0) return false;                   /* rule 1 */

    if (file_size < 64ULL * 1024ULL) return false;                   /* rule 2 */

    const wchar_t *basename = PathFindFileNameW(full_path);
    for (int i = 0; i < BASENAME_BLACKLIST_N; i++) {
        if (PathMatchSpecW(basename, BASENAME_BLACKLIST[i])) return false; /* rule 3 */
    }

    if (any_ancestor_matches(full_path, ancestor_is_blacklisted)) return false; /* 4 */
    if (any_ancestor_matches(full_path, ancestor_contains_steamapps)) return false; /* 5 */

    return true;
}

bool program_files_should_include(const wchar_t *full_path,
                                  ULONGLONG file_size,
                                  const wchar_t *company,
                                  const wchar_t *description)
{
    (void)company;
    if (!prefilter_path_and_size(full_path, file_size)) return false;
    if (!description || description[0] == L'\0') return false;       /* rule 6 */
    return true;
}

typedef struct {
    Index           *idx;
    struct DedupSet *dedup;
} PfCtx;

static void pf_scan_cb(const wchar_t *full_path, void *user)
{
    PfCtx *ctx = (PfCtx *)user;

    WIN32_FILE_ATTRIBUTE_DATA attr;
    if (!GetFileAttributesExW(full_path, GetFileExInfoStandard, &attr)) return;
    if (attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return;
    ULONGLONG size = ((ULONGLONG)attr.nFileSizeHigh << 32) | attr.nFileSizeLow;

    /* Cheap rejects before the version-info read. */
    if (!prefilter_path_and_size(full_path, size)) return;

    wchar_t company[128] = L"";
    wchar_t desc[256]    = L"";
    extract_pe_metadata(full_path, company, 128, desc, 256);
    if (desc[0] == L'\0') return;                                    /* rule 6 */

    if (ctx->idx->count >= MAX_INDEX_ENTRIES) return;

    if (!dedup_try_insert_named(ctx->dedup, full_path, desc)) return;

    HICON icon = icon_get_for_path(full_path);
    IndexEntry *e = &ctx->idx->entries[ctx->idx->count];
    memset(e, 0, sizeof(*e));
    wcsncpy(e->name, desc, 259);             e->name[259] = L'\0';
    wcsncpy(e->path, full_path, MAX_PATH - 1); e->path[MAX_PATH - 1] = L'\0';
    wcsncpy(e->company, company, 127);       e->company[127] = L'\0';
    wcsncpy(e->description, desc, 255);      e->description[255] = L'\0';
    e->type = INDEX_TYPE_APP;
    /* The catch-all walk indexes exes with no launchability declaration, so its
     * entries are speculative — search demotes uncorroborated ones. */
    e->source = ENTRY_SOURCE_SPECULATIVE;
    e->icon = icon;
    ctx->idx->count++;
}

static void scan_root_env(const wchar_t *env_var, PfCtx *ctx)
{
    wchar_t root[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(env_var, root, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    dir_scan_recursive(root, 2, pf_scan_cb, ctx);
}

void program_files_scan(Index *idx, struct DedupSet *dedup)
{
    PfCtx ctx = { .idx = idx, .dedup = dedup };

    scan_root_env(L"ProgramFiles", &ctx);
    scan_root_env(L"ProgramFiles(x86)", &ctx);

    /* %LocalAppData%\Programs — per-user installs (VS Code User, Obsidian…). */
    wchar_t local_appdata[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0,
                                   local_appdata))) {
        wchar_t programs[MAX_PATH];
        _snwprintf(programs, MAX_PATH, L"%s\\Programs", local_appdata);
        programs[MAX_PATH - 1] = L'\0';
        dir_scan_recursive(programs, 2, pf_scan_cb, &ctx);
    }
}
