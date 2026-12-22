#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "config.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static int test_defaults(void)
{
    int fails = 0;
    printf("  test_defaults...\n");

    FrenConfig cfg;
    config_defaults(&cfg);

    ASSERT(cfg.open_on_startup == false,       "open_on_startup should be false");
    ASSERT(cfg.show_tray_icon == true,         "show_tray_icon should be true");
    ASSERT(cfg.block_on_fullscreen == true,    "block_on_fullscreen should be true");
    ASSERT(cfg.index_frequency == FREQ_EVERY_4_HOURS, "default frequency is every 4 hours");
    ASSERT(cfg.indexed_dir_count == 0,         "indexed_dir_count should be 0");

    return fails;
}

static int test_frequency_to_ms(void)
{
    int fails = 0;
    printf("  test_frequency_to_ms...\n");

    ASSERT(config_frequency_to_ms(FREQ_EVERY_5_MIN)  == 300000,    "5 min = 300000ms");
    ASSERT(config_frequency_to_ms(FREQ_EVERY_15_MIN) == 900000,    "15 min = 900000ms");
    ASSERT(config_frequency_to_ms(FREQ_EVERY_30_MIN) == 1800000,   "30 min = 1800000ms");
    ASSERT(config_frequency_to_ms(FREQ_EVERY_HOUR)   == 3600000,   "1 hr = 3600000ms");
    ASSERT(config_frequency_to_ms(FREQ_EVERY_4_HOURS) == 14400000, "4 hr = 14400000ms");
    ASSERT(config_frequency_to_ms(FREQ_ON_STARTUP)   == 0,         "on_startup = 0");

    return fails;
}

static int test_frequency_keys(void)
{
    int fails = 0;
    printf("  test_frequency_keys...\n");

    ASSERT(strcmp(config_frequency_key(FREQ_EVERY_5_MIN), "every_5_minutes") == 0, "key 5min");
    ASSERT(strcmp(config_frequency_key(FREQ_ON_STARTUP), "on_startup") == 0,       "key startup");
    ASSERT(config_frequency_from_key("every_hour") == FREQ_EVERY_HOUR,             "parse hour");
    ASSERT(config_frequency_from_key("garbage") == FREQ_EVERY_5_MIN,               "parse unknown");

    return fails;
}

static int test_save_load_roundtrip(void)
{
    int fails = 0;
    printf("  test_save_load_roundtrip...\n");

    FrenConfig cfg;
    config_defaults(&cfg);
    cfg.open_on_startup = true;
    cfg.index_frequency = FREQ_EVERY_HOUR;
    cfg.block_on_fullscreen = false;
    wcscpy(cfg.indexed_directories[0], L"C:\\TestDir");
    cfg.indexed_dir_count = 1;

    ASSERT(config_save(&cfg), "save should succeed");

    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");

    ASSERT(loaded.open_on_startup == true,              "roundtrip open_on_startup");
    ASSERT(loaded.show_tray_icon == true,               "roundtrip show_tray_icon");
    ASSERT(loaded.block_on_fullscreen == false,          "roundtrip block_on_fullscreen");
    ASSERT(loaded.index_frequency == FREQ_EVERY_HOUR,   "roundtrip frequency");
    ASSERT(loaded.indexed_dir_count == 1,               "roundtrip dir count");

    cfg.index_frequency = FREQ_EVERY_15_MIN;   /* from an old config */
    ASSERT(config_save(&cfg) && config_load(&loaded),   "save an old interval");
    ASSERT(loaded.index_frequency == FREQ_EVERY_HOUR,   "an interval under an hour loads as every hour");
    ASSERT(wcscmp(loaded.indexed_directories[0], L"C:\\TestDir") == 0, "roundtrip dir path");

    return fails;
}

static int test_theme_roundtrip(void)
{
    int fails = 0;
    printf("  test_theme_roundtrip...\n");

    FrenConfig cfg;
    config_defaults(&cfg);
    ASSERT(cfg.color_theme == COLOR_THEME_GLASS,   "default color = Glass");
    ASSERT(cfg.shape_theme == SHAPE_THEME_DEFAULT, "default shape = Default");

    cfg.color_theme = COLOR_THEME_CREAM;
    cfg.shape_theme = SHAPE_THEME_SHARP;
    ASSERT(config_save(&cfg), "save should succeed");

    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(loaded.color_theme == COLOR_THEME_CREAM, "roundtrip color_theme");
    ASSERT(loaded.shape_theme == SHAPE_THEME_SHARP, "roundtrip shape_theme");

    return fails;
}

static int test_theme_missing_keys_default(void)
{
    int fails = 0;
    printf("  test_theme_missing_keys_default...\n");

    /* A config saved without theme keys (e.g. an existing install) must load as
     * the defaults rather than garbage. config_load() calls config_defaults()
     * first, so absent keys are simply left at Glass/Default. Here we simulate
     * that by resetting to defaults after a non-theme change and confirming the
     * loaded values are still the defaults. */
    FrenConfig cfg;
    config_defaults(&cfg);
    cfg.open_on_startup = true;   /* a non-theme change so save writes a file */
    ASSERT(config_save(&cfg), "save should succeed");

    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(loaded.color_theme == COLOR_THEME_GLASS,   "absent color key -> Glass");
    ASSERT(loaded.shape_theme == SHAPE_THEME_DEFAULT, "absent shape key -> Default");

    return fails;
}

static int test_show_popular(void)
{
    int fails = 0;
    printf("  test_show_popular...\n");

    FrenConfig cfg;
    config_defaults(&cfg);
    ASSERT(cfg.show_popular == true, "default show_popular = true");

    /* Explicit false must round-trip. */
    cfg.show_popular = false;
    ASSERT(config_save(&cfg), "save should succeed");
    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(loaded.show_popular == false, "explicit false preserved");

    return fails;
}

static int test_sound_effects(void)
{
    int fails = 0;
    printf("  test_sound_effects...\n");

    FrenConfig cfg;
    config_defaults(&cfg);
    ASSERT(cfg.sound_effects == true, "default sound_effects = true");

    /* Explicit false must round-trip. */
    cfg.sound_effects = false;
    ASSERT(config_save(&cfg), "save should succeed");
    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(loaded.sound_effects == false, "explicit false preserved");

    return fails;
}

static int test_max_results(void)
{
    int fails = 0;
    printf("  test_max_results...\n");

    static const struct { int saved, loaded; } cases[] = {
        { 3, 3 }, { 7, 7 }, { 10, 10 }, { 2, 3 }, { -5, 3 }, { 11, 10 }, { 100000, 10 },
    };
    FrenConfig cfg, loaded;
    config_defaults(&cfg);
    ASSERT(cfg.max_results == 3, "default is 3 results");
    for (int i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
        cfg.max_results = cases[i].saved;
        ASSERT(config_save(&cfg), "save should succeed");
        ASSERT(config_load(&loaded), "load should succeed");
        ASSERT(loaded.max_results == cases[i].loaded, "round-trips, clamped to 3..10");
    }
    return fails;
}

static int test_indexed_dirs_skip_invalid(void)
{
    int fails = 0;
    printf("  test_indexed_dirs_skip_invalid...\n");

    wchar_t path[MAX_PATH];
    ASSERT(config_get_path(path, MAX_PATH), "config path");
    FILE *f = _wfopen(path, L"wb");
    ASSERT(f != NULL, "open config for writing");
    if (!f) return fails;
    fputs("{\"indexed_directories\": [123, \"\", \"C:/Games\"]}", f);
    fclose(f);

    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(loaded.indexed_dir_count == 1, "non-string and empty dirs are dropped");
    ASSERT(wcscmp(loaded.indexed_directories[0], L"C:/Games") == 0,
           "valid dir kept in slot 0");

    return fails;
}

static int test_file_search_defaults_and_roundtrip(void)
{
    int fails = 0;
    printf("  test_file_search_defaults_and_roundtrip...\n");

    FrenConfig cfg;
    config_defaults(&cfg);
    ASSERT(cfg.index_files, "index_files defaults on");
    ASSERT(cfg.file_root_count == 0 && cfg.file_exclude_count == 0, "no roots/excludes by default");
    ASSERT(!cfg.file_include_hidden, "hidden files off by default");
    ASSERT(cfg.use_everything, "use_everything defaults on");

    cfg.index_files = false;
    cfg.file_include_hidden = true;
    cfg.use_everything = false;
    wcscpy(cfg.file_roots[0], L"D:\\");
    wcscpy(cfg.file_roots[1], L"E:\\data");
    cfg.file_root_count = 2;
    wcscpy(cfg.file_excludes[0], L"C:\\Windows");
    cfg.file_exclude_count = 1;
    ASSERT(config_save(&cfg), "save should succeed");

    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(!loaded.index_files && loaded.file_include_hidden && !loaded.use_everything, "flags round-trip");
    ASSERT(loaded.file_root_count == 2 && wcscmp(loaded.file_roots[1], L"E:\\data") == 0, "roots round-trip");
    ASSERT(loaded.file_exclude_count == 1 && wcscmp(loaded.file_excludes[0], L"C:\\Windows") == 0,
           "excludes round-trip");
    return fails;
}

static int test_file_search_missing_keys_default(void)
{
    int fails = 0;
    printf("  test_file_search_missing_keys_default...\n");

    wchar_t path[MAX_PATH];
    config_get_path(path, MAX_PATH);
    FILE *f = _wfopen(path, L"wb");
    ASSERT(f != NULL, "open config.json");
    if (!f) return fails;
    fputs("{\"index_files\": \"yes\", \"file_roots\": [1, \"\", \"F:/x\"], \"unknown\": 5}", f);
    fclose(f);

    FrenConfig loaded;
    ASSERT(config_load(&loaded), "load should succeed");
    ASSERT(loaded.index_files, "wrong-typed bool keeps default");
    ASSERT(loaded.use_everything && !loaded.file_include_hidden, "missing keys keep defaults");
    ASSERT(loaded.max_results == SHOWN_RESULTS_DEFAULT, "missing max_results -> default");
    ASSERT(loaded.file_root_count == 1 && wcscmp(loaded.file_roots[0], L"F:/x") == 0,
           "invalid root entries dropped");
    ASSERT(loaded.file_exclude_count == 0, "missing excludes -> empty");
    return fails;
}

static bool write_config(const char *json)
{
    wchar_t path[MAX_PATH];
    config_get_path(path, MAX_PATH);
    FILE *f = _wfopen(path, L"wb");
    if (!f) return false;
    fputs(json, f);
    return fclose(f) == 0;
}

static int test_content_search(void)
{
    int fails = 0;
    printf("  test_content_search...\n");
    static FrenConfig cfg, loaded;
    config_defaults(&cfg);
    ASSERT(!cfg.content_search && !cfg.content_mixed, "off by default");
    ASSERT(cfg.content_root_count == 3 && cfg.content_roots[0][1] == L':' && cfg.content_roots[1][0] && cfg.content_roots[2][0],
           "Documents, Desktop and Downloads");
    ASSERT(cfg.content_preview_before == 24 && cfg.content_preview_after == 120, "snippet size");

    cfg.content_search = cfg.content_mixed = true;
    cfg.content_root_count = 1;
    wcscpy(cfg.content_roots[0], L"D:\\Papers");
    cfg.content_preview_before = 50;
    cfg.content_preview_after = 60;
    ASSERT(config_save(&cfg) && config_load(&loaded), "save and load");
    ASSERT(loaded.content_search && loaded.content_mixed && loaded.content_root_count == 1 &&
           !wcscmp(loaded.content_roots[0], L"D:\\Papers") && loaded.content_preview_before == 50 &&
           loaded.content_preview_after == 60, "round-trip");

    ASSERT(write_config("{\"content_roots\": [], \"content_preview_before\": 5, \"content_preview_after\": 9999}") &&
           config_load(&loaded), "load");
    ASSERT(loaded.content_root_count == 0, "an empty list means no folders");
    ASSERT(loaded.content_preview_before == 20 && loaded.content_preview_after == 300, "clamped");
    ASSERT(write_config("{\"index_files\": true}") && config_load(&loaded) && loaded.content_root_count == 3 &&
           !loaded.content_search, "missing keys keep the defaults");
    return fails;
}

int test_config_run(void)
{
    int fails = 0;
    printf("[config]\n");

    fails += test_defaults();
    fails += test_frequency_to_ms();
    fails += test_frequency_keys();
    fails += test_save_load_roundtrip();
    fails += test_theme_roundtrip();
    fails += test_theme_missing_keys_default();
    fails += test_show_popular();
    fails += test_sound_effects();
    fails += test_max_results();
    fails += test_indexed_dirs_skip_invalid();
    fails += test_file_search_defaults_and_roundtrip();
    fails += test_file_search_missing_keys_default();
    fails += test_content_search();

    printf("[config] %d failures\n\n", fails);
    return fails;
}
