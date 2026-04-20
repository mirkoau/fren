#include <stdio.h>

int test_search_run(void);
int test_config_run(void);
int test_usage_run(void);
int test_dedup_run(void);
int test_installed_apps_run(void);
int test_uwp_apps_run(void);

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

    printf("\n=== %s ===\n", failures ? "FAILURES" : "ALL PASSED");
    return failures ? 1 : 0;
}
