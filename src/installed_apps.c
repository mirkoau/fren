#include "installed_apps.h"
#include "dedup.h"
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

    /* Strip surrounding quotes. */
    wchar_t *start = expanded;
    int len = (int)wcslen(start);
    if (len >= 2 && start[0] == L'"' && start[len - 1] == L'"') {
        start[len - 1] = L'\0';
        start++;
        len -= 2;
    }

    /* Strip ",<optional sign><digits>" suffix. */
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

    const wchar_t *ext = PathFindExtensionW(start);
    if (_wcsicmp(ext, L".exe") != 0) return false;

    wcsncpy(out_exe, start, out_cap - 1);
    out_exe[out_cap - 1] = L'\0';
    return true;
}

/* Implemented in Task 4. */
void installed_apps_scan(Index *idx, struct DedupSet *dedup)
{
    (void)idx;
    (void)dedup;
}
