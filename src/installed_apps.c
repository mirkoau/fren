#include "installed_apps.h"
#include "dedup.h"
#include "icon_util.h"
#include "dir_scan.h"
#include <shlwapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static bool iequals(const wchar_t *a, const wchar_t *b)
{
    return a && b && _wcsicmp(a, b) == 0;
}

static bool is_steam_uninstall(const wchar_t *uninstall_string)
{
    if (!uninstall_string) return false;
    return StrStrIW(uninstall_string, L"steam://uninstall/") != NULL;
}

bool installed_apps_should_include(const UninstallEntry *e)
{
    if (!e) return false;
    if (!e->display_name || e->display_name[0] == L'\0') return false;
    if (e->system_component == 1) return false;
    if (e->parent_key_name && e->parent_key_name[0] != L'\0') return false;
    if (e->parent_display_name && e->parent_display_name[0] != L'\0') return false;

    if (e->release_type && e->release_type[0] != L'\0') {
        if (iequals(e->release_type, L"Update")) return false;
        if (iequals(e->release_type, L"Hotfix")) return false;
        if (iequals(e->release_type, L"Security Update")) return false;
        if (iequals(e->release_type, L"ServicePack")) return false;
    }

    if (is_steam_uninstall(e->uninstall_string)) return false;

    return true;
}

/* Uninstallers/installers/updaters that Uninstall rows commonly point at:
   Inno Setup defaults DisplayIcon to unins000.exe, many NSIS scripts to
   uninstall.exe — launching one of those would start an uninstall. */
static const wchar_t *JUNK_EXE_SPECS[] = {
    L"unins*.exe", L"*uninst*.exe",
    L"setup*.exe", L"install*.exe",
    L"update*.exe", L"*updater*.exe",
    L"crash*.exe", L"*crashpad*.exe",
};

bool installed_apps_is_junk_exe(const wchar_t *path)
{
    if (!path) return false;
    const wchar_t *base = PathFindFileNameW(path);
    for (size_t i = 0; i < sizeof(JUNK_EXE_SPECS) / sizeof(JUNK_EXE_SPECS[0]); i++) {
        if (PathMatchSpecW(base, JUNK_EXE_SPECS[i])) return true;
    }
    return false;
}

bool installed_apps_parse_display_icon(const wchar_t *raw,
                                       wchar_t *out_exe, size_t out_cap)
{
    if (!raw || !*raw || !out_exe || out_cap == 0) return false;

    wchar_t expanded[MAX_PATH];
    DWORD n = ExpandEnvironmentStringsW(raw, expanded, MAX_PATH);
    if (n == 0 || n > MAX_PATH) {
        wcsncpy(expanded, raw, MAX_PATH - 1);
        expanded[MAX_PATH - 1] = L'\0';
    }

    /* Strip ",<optional sign><digits>" suffix first — must precede quote
       stripping, since installers commonly write `"C:\path\app.exe",0`
       where the trailing quote is BEFORE the comma. */
    wchar_t *start = expanded;
    wchar_t *comma = wcsrchr(start, L',');
    if (comma) {
        const wchar_t *p = comma + 1;
        if (*p == L'-' || *p == L'+') p++;
        int only_digits = (*p != L'\0');
        for (; *p; p++) {
            if (*p < L'0' || *p > L'9') { only_digits = 0; break; }
        }
        if (only_digits) *comma = L'\0';
    }

    /* Strip surrounding quotes. */
    int len = (int)wcslen(start);
    if (len >= 2 && start[0] == L'"' && start[len - 1] == L'"') {
        start[len - 1] = L'\0';
        start++;
        len -= 2;
    }

    const wchar_t *ext = PathFindExtensionW(start);
    if (_wcsicmp(ext, L".exe") != 0) return false;

    wcsncpy(out_exe, start, out_cap - 1);
    out_exe[out_cap - 1] = L'\0';
    return true;
}

static void append_entry(Index *idx, const wchar_t *name,
                         const wchar_t *target,
                         const wchar_t *publisher,
                         const wchar_t *version,
                         DedupSet *dedup)
{
    if (idx->count >= MAX_INDEX_ENTRIES) return;
    if (!dedup_try_insert_named(dedup, target, name)) return;

    HICON icon = icon_get_for_path(target);

    IndexEntry *e = &idx->entries[idx->count];
    memset(e, 0, sizeof(*e));
    wcsncpy(e->name, name, 259);
    e->name[259] = L'\0';
    wcsncpy(e->path, target, MAX_PATH - 1);
    e->path[MAX_PATH - 1] = L'\0';
    e->type = INDEX_TYPE_APP;
    e->icon = icon;

    if (publisher && *publisher) {
        wcsncpy(e->company, publisher, 127);
        e->company[127] = L'\0';
    }
    if (version && *version) {
        _snwprintf(e->description, 256, L"%s %s", name, version);
    } else {
        wcsncpy(e->description, name, 255);
    }
    e->description[255] = L'\0';

    idx->count++;
}

typedef struct {
    wchar_t out[MAX_PATH];
    bool    found;
} ExeFinder;

static void find_exe_cb(const wchar_t *full_path, void *user)
{
    ExeFinder *f = (ExeFinder *)user;
    if (f->found) return;
    const wchar_t *ext = PathFindExtensionW(full_path);
    if (_wcsicmp(ext, L".exe") != 0) return;
    if (installed_apps_is_junk_exe(full_path)) return;
    wcsncpy(f->out, full_path, MAX_PATH - 1);
    f->out[MAX_PATH - 1] = L'\0';
    f->found = true;
}

static bool find_exe_in_install_location(const wchar_t *install_location,
                                         wchar_t *out_exe)
{
    if (!install_location || !*install_location) return false;

    wchar_t expanded[MAX_PATH];
    DWORD n = ExpandEnvironmentStringsW(install_location, expanded, MAX_PATH);
    if (n == 0 || n > MAX_PATH) return false;

    ExeFinder f = { .found = false };
    dir_scan_recursive(expanded, 1, find_exe_cb, &f);
    if (!f.found) return false;

    wcsncpy(out_exe, f.out, MAX_PATH - 1);
    out_exe[MAX_PATH - 1] = L'\0';
    return true;
}

/* Reads a REG_SZ/REG_EXPAND_SZ value. Returns true if non-empty.
   Defensively null-terminates the buffer. */
static bool read_string(HKEY key, const wchar_t *name,
                        wchar_t *out, DWORD out_cap_bytes)
{
    DWORD type = 0;
    DWORD cb = out_cap_bytes;
    out[0] = L'\0';
    LONG r = RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &cb);
    if (r != ERROR_SUCCESS) { out[0] = L'\0'; return false; }
    if (type != REG_SZ && type != REG_EXPAND_SZ) { out[0] = L'\0'; return false; }
    /* Defensive null-termination. */
    out[(out_cap_bytes / sizeof(wchar_t)) - 1] = L'\0';
    return out[0] != L'\0';
}

static bool read_dword(HKEY key, const wchar_t *name, DWORD *out)
{
    DWORD type = 0;
    DWORD cb = sizeof(DWORD);
    LONG r = RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &cb);
    return r == ERROR_SUCCESS && type == REG_DWORD;
}

static void scan_hive(HKEY root, const wchar_t *subpath, REGSAM wow64_flag,
                      Index *idx, DedupSet *dedup)
{
    HKEY parent = NULL;
    LONG r = RegOpenKeyExW(root, subpath, 0, KEY_READ | wow64_flag, &parent);
    if (r != ERROR_SUCCESS) return;

    DWORD subkey_count = 0;
    RegQueryInfoKeyW(parent, NULL, NULL, NULL, &subkey_count,
                     NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    for (DWORD i = 0; i < subkey_count; i++) {
        wchar_t subkey_name[256];
        DWORD namelen = 256;
        if (RegEnumKeyExW(parent, i, subkey_name, &namelen,
                          NULL, NULL, NULL, NULL) != ERROR_SUCCESS) continue;

        HKEY key = NULL;
        if (RegOpenKeyExW(parent, subkey_name, 0, KEY_READ | wow64_flag, &key)
            != ERROR_SUCCESS) continue;

        wchar_t display_name[256]         = L"";
        wchar_t display_icon[MAX_PATH]    = L"";
        wchar_t install_location[MAX_PATH] = L"";
        wchar_t publisher[128]            = L"";
        wchar_t version[64]               = L"";
        wchar_t parent_key_name[128]      = L"";
        wchar_t parent_display_name[256]  = L"";
        wchar_t release_type[64]          = L"";
        wchar_t uninstall_string[MAX_PATH] = L"";
        DWORD   system_component          = 0;

        read_string(key, L"DisplayName",        display_name,        sizeof(display_name));
        read_string(key, L"DisplayIcon",        display_icon,        sizeof(display_icon));
        read_string(key, L"InstallLocation",    install_location,    sizeof(install_location));
        read_string(key, L"Publisher",          publisher,           sizeof(publisher));
        read_string(key, L"DisplayVersion",     version,             sizeof(version));
        read_string(key, L"ParentKeyName",      parent_key_name,     sizeof(parent_key_name));
        read_string(key, L"ParentDisplayName",  parent_display_name, sizeof(parent_display_name));
        read_string(key, L"ReleaseType",        release_type,        sizeof(release_type));
        read_string(key, L"UninstallString",    uninstall_string,    sizeof(uninstall_string));
        read_dword (key, L"SystemComponent",    &system_component);

        RegCloseKey(key);

        UninstallEntry e = {
            .display_name        = display_name[0]        ? display_name        : NULL,
            .parent_key_name     = parent_key_name[0]     ? parent_key_name     : NULL,
            .parent_display_name = parent_display_name[0] ? parent_display_name : NULL,
            .release_type        = release_type[0]        ? release_type        : NULL,
            .uninstall_string    = uninstall_string[0]    ? uninstall_string    : NULL,
            .system_component    = (int)system_component,
        };
        if (!installed_apps_should_include(&e)) continue;

        wchar_t target[MAX_PATH] = L"";
        bool got = false;
        if (display_icon[0])
            got = installed_apps_parse_display_icon(display_icon, target, MAX_PATH)
                  && !installed_apps_is_junk_exe(target);
        if (!got)
            got = find_exe_in_install_location(install_location, target);
        if (!got) continue;

        if (!PathFileExistsW(target)) continue;

        append_entry(idx, display_name, target,
                     publisher[0] ? publisher : NULL,
                     version[0]   ? version   : NULL,
                     dedup);
    }

    RegCloseKey(parent);
}

void installed_apps_scan(Index *idx, struct DedupSet *dedup)
{
    const wchar_t *subpath =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";

    scan_hive(HKEY_LOCAL_MACHINE, subpath, KEY_WOW64_64KEY, idx, dedup);
    scan_hive(HKEY_LOCAL_MACHINE, subpath, KEY_WOW64_32KEY, idx, dedup);
    scan_hive(HKEY_CURRENT_USER,  subpath, 0,               idx, dedup);
}
