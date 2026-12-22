#include <windows.h>
#include <shlwapi.h>
#include <stdio.h>
#include "extract_worker.h"
#include "file_util.h"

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
int test_steam_vdf_run(void);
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
int test_svc_proto_run(void);
int test_svc_policy_run(void);
int test_motion_run(void);
int test_dpi_run(void);
int test_content_db_run(void);
int test_code_tint_run(void);
int test_preview_layout_run(void);
int test_doc_glyphs_run(void);
int test_content_search_run(void);
int test_content_match_run(void);
int test_content_query_run(void);
int test_content_indexer_run(void);
int test_content_scan_run(void);
int test_extract_worker_run(void);
int test_extract_office_run(void);
int test_extract_run(void);

/* The suites exercise the real save+load code, which writes to file_data_path().
 * This build of it has no %APPDATA% path at all (FREN_TESTS): it fails until given a
 * directory, and gets one private to this process, so no run - crashed, killed or
 * overlapping another - can touch the user's data. */
static wchar_t g_data_dir[MAX_PATH];

static bool use_private_data_dir(void)
{
    wchar_t tmp[MAX_PATH], got[MAX_PATH];
    if (file_data_path(L"x", got, MAX_PATH)) return false;   /* not the FREN_TESTS build */
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (n == 0 || n >= MAX_PATH) return false;

    /* A killed run leaves its directory behind and pids get reused: never share one. */
    int len = 0;
    for (int i = 0; ; i++) {
        if (i == 1000) return false;
        len = _snwprintf(g_data_dir, MAX_PATH, L"%sfren_tests_%lu_%d", tmp, GetCurrentProcessId(), i);
        if (len < 0 || len >= MAX_PATH) return false;
        if (CreateDirectoryW(g_data_dir, NULL)) break;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    file_data_set_dir(g_data_dir);
    /* Suites use fixed file names under GetTempPathW: keep those per-process too. */
    if (!SetEnvironmentVariableW(L"TMP", g_data_dir)) return false;
    return file_data_path(L"x", got, MAX_PATH) && wcsncmp(got, g_data_dir, (size_t)len) == 0;
}

static void remove_private_data_dir(void)
{
    wchar_t p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%s\\*", g_data_dir);
    p[MAX_PATH - 1] = L'\0';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(p, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            int len = _snwprintf(p, MAX_PATH, L"%s\\%s", g_data_dir, fd.cFileName);
            if (len > 0 && len < MAX_PATH) DeleteFileW(p);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(g_data_dir);
}

int main(void)
{
    /* The extraction tests start this exe again as their worker process. */
    const wchar_t *args = PathGetArgsW(GetCommandLineW());
    if (extract_worker_is_cmdline(args)) return extract_worker_main(args);

    setvbuf(stdout, NULL, _IONBF, 0);   /* keep the output of a crashing test (e.g. an ASan abort) */
    int failures = 0;
    printf("=== fren Tests ===\n\n");

    if (!use_private_data_dir()) {
        printf("cannot create a private data directory; not running\n\n=== FAILURES ===\n");
        return 1;
    }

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
    failures += test_steam_vdf_run();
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
    failures += test_svc_proto_run();
    failures += test_svc_policy_run();
    failures += test_motion_run();
    failures += test_dpi_run();
    failures += test_content_db_run();
    failures += test_code_tint_run();
    failures += test_preview_layout_run();
    failures += test_doc_glyphs_run();
    failures += test_content_search_run();
    failures += test_content_match_run();
    failures += test_content_query_run();
    failures += test_content_indexer_run();
    failures += test_content_scan_run();
    failures += test_extract_worker_run();
    failures += test_extract_office_run();
    failures += test_extract_run();

    remove_private_data_dir();

    printf("\n=== %s ===\n", failures ? "FAILURES" : "ALL PASSED");
    return failures ? 1 : 0;
}
