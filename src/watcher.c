#include "watcher.h"
#include "steam.h"
#include <shlobj.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Debounce (pure)                                                   */
/* ------------------------------------------------------------------ */

void dirty_mark(DirtyState *s, ULONGLONG now)
{
    if (!s->dirty) {
        s->dirty = true;
        s->first_signal = now;
    }
    s->last_signal = now;
}

/* Tick at which a dirty source becomes due. */
static ULONGLONG due_at(const DirtyState *s)
{
    ULONGLONG quiet = s->last_signal + WATCH_QUIET_MS;
    ULONGLONG cap   = s->first_signal + WATCH_MAX_WAIT_MS;
    return quiet < cap ? quiet : cap;
}

bool dirty_due(const DirtyState *s, ULONGLONG now)
{
    return s->dirty && now >= due_at(s);
}

DWORD watcher_next_timeout(const DirtyState *s, int n, ULONGLONG now)
{
    bool any = false;
    ULONGLONG earliest = 0;
    for (int i = 0; i < n; i++) {
        if (!s[i].dirty) continue;
        ULONGLONG d = due_at(&s[i]);
        if (!any || d < earliest) { earliest = d; any = true; }
    }
    if (!any) return INFINITE;
    return earliest > now ? (DWORD)(earliest - now) : 0;
}

/* ------------------------------------------------------------------ */
/*  Handle set                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    HANDLE     handle;     /* change-notification handle, or the registry event */
    ScanSource src;
    HKEY       key;        /* non-NULL for registry watches */
} WatchItem;

struct Watcher {
    WatchItem items[WATCH_MAX_HANDLES];
    int       count;
};

#define DIR_FILTER (FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | \
                    FILE_NOTIFY_CHANGE_LAST_WRITE)
#define REG_FILTER (REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET)

static void add_dir(Watcher *w, const wchar_t *dir, bool recursive, ScanSource src)
{
    if (w->count >= WATCH_MAX_HANDLES || !dir || !dir[0]) return;
    HANDLE h = FindFirstChangeNotificationW(dir, recursive, DIR_FILTER);
    if (h == INVALID_HANDLE_VALUE) return;   /* missing dir: next full rebuild retries */
    w->items[w->count++] = (WatchItem){ .handle = h, .src = src, .key = NULL };
}

static void add_reg(Watcher *w, HKEY hive, const wchar_t *subkey, REGSAM wow, ScanSource src)
{
    if (w->count >= WATCH_MAX_HANDLES) return;
    HKEY key = NULL;
    if (RegOpenKeyExW(hive, subkey, 0, KEY_NOTIFY | wow, &key) != ERROR_SUCCESS) return;
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);   /* auto-reset */
    if (!ev || RegNotifyChangeKeyValue(key, TRUE, REG_FILTER, ev, TRUE) != ERROR_SUCCESS) {
        if (ev) CloseHandle(ev);
        RegCloseKey(key);
        return;
    }
    w->items[w->count++] = (WatchItem){ .handle = ev, .src = src, .key = key };
}

#define UNINSTALL_KEY   L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"
#define APP_PATHS_KEY   L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths"
#define UWP_PACKAGES_KEY \
    L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages"

Watcher *watcher_create(const FrenConfig *cfg)
{
    Watcher *w = (Watcher *)calloc(1, sizeof(Watcher));
    if (!w) return NULL;

    wchar_t dir[MAX_PATH];

    /* Start Menu: both Programs folders, recursive. */
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, dir)))
        add_dir(w, dir, true, SRC_START_MENU);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, dir)))
        add_dir(w, dir, true, SRC_START_MENU);

    /* Indexed directories: the first 40 only; the rest rely on the timer. */
    for (int i = 0; i < cfg->indexed_dir_count && i < 40; i++)
        add_dir(w, cfg->indexed_directories[i], true, SRC_INDEXED_DIRS);

    /* Steam: each library's steamapps folder (appmanifest_*.acf), non-recursive. */
    if (cfg->index_steam) {
        wchar_t steam_path[MAX_PATH];
        if (steam_detect(steam_path, MAX_PATH)) {
            wchar_t libs[16][MAX_PATH];
            int n = steam_library_paths(steam_path, libs, 16);
            for (int i = 0; i < n; i++) {
                wchar_t apps[MAX_PATH];
                _snwprintf(apps, MAX_PATH, L"%s\\steamapps", libs[i]);
                apps[MAX_PATH - 1] = L'\0';
                add_dir(w, apps, false, SRC_STEAM);
            }
        }
    }

    /* Program Files roots (the three program_files.c scans), non-recursive. */
    if (cfg->index_program_files) {
        const wchar_t *envs[] = { L"ProgramFiles", L"ProgramFiles(x86)" };
        for (int i = 0; i < 2; i++) {
            DWORD n = GetEnvironmentVariableW(envs[i], dir, MAX_PATH);
            if (n > 0 && n < MAX_PATH) add_dir(w, dir, false, SRC_PROGRAM_FILES);
        }
        wchar_t local[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local))) {
            _snwprintf(dir, MAX_PATH, L"%s\\Programs", local);
            dir[MAX_PATH - 1] = L'\0';
            add_dir(w, dir, false, SRC_PROGRAM_FILES);
        }
    }

    /* Registry: Uninstall (both views + per-user), App Paths, UWP package catalog. */
    add_reg(w, HKEY_LOCAL_MACHINE, UNINSTALL_KEY, KEY_WOW64_64KEY, SRC_UNINSTALL);
    add_reg(w, HKEY_LOCAL_MACHINE, UNINSTALL_KEY, KEY_WOW64_32KEY, SRC_UNINSTALL);
    add_reg(w, HKEY_CURRENT_USER,  UNINSTALL_KEY, 0,               SRC_UNINSTALL);
    add_reg(w, HKEY_LOCAL_MACHINE, APP_PATHS_KEY, KEY_WOW64_64KEY, SRC_APP_PATHS);
    add_reg(w, HKEY_LOCAL_MACHINE, APP_PATHS_KEY, KEY_WOW64_32KEY, SRC_APP_PATHS);
    add_reg(w, HKEY_CURRENT_USER,  APP_PATHS_KEY, 0,               SRC_APP_PATHS);
    add_reg(w, HKEY_CURRENT_USER,  UWP_PACKAGES_KEY, 0,            SRC_UWP);

    return w;
}

void watcher_destroy(Watcher *w)
{
    if (!w) return;
    for (int i = 0; i < w->count; i++) {
        WatchItem *it = &w->items[i];
        if (it->key) {
            RegCloseKey(it->key);
            CloseHandle(it->handle);
        } else {
            FindCloseChangeNotification(it->handle);
        }
    }
    free(w);
}

int watcher_collect(const Watcher *w, HANDLE *out, int cap)
{
    if (!w) return 0;
    int n = w->count < cap ? w->count : cap;
    for (int i = 0; i < n; i++) out[i] = w->items[i].handle;
    return n;
}

ScanSource watcher_on_signal(Watcher *w, int item)
{
    WatchItem *it = &w->items[item];
    if (it->key) {
        /* Registry notifications are one-shot: re-arm. */
        RegNotifyChangeKeyValue(it->key, TRUE, REG_FILTER, it->handle, TRUE);
    } else {
        FindNextChangeNotification(it->handle);
    }
    return it->src;
}
