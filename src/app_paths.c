#include "app_paths.h"
#include "dedup.h"
#include "pe_metadata.h"
#include <windows.h>
#include <shlwapi.h>
#include <string.h>

#define APP_PATHS_SUBKEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths"
#define NAME_MAX_LEN     60   /* longer FileDescriptions read as sentences, not names */

bool app_paths_clean_value(const wchar_t *raw, wchar_t *out, size_t out_cap)
{
    if (!raw || out_cap == 0) return false;
    out[0] = L'\0';

    wchar_t expanded[MAX_PATH * 2];
    DWORD n = ExpandEnvironmentStringsW(raw, expanded, (DWORD)(sizeof(expanded) / sizeof(wchar_t)));
    if (n == 0 || n > sizeof(expanded) / sizeof(wchar_t)) return false;

    const wchar_t *start = expanded;
    while (*start == L' ' || *start == L'\t') start++;
    if (*start == L'\0') return false;

    size_t len;
    if (*start == L'"') {
        start++;
        const wchar_t *close = wcschr(start, L'"');
        len = close ? (size_t)(close - start) : wcslen(start);
    } else {
        len = wcslen(start);
        /* Unquoted value with trailing arguments: cut after the first ".exe". */
        for (size_t i = 0; i + 4 <= len; i++) {
            if (_wcsnicmp(start + i, L".exe", 4) == 0 &&
                (start[i + 4] == L' ' || start[i + 4] == L'\t')) {
                len = i + 4;
                break;
            }
        }
        while (len > 0 && (start[len - 1] == L' ' || start[len - 1] == L'\t')) len--;
    }
    if (len == 0 || len >= out_cap) return false;

    wmemcpy(out, start, len);
    out[len] = L'\0';
    return true;
}

static bool has_exe_extension(const wchar_t *path)
{
    return _wcsicmp(PathFindExtensionW(path), L".exe") == 0;
}

static void add_exe(Segment *seg, struct DedupSet *dedup, const wchar_t *subkey_name,
                    const wchar_t *exe)
{
    /* Uninstallers register App Paths too; they're never what the user wants. */
    const wchar_t *base = PathFindFileNameW(exe);
    if (_wcsnicmp(base, L"unins", 5) == 0) return;

    wchar_t company[128] = L"", desc[256] = L"";
    extract_pe_metadata(exe, company, 128, desc, 256);

    wchar_t name[260];
    wcsncpy(name, desc, 259);
    name[259] = L'\0';
    if (name[0] == L'\0' || wcslen(name) > NAME_MAX_LEN) {
        wcsncpy(name, subkey_name, 259);
        name[259] = L'\0';
        wchar_t *dot = wcsrchr(name, L'.');
        if (dot && _wcsicmp(dot, L".exe") == 0) *dot = L'\0';
    }
    if (name[0] == L'\0') return;

    if (!dedup_try_insert_named(dedup, exe, name)) return;

    IndexEntry *e = segment_push(seg);
    if (!e) return;
    wcsncpy(e->name, name, 259);
    wcsncpy(e->path, exe, MAX_PATH - 1);
    wcsncpy(e->company, company, 127);
    wcsncpy(e->description, desc, 255);
    e->type = INDEX_TYPE_APP;
    e->source = ENTRY_SOURCE_TRUSTED;
}

static void scan_hive(HKEY hive, REGSAM wow, Segment *seg, struct DedupSet *dedup)
{
    HKEY root;
    if (RegOpenKeyExW(hive, APP_PATHS_SUBKEY, 0, KEY_READ | wow, &root) != ERROR_SUCCESS) return;

    for (DWORD i = 0;; i++) {
        wchar_t sub[256];
        DWORD sub_len = 256;
        LONG rc = RegEnumKeyExW(root, i, sub, &sub_len, NULL, NULL, NULL, NULL);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;

        HKEY key;
        if (RegOpenKeyExW(root, sub, 0, KEY_QUERY_VALUE | wow, &key) != ERROR_SUCCESS) continue;

        wchar_t raw[MAX_PATH * 2];
        DWORD type = 0, bytes = sizeof(raw) - sizeof(wchar_t);
        LONG vr = RegQueryValueExW(key, NULL, NULL, &type, (LPBYTE)raw, &bytes);
        RegCloseKey(key);
        if (vr != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
        raw[bytes / sizeof(wchar_t)] = L'\0';

        wchar_t exe[MAX_PATH];
        if (!app_paths_clean_value(raw, exe, MAX_PATH)) continue;
        if (!has_exe_extension(exe) || !PathFileExistsW(exe)) continue;

        add_exe(seg, dedup, sub, exe);
    }
    RegCloseKey(root);
}

void app_paths_scan(Segment *seg, struct DedupSet *dedup)
{
    scan_hive(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, seg, dedup);
    scan_hive(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, seg, dedup);
    scan_hive(HKEY_CURRENT_USER, 0, seg, dedup);
}
