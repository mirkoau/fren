#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>

int test_search_run(void);
int test_config_run(void);
int test_usage_run(void);
int test_dedup_run(void);
int test_installed_apps_run(void);
int test_uwp_apps_run(void);
int test_program_files_run(void);
int test_query_memory_run(void);
int test_lnk_parse_run(void);
int test_aliases_run(void);
int test_blocklist_run(void);
int test_calc_run(void);
int test_theme_run(void);
int test_frequent_run(void);
int test_index_cache_run(void);
int test_steam_appinfo_run(void);
int test_strconv_run(void);
int test_icon_cache_run(void);
int test_segments_run(void);
int test_watcher_run(void);
int test_app_paths_run(void);
int test_file_store_run(void);
int test_file_crawl_run(void);
int test_file_watch_run(void);
int test_file_persist_run(void);
int test_file_search_run(void);
int test_file_indexer_run(void);
int test_result_merge_run(void);
int test_everything_ipc_run(void);
int test_usn_run(void);
int test_svc_proto_run(void);
int test_svc_policy_run(void);
int test_motion_run(void);

/* The suites exercise the real config/usage/etc. save+load code, which writes to
 * %APPDATA%\fren\*.json — the very files the user's running fren reads. Without
 * isolation a test run silently overwrites real settings (the last config test
 * leaves open_on_startup + show_popular off). So we snapshot every data file the
 * suites touch before running and restore the exact original bytes afterward,
 * leaving the user's real config, usage history, aliases, etc. untouched. */
static const wchar_t *kDataFiles[] = {
    L"config.json", L"usage.json", L"aliases.json",
    L"blocklist.json", L"query_memory.json",
};
#define NDATA (sizeof(kDataFiles) / sizeof(kDataFiles[0]))

static wchar_t  g_data_dir[MAX_PATH];        /* %APPDATA%\fren (empty = unavailable) */
static char    *g_backup[NDATA];             /* original bytes, NULL if file absent */
static long     g_backup_len[NDATA];

static void data_path(wchar_t *out, const wchar_t *file)
{
    _snwprintf(out, MAX_PATH, L"%s\\%s", g_data_dir, file);
}

static void snapshot_user_data(void)
{
    wchar_t appdata[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata))) {
        g_data_dir[0] = L'\0';
        return;
    }
    _snwprintf(g_data_dir, MAX_PATH, L"%s\\fren", appdata);

    for (size_t i = 0; i < NDATA; i++) {
        g_backup[i] = NULL;
        g_backup_len[i] = 0;
        wchar_t p[MAX_PATH];
        data_path(p, kDataFiles[i]);
        FILE *f = _wfopen(p, L"rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0) {
            char *buf = (char *)malloc((size_t)n);
            if (buf && fread(buf, 1, (size_t)n, f) == (size_t)n) {
                g_backup[i] = buf;
                g_backup_len[i] = n;
            } else {
                free(buf);
            }
        } else {
            /* existed but empty: non-NULL sentinel so restore recreates it */
            g_backup[i] = (char *)malloc(1);
            g_backup_len[i] = 0;
        }
        fclose(f);
    }
}

static void restore_user_data(void)
{
    if (!g_data_dir[0]) return;
    for (size_t i = 0; i < NDATA; i++) {
        wchar_t p[MAX_PATH];
        data_path(p, kDataFiles[i]);
        if (g_backup[i]) {
            FILE *f = _wfopen(p, L"wb");
            if (f) {
                if (g_backup_len[i] > 0)
                    fwrite(g_backup[i], 1, (size_t)g_backup_len[i], f);
                fclose(f);
            }
            free(g_backup[i]);
            g_backup[i] = NULL;
        } else {
            _wremove(p);   /* file was absent originally: drop any test-created one */
        }
    }
}

int main(void)
{
    int failures = 0;
    printf("=== fren Tests ===\n\n");

    snapshot_user_data();

    failures += test_search_run();
    failures += test_config_run();
    failures += test_usage_run();
    failures += test_dedup_run();
    failures += test_installed_apps_run();
    failures += test_uwp_apps_run();
    failures += test_program_files_run();
    failures += test_query_memory_run();
    failures += test_lnk_parse_run();
    failures += test_aliases_run();
    failures += test_blocklist_run();
    failures += test_calc_run();
    failures += test_theme_run();
    failures += test_frequent_run();
    failures += test_index_cache_run();
    failures += test_steam_appinfo_run();
    failures += test_strconv_run();
    failures += test_icon_cache_run();
    failures += test_segments_run();
    failures += test_watcher_run();
    failures += test_app_paths_run();
    failures += test_file_store_run();
    failures += test_file_crawl_run();
    failures += test_file_watch_run();
    failures += test_file_persist_run();
    failures += test_file_search_run();
    failures += test_file_indexer_run();
    failures += test_result_merge_run();
    failures += test_everything_ipc_run();
    failures += test_usn_run();
    failures += test_svc_proto_run();
    failures += test_svc_policy_run();
    failures += test_motion_run();

    restore_user_data();

    printf("\n=== %s ===\n", failures ? "FAILURES" : "ALL PASSED");
    return failures ? 1 : 0;
}
