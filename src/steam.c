#include "steam.h"
#include "icon_util.h"
#include "dedup.h"
#include "steam_appinfo.h"
#include "file_util.h"
#include "strconv.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_LIBRARIES 16

/* Formats a path into a MAX_PATH buffer, always terminated. Returns false if it
 * didn't fit (a cut path would name some other file). */
static bool format_path(wchar_t *out, const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(out, MAX_PATH, fmt, ap);
    va_end(ap);
    out[MAX_PATH - 1] = L'\0';
    return n >= 0 && n < MAX_PATH;
}

/* --- Steam detection ----------------------------------------------------- */

static bool verify_and_output(const wchar_t *candidate,
                              wchar_t *out, size_t cap)
{
    wchar_t normalised[MAX_PATH];
    wcsncpy(normalised, candidate, MAX_PATH - 1);
    normalised[MAX_PATH - 1] = L'\0';
    /* Steam stores forward slashes in HKCU\SteamPath — normalise to backslash */
    for (wchar_t *p = normalised; *p; p++) if (*p == L'/') *p = L'\\';
    /* Strip trailing backslash */
    size_t len = wcslen(normalised);
    while (len > 0 && normalised[len - 1] == L'\\') normalised[--len] = L'\0';

    wchar_t steam_exe[MAX_PATH];
    if (!format_path(steam_exe, L"%s\\steam.exe", normalised) ||
        !PathFileExistsW(steam_exe)) return false;

    wcsncpy(out, normalised, cap - 1);
    out[cap - 1] = L'\0';
    return true;
}

static bool try_reg_path(HKEY root, const wchar_t *subkey, DWORD sam,
                         const wchar_t *value_name,
                         wchar_t *out, size_t cap)
{
    HKEY hKey;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | sam, &hKey) != ERROR_SUCCESS)
        return false;

    wchar_t raw[MAX_PATH] = {0};
    DWORD type = 0;
    DWORD size = sizeof(raw);
    LONG rc = RegQueryValueExW(hKey, value_name, NULL, &type,
                               (BYTE *)raw, &size);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS || type != REG_SZ || raw[0] == L'\0')
        return false;

    return verify_and_output(raw, out, cap);
}

bool steam_detect(wchar_t *out_install_path, size_t cap)
{
    if (!out_install_path || cap == 0) return false;
    out_install_path[0] = L'\0';

    /* Per-user install (most common) */
    if (try_reg_path(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0,
                     L"SteamPath", out_install_path, cap))
        return true;

    /* System-wide install (32-bit registry view on 64-bit Windows) */
    if (try_reg_path(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam",
                     0, L"InstallPath", out_install_path, cap))
        return true;

    /* Fallback for native 32-bit Windows */
    if (try_reg_path(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", 0,
                     L"InstallPath", out_install_path, cap))
        return true;

    return false;
}

/* --- Minimal VDF / ACF token extractor ----------------------------------- */

/* Advance *pp to the next quoted string, returning a pointer to its contents
 * and its length (excluding quotes). Returns NULL at EOF. Handles \" escapes
 * so quoted values with escapes parse correctly. */
static const char *next_quoted(const char **pp, const char *end, size_t *len)
{
    const char *p = *pp;
    while (p < end && *p != '"') p++;
    if (p >= end) return NULL;
    p++;
    const char *start = p;
    while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) p += 2;
        else p++;
    }
    if (p >= end) return NULL;
    *len = (size_t)(p - start);
    *pp = p + 1;
    return start;
}

/* On the current line, return the next quoted value if any; otherwise NULL.
 * Advances *pp accordingly. */
static const char *next_value_on_line(const char **pp, const char *end, size_t *len)
{
    const char *p = *pp;
    while (p < end && *p != '\n' && *p != '"' && *p != '{' && *p != '}') p++;
    if (p >= end || *p != '"') {
        /* No value on this line — skip to next newline */
        while (p < end && *p != '\n') p++;
        *pp = p;
        return NULL;
    }
    *pp = p;
    return next_quoted(pp, end, len);
}

/* Copy quoted content with VDF-style backslash unescaping (\\ → \, \" → ")
 * into a wide string. */
static void unquote_to_wide(const char *src, size_t srclen,
                            wchar_t *out, size_t cap)
{
    char tmp[1024];
    size_t j = 0;
    for (size_t i = 0; i < srclen && j < sizeof(tmp) - 1; i++) {
        if (src[i] == '\\' && i + 1 < srclen) {
            tmp[j++] = src[i + 1];
            i++;
        } else {
            tmp[j++] = src[i];
        }
    }
    tmp[j] = '\0';
    wide_from_utf8_buf(tmp, out, (int)cap);
}

static bool key_equals(const char *key, size_t klen, const char *lit)
{
    size_t n = strlen(lit);
    return klen == n && _strnicmp(key, lit, n) == 0;
}

/* --- Library-folder enumeration ----------------------------------------- */

static bool looks_like_absolute_path(const char *s, size_t len)
{
    if (len >= 3 && ((s[0] >= 'A' && s[0] <= 'Z') ||
                     (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':') return true;
    /* UNC in VDF is written \\\\server\\share */
    if (len >= 2 && s[0] == '\\' && s[1] == '\\') return true;
    return false;
}

int steam_parse_library_folders(const char *buf, size_t size,
                                SteamLibrary *libs, int max_libs)
{
    int count = 0;
    const char *p = buf;
    const char *end = buf + size;

    while (p < end && count < max_libs) {
        size_t klen = 0;
        const char *key = next_quoted(&p, end, &klen);
        if (!key) break;

        size_t vlen = 0;
        const char *val = next_value_on_line(&p, end, &vlen);
        if (!val) continue;

        bool record = false;
        if (key_equals(key, klen, "path")) {
            record = true;  /* modern format */
        } else if (klen > 0 && klen <= 3) {
            /* Legacy numeric key e.g. "1" "D:\\SteamLibrary" */
            bool all_digits = true;
            for (size_t i = 0; i < klen; i++)
                if (key[i] < '0' || key[i] > '9') { all_digits = false; break; }
            if (all_digits && looks_like_absolute_path(val, vlen))
                record = true;
        }

        if (!record) continue;

        wchar_t wpath[MAX_PATH];
        unquote_to_wide(val, vlen, wpath, MAX_PATH);

        /* Strip trailing backslash for stable de-dup */
        size_t wl = wcslen(wpath);
        while (wl > 0 && wpath[wl - 1] == L'\\') wpath[--wl] = L'\0';
        if (wl == 0) continue;   /* would scan \steamapps on the current drive */

        bool dup = false;
        for (int i = 0; i < count; i++) {
            if (_wcsicmp(libs[i].path, wpath) == 0) { dup = true; break; }
        }
        if (!dup) {
            wcsncpy(libs[count].path, wpath, MAX_PATH - 1);
            libs[count].path[MAX_PATH - 1] = L'\0';
            count++;
        }
    }

    return count;
}

/* --- Manifest parsing --------------------------------------------------- */

bool steam_parse_manifest(const char *buf, size_t size, unsigned *out_appid,
                          wchar_t *out_name, size_t name_cap,
                          wchar_t *out_installdir, size_t installdir_cap)
{
    bool have_appid = false, have_name = false, have_installdir = false;
    *out_appid = 0;
    out_name[0] = L'\0';
    out_installdir[0] = L'\0';

    const char *p = buf;
    const char *end = buf + size;

    while (p < end && (!have_appid || !have_name || !have_installdir)) {
        size_t klen = 0;
        const char *key = next_quoted(&p, end, &klen);
        if (!key) break;

        size_t vlen = 0;
        const char *val = next_value_on_line(&p, end, &vlen);
        if (!val) continue;

        if (!have_appid && key_equals(key, klen, "appid")) {
            char num[16];
            size_t n = vlen < sizeof(num) - 1 ? vlen : sizeof(num) - 1;
            memcpy(num, val, n);
            num[n] = '\0';
            *out_appid = (unsigned)strtoul(num, NULL, 10);
            have_appid = true;
        } else if (!have_name && key_equals(key, klen, "name")) {
            unquote_to_wide(val, vlen, out_name, name_cap);
            have_name = true;
        } else if (!have_installdir && key_equals(key, klen, "installdir")) {
            unquote_to_wide(val, vlen, out_installdir, installdir_cap);
            have_installdir = true;
        }
    }

    return have_appid && have_name && *out_appid != 0 && out_name[0] != L'\0';
}

/* --- Skiplist for non-game Steamworks/runtime appids --------------------- */

static bool is_skipped_appid(unsigned appid)
{
    switch (appid) {
    case 228980:   /* Steamworks Common Redistributables */
    case 250820:   /* SteamVR */
    case 323910:   /* FreeStyle */
    case 1070560:  /* Steam Linux Runtime */
    case 1391110:  /* Steam Linux Runtime - Soldier */
    case 1628350:  /* Steam Linux Runtime - Sniper */
    case 1493710:  /* Proton Experimental */
    case 1420170:  /* Proton Hotfix */
    case 1580130:  /* Proton 7.0 */
    case 1887720:  /* Proton 8.0 */
    case 2348590:  /* Proton 9.0 */
    case 2805730:  /* Proton 10.0 */
        return true;
    }
    return false;
}

/* Reject obvious non-game .exe names that commonly live alongside the real
 * game binary (crash handlers, installers, redistributables, etc.). */
static bool is_junk_exe_name(const wchar_t *name)
{
    static const wchar_t *junk[] = {
        L"unins",              /* uninstallers */
        L"setup",              /* installers */
        L"vcredist",
        L"vc_redist",
        L"dxsetup",
        L"dotnetfx",
        L"crashreporter",
        L"crashhandler",
        L"unitycrashhandler",
        L"crashpad",
        L"werfault",
        L"dxwebsetup",
        L"eoshelper",
        L"epiconlineservices",
        L"eac",                /* easy anti-cheat */
        L"battleye",
    };
    for (size_t i = 0; i < sizeof(junk) / sizeof(junk[0]); i++) {
        size_t n = wcslen(junk[i]);
        if (_wcsnicmp(name, junk[i], n) == 0) return true;
    }
    return false;
}

/* Scan a directory for .exe files, optionally recursing one level. Updates
 * `best_path` and `best_size` with the largest non-junk .exe encountered. */
static void scan_dir_for_best_exe(const wchar_t *dir, int depth,
                                  wchar_t *best_path, ULONGLONG *best_size)
{
    wchar_t pattern[MAX_PATH];
    if (!format_path(pattern, L"%s\\*", dir)) return;

    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 ||
            wcscmp(fd.cFileName, L"..") == 0) continue;

        wchar_t full[MAX_PATH];
        if (!format_path(full, L"%s\\%s", dir, fd.cFileName)) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0) {
                /* Skip obvious redistributable subdirs */
                if (_wcsnicmp(fd.cFileName, L"_CommonRedist", 13) == 0) continue;
                if (_wcsnicmp(fd.cFileName, L"DirectX", 7) == 0) continue;
                if (_wcsnicmp(fd.cFileName, L"Redist", 6) == 0) continue;
                scan_dir_for_best_exe(full, depth - 1, best_path, best_size);
            }
            continue;
        }

        const wchar_t *ext = PathFindExtensionW(fd.cFileName);
        if (_wcsicmp(ext, L".exe") != 0) continue;
        if (is_junk_exe_name(fd.cFileName)) continue;

        ULONGLONG size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        if (size > *best_size) {
            *best_size = size;
            wcsncpy(best_path, full, MAX_PATH - 1);
            best_path[MAX_PATH - 1] = L'\0';
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
}

/* Find the game's main .exe inside steamapps\common\<installdir>. Games
 * typically ship a high-quality icon embedded in the main exe; picking the
 * largest non-junk .exe is a reliable heuristic. Writes the exe path to `out`. */
static bool resolve_game_icon_path(const wchar_t *library_path,
                                   const wchar_t *installdir,
                                   wchar_t *out, int out_cap)
{
    if (!installdir || !*installdir) return false;

    wchar_t install_root[MAX_PATH];
    if (!format_path(install_root, L"%s\\steamapps\\common\\%s", library_path, installdir) ||
        !PathFileExistsW(install_root)) return false;

    wchar_t best_path[MAX_PATH] = {0};
    ULONGLONG best_size = 0;
    scan_dir_for_best_exe(install_root, 1, best_path, &best_size);

    if (best_path[0] == L'\0') return false;
    wcsncpy(out, best_path, out_cap - 1);
    out[out_cap - 1] = L'\0';
    return true;
}

/* --- Public scan -------------------------------------------------------- */

static void add_game_entry(Segment *idx, const wchar_t *name, unsigned appid,
                           const wchar_t *icon_src, DedupSet *dedup)
{

    wchar_t uri[MAX_PATH];
    _snwprintf(uri, MAX_PATH, L"steam://rungameid/%u", appid);
    uri[MAX_PATH - 1] = L'\0';

    if (!dedup_try_insert_named(dedup, uri, name)) return;

    IndexEntry *e = segment_push(idx);
    if (!e) return;
    wcsncpy(e->name, name, 259);
    e->name[259] = L'\0';
    wcsncpy(e->path, uri, MAX_PATH - 1);
    e->path[MAX_PATH - 1] = L'\0';
    e->type = INDEX_TYPE_APP;
    wcsncpy(e->icon_src, icon_src, MAX_PATH - 1);
    e->icon_src[MAX_PATH - 1] = L'\0';
}

/* Every Steam library folder (libraryfolders.vdf plus the default library,
 * SteamPath itself). Returns the count written to libs[0..MAX_LIBRARIES). */
static int collect_libraries(const wchar_t *steam_install_path, SteamLibrary *libs)
{
    int lib_count = 0;

    wchar_t vdf_path[MAX_PATH];
    if (format_path(vdf_path, L"%s\\steamapps\\libraryfolders.vdf", steam_install_path)) {
        size_t size = 0;
        char *buf = file_read_all(vdf_path, &size);
        if (buf) lib_count = steam_parse_library_folders(buf, size, libs, MAX_LIBRARIES);
        free(buf);
    }

    /* Always include the default library (SteamPath itself). */
    bool found_default = false;
    for (int i = 0; i < lib_count; i++) {
        if (_wcsicmp(libs[i].path, steam_install_path) == 0) {
            found_default = true;
            break;
        }
    }
    if (!found_default && lib_count < MAX_LIBRARIES) {
        wcsncpy(libs[lib_count].path, steam_install_path, MAX_PATH - 1);
        libs[lib_count].path[MAX_PATH - 1] = L'\0';
        lib_count++;
    }
    return lib_count;
}

int steam_library_paths(const wchar_t *steam_install_path,
                        wchar_t (*out)[MAX_PATH], int cap)
{
    if (!steam_install_path || !*steam_install_path || cap <= 0) return 0;
    SteamLibrary libs[MAX_LIBRARIES] = {0};
    int n = collect_libraries(steam_install_path, libs);
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) {
        wcsncpy(out[i], libs[i].path, MAX_PATH - 1);
        out[i][MAX_PATH - 1] = L'\0';
    }
    return n;
}

void steam_scan_games(Segment *idx, const wchar_t *steam_install_path,
                      DedupSet *dedup)
{
    if (!idx || !steam_install_path || !*steam_install_path) return;

    SteamLibrary libs[MAX_LIBRARIES] = {0};
    int lib_count = collect_libraries(steam_install_path, libs);

    wchar_t generic[MAX_PATH];
    _snwprintf(generic, MAX_PATH, L"%s\\steam.exe", steam_install_path);
    generic[MAX_PATH - 1] = L'\0';

    for (int i = 0; i < lib_count; i++) {
        wchar_t pattern[MAX_PATH];
        if (!format_path(pattern, L"%s\\steamapps\\appmanifest_*.acf", libs[i].path)) continue;

        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileW(pattern, &fd);
        if (hFind == INVALID_HANDLE_VALUE) continue;

        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;

            wchar_t manifest[MAX_PATH];
            if (!format_path(manifest, L"%s\\steamapps\\%s", libs[i].path, fd.cFileName)) continue;

            unsigned appid = 0;
            wchar_t name[260];
            wchar_t installdir[MAX_PATH];
            size_t size = 0;
            char *buf = file_read_all(manifest, &size);
            bool parsed = buf && steam_parse_manifest(buf, size, &appid, name, 260,
                                                      installdir, MAX_PATH);
            free(buf);
            if (!parsed) continue;
            if (is_skipped_appid(appid)) continue;

            /* Prefer the icon Steam itself downloaded for this app (the exact
               asset the developer uploaded; the UI routes steam:// paths to it
               when icon_src is empty) over guessing from installed exes - the
               largest-exe heuristic picks up UE/EOS bootstrapper proxies and
               crash handlers with generic icons. */
            wchar_t icon_src[MAX_PATH] = L"";
            if (!steam_appinfo_has_icon(appid) &&
                !resolve_game_icon_path(libs[i].path, installdir, icon_src, MAX_PATH)) {
                wcsncpy(icon_src, generic, MAX_PATH - 1);
                icon_src[MAX_PATH - 1] = L'\0';
            }

            add_game_entry(idx, name, appid, icon_src, dedup);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

}
