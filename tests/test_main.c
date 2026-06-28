#include <stdio.h>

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

int main(void)
{
    int failures = 0;
    printf("=== fren Tests ===\n\n");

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

    printf("\n=== %s ===\n", failures ? "FAILURES" : "ALL PASSED");
    return failures ? 1 : 0;
}
