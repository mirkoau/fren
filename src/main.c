#include <windows.h>
#include <objbase.h>
#include <mmsystem.h>
#include "resource.h"

#pragma comment(lib, "winmm.lib")

#include "config.h"
#include "window.h"
#include "gfx.h"
#include "icon_loader.h"
#include "indexer.h"
#include "file_indexer.h"
#include "file_search_worker.h"
#include "extract_worker.h"
#include "content_indexer.h"
#include "content_search.h"
#include "svc_install.h"
#include "usage.h"
#include "query_memory.h"
#include "tray.h"
#include "settings.h"
#include "fullscreen.h"
#include "aliases.h"
#include "blocklist.h"
#include "sound.h"
#include "file_util.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static const wchar_t *MUTEX_NAME = L"FrenSingleInstance";
static const int HOTKEY_ID = 1;

static const wchar_t *RUN_KEY =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t *RUN_VALUE = L"fren";

static LauncherWindow g_launcher = {0};
static Indexer g_indexer = {0};
static UsageData g_usage = {0};
static QueryMemory g_query_memory = {0};
static FrenConfig g_config = {0};
static AliasData g_aliases = {0};
static BlockList g_blocklist = {0};

static bool startup_registry_present(void)
{
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, RRF_RT_REG_SZ,
                        NULL, NULL, NULL) == ERROR_SUCCESS;
}

static void set_startup_registry(bool enable)
{
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &hKey)
        != ERROR_SUCCESS)
        return;

    if (enable) {
        /* Quoted, so a path with spaces can't be misread as a shorter exe + args. */
        wchar_t exe_path[MAX_PATH], cmd[MAX_PATH + 2];
        DWORD n = GetModuleFileNameW(NULL, exe_path, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            swprintf(cmd, ARRAYSIZE(cmd), L"\"%s\"", exe_path);
            RegSetValueExW(hKey, RUN_VALUE, 0, REG_SZ, (BYTE *)cmd,
                           (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
        }
    } else {
        RegDeleteValueW(hKey, RUN_VALUE);
    }
    RegCloseKey(hKey);
}

/* Text search has no thread and no database while it is off. */
static void content_start(void)
{
    if (!g_config.content_search) return;
    content_indexer_start(&g_config);
    content_search_start(g_launcher.hwnd, WM_FREN_CONTENT_RESULTS, &g_usage);
}

static void content_stop(void)
{
    content_search_stop();
    content_indexer_stop();
}

static const wchar_t *MSG_CLASS = L"FrenMsg";

static LRESULT CALLBACK msg_wnd_proc(HWND hwnd, UINT msg,
                                      WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_HOTKEY:
        if (wParam == HOTKEY_ID) {
            if (window_is_visible(&g_launcher)) {
                window_hide(&g_launcher);
            } else {
                if (g_config.block_on_fullscreen && is_fullscreen_app_running())
                    return 0;
                window_show(&g_launcher);
            }
        }
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP) {
            tray_show_menu(hwnd);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_SETTINGS: {
            bool old_startup = g_config.open_on_startup;
            bool old_steam = g_config.index_steam;
            bool old_pf = g_config.index_program_files;
            bool old_sysshortcuts = g_config.index_system_shortcuts;
            IndexFrequency old_freq = g_config.index_frequency;
            int old_dir_count = g_config.indexed_dir_count;
            wchar_t old_dirs[MAX_INDEXED_DIRS][MAX_PATH];
            memcpy(old_dirs, g_config.indexed_directories, sizeof(old_dirs));
            ColorThemeId old_color = g_config.color_theme;
            ShapeThemeId old_shape = g_config.shape_theme;
            bool old_popular = g_config.show_popular;
            bool old_files = g_config.index_files;
            int old_root_count = g_config.file_root_count;
            int old_excl_count = g_config.file_exclude_count;
            wchar_t old_roots[MAX_FILE_ROOTS][MAX_PATH];
            wchar_t old_excl[MAX_FILE_EXCLUDES][MAX_PATH];
            memcpy(old_roots, g_config.file_roots, sizeof(old_roots));
            memcpy(old_excl, g_config.file_excludes, sizeof(old_excl));
            bool old_content = g_config.content_search;
            int old_croot_count = g_config.content_root_count;
            wchar_t old_croots[MAX_CONTENT_ROOTS][MAX_PATH];
            memcpy(old_croots, g_config.content_roots, sizeof(old_croots));

            /* 1 ms timer resolution for the dialog's animation ticks, only while it is open
             * (the launcher holds its own while it is on screen). */
            timeBeginPeriod(1);
            SettingsActions asked = settings_show(hwnd, g_launcher.hInstance, &g_config,
                                                  &g_aliases, &g_blocklist);
            timeEndPeriod(1);

            if (g_config.open_on_startup != old_startup)
                set_startup_registry(g_config.open_on_startup);

            /* The indexer scans from its own config copy, so every index-
             * affecting change must be pushed (not just a reindex poke) or the
             * rebuild runs against the old dirs/toggles. update_config also
             * wakes the thread to rebuild. */
            bool dirs_changed = (g_config.indexed_dir_count != old_dir_count) ||
                memcmp(old_dirs, g_config.indexed_directories,
                       sizeof(old_dirs)) != 0;
            if (dirs_changed ||
                g_config.index_frequency != old_freq ||
                g_config.index_steam != old_steam ||
                g_config.index_program_files != old_pf ||
                g_config.index_system_shortcuts != old_sysshortcuts)
                indexer_update_config(&g_indexer, &g_config);

            bool excl_changed = g_config.file_exclude_count != old_excl_count ||
                memcmp(old_excl, g_config.file_excludes, sizeof(old_excl)) != 0;

            /* Both indexers read their folders once at start: restart them. */
            if (g_config.content_search != old_content || excl_changed || asked.delete_index ||
                g_config.content_root_count != old_croot_count ||
                memcmp(old_croots, g_config.content_roots, sizeof(old_croots)) != 0) {
                content_stop();
                if (asked.delete_index) content_indexer_delete_index();
                content_start();
            }
            if (asked.rebuild_index && g_config.content_search) content_indexer_rebuild();

            bool files_changed = excl_changed || g_config.index_files != old_files ||
                g_config.file_root_count != old_root_count ||
                memcmp(old_roots, g_config.file_roots, sizeof(old_roots)) != 0;
            if (files_changed) {
                file_indexer_stop();
                if (g_config.index_files) file_indexer_start_from_config(&g_config);
            }
            file_search_set_include_hidden(g_config.file_include_hidden);

            if (g_config.color_theme != old_color ||
                g_config.shape_theme != old_shape)
                window_set_theme(&g_launcher, g_config.color_theme,
                                 g_config.shape_theme);

            if (g_config.show_popular != old_popular)
                window_update_chips(&g_launcher);   /* re-evaluates on next open */

            sound_set_enabled(g_config.sound_effects);
            return 0;
        }
        case IDM_REINDEX:
            indexer_reindex(&g_indexer);
            return 0;
        case IDM_QUIT:
            PostQuitMessage(0);
            return 0;
        }
        break;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrev,
                    LPWSTR lpCmdLine, int nCmdShow)
{
    (void)hPrev;
    (void)nCmdShow;

    /* The document extraction process: must not touch the instance mutex or any user data. */
    if (extract_worker_is_cmdline(lpCmdLine)) return extract_worker_main(lpCmdLine);

    /* --install-service / --uninstall-service (and the elevated --do-* children they
     * spawn) act and exit; they never start the launcher or touch the instance mutex. */
    int svc_exit = 0;
    if (svc_install_handle_cmdline(lpCmdLine, &svc_exit)) return svc_exit;

    HANDLE hMutex = CreateMutexW(NULL, TRUE, MUTEX_NAME);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    config_load(&g_config);

    usage_init(&g_usage);
    usage_load(&g_usage);

    query_memory_init(&g_query_memory);
    query_memory_load(&g_query_memory);

    blocklist_init(&g_blocklist);
    blocklist_load(&g_blocklist);

    aliases_init(&g_aliases);
    {
        /* Load embedded defaults JSON resource. */
        HRSRC hRes = FindResourceW(hInstance, MAKEINTRESOURCEW(IDR_ALIASES_JSON), RT_RCDATA);
        const char *defaults_text = NULL;
        char *defaults_owned = NULL;
        if (hRes) {
            HGLOBAL hMem = LoadResource(hInstance, hRes);
            DWORD sz = SizeofResource(hInstance, hRes);
            const void *data = hMem ? LockResource(hMem) : NULL;
            if (data && sz > 0) {
                defaults_owned = (char *)malloc((size_t)sz + 1);
                if (defaults_owned) {
                    memcpy(defaults_owned, data, sz);
                    defaults_owned[sz] = '\0';
                    defaults_text = defaults_owned;
                }
            }
        }
        wchar_t apath[MAX_PATH];
        bool have_path = file_data_path(ALIASES_FILE, apath, MAX_PATH);
        aliases_load_from(&g_aliases, defaults_text, have_path ? apath : NULL);
        free(defaults_owned);
    }

    indexer_init(&g_indexer);
    indexer_start(&g_indexer, &g_config);
    if (g_config.index_files) file_indexer_start_from_config(&g_config);

    if (!window_create(&g_launcher, hInstance, &g_indexer)) {
        indexer_stop(&g_indexer);
        CoUninitialize();
        CloseHandle(hMutex);
        return 1;
    }
    icon_loader_start(g_launcher.hwnd, WM_FREN_ICON_READY);
    file_search_worker_start(g_launcher.hwnd, WM_FREN_FILE_RESULTS, &g_usage);
    file_search_set_include_hidden(g_config.file_include_hidden);
    content_start();
    g_launcher.usage = &g_usage;
    g_launcher.query_memory = &g_query_memory;
    g_launcher.aliases = &g_aliases;
    g_launcher.blocklist = &g_blocklist;
    g_launcher.config = &g_config;
    window_set_theme(&g_launcher, g_config.color_theme, g_config.shape_theme);

    sound_init(hInstance);
    sound_set_enabled(g_config.sound_effects);

    // Create hidden message window for tray and hotkey
    WNDCLASSEXW mc = {
        .cbSize = sizeof(WNDCLASSEXW),
        .lpfnWndProc = msg_wnd_proc,
        .hInstance = hInstance,
        .lpszClassName = MSG_CLASS,
    };
    RegisterClassExW(&mc);
    HWND hMsg = CreateWindowExW(0, MSG_CLASS, L"", 0,
                                0, 0, 0, 0, HWND_MESSAGE,
                                NULL, hInstance, NULL);

    RegisterHotKey(hMsg, HOTKEY_ID, MOD_ALT, VK_SPACE);

    /* Tray is always created: show_tray_icon is retired from the Settings UI
     * and the tray menu is the only way to quit, so never gate creation on it
     * (a legacy config.json with show_tray_icon=false would otherwise strand
     * the user with no tray and no way to exit). */
    tray_create(hMsg, hInstance);

    /* The Run-key entry, not config.json, decides whether fren starts with
     * Windows: the installer sets or clears it, Settings toggles it, and a
     * missing/corrupt config can't switch it off. Never DELETE here (cf. the
     * test-clobber bug fixed in f8bc17c); only rewrite a present entry so it
     * follows fren if the exe moved. */
    g_config.open_on_startup = startup_registry_present();
    if (g_config.open_on_startup)
        set_startup_registry(true);

    /* Ready for the hotkey; create the graphics device now so the first open is instant. */
    gfx_prewarm();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnregisterHotKey(hMsg, HOTKEY_ID);
    tray_destroy();
    icon_loader_stop();
    file_search_worker_stop();
    content_stop();
    window_destroy(&g_launcher);
    file_indexer_stop();
    indexer_stop(&g_indexer);
    gfx_shutdown();
    CoUninitialize();
    CloseHandle(hMutex);

    return (int)msg.wParam;
}
