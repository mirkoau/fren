#ifndef CONFIG_H
#define CONFIG_H

#include <windows.h>
#include <stdbool.h>
#include "theme.h"

#define MAX_INDEXED_DIRS 64
#define MAX_FILE_ROOTS 8
#define MAX_FILE_EXCLUDES 32
#define FREQ_COUNT 6

/* Rows the launcher shows at once (max_results). */
#define SHOWN_RESULTS_MIN     3
#define SHOWN_RESULTS_MAX     10
#define SHOWN_RESULTS_DEFAULT 3

typedef enum {
    FREQ_EVERY_5_MIN = 0,   /* retained for back-compat; not offered in Settings UI */
    FREQ_EVERY_15_MIN,
    FREQ_EVERY_30_MIN,
    FREQ_EVERY_HOUR,
    FREQ_EVERY_4_HOURS,
    FREQ_ON_STARTUP
} IndexFrequency;

typedef struct {
    bool open_on_startup;
    bool show_tray_icon;
    bool block_on_fullscreen;
    bool index_steam;
    bool index_program_files;
    bool index_system_shortcuts;
    bool show_popular;
    int max_results;            /* SHOWN_RESULTS_MIN..SHOWN_RESULTS_MAX */
    bool sound_effects;
    IndexFrequency index_frequency;
    wchar_t indexed_directories[MAX_INDEXED_DIRS][MAX_PATH];
    int indexed_dir_count;
    ColorThemeId color_theme;
    ShapeThemeId shape_theme;

    /* Whole-disk file search (file tier). */
    bool index_files;
    wchar_t file_roots[MAX_FILE_ROOTS][MAX_PATH];   /* count 0 = every fixed drive */
    int file_root_count;
    wchar_t file_excludes[MAX_FILE_EXCLUDES][MAX_PATH];
    int file_exclude_count;
    bool file_include_hidden;   /* hidden/system files are always stored, filtered at search time */
    bool use_everything;        /* delegate file search to a running Everything */
} FrenConfig;

bool config_get_path(wchar_t *buf, int buf_len);
bool config_load(FrenConfig *cfg);
bool config_save(const FrenConfig *cfg);
void config_defaults(FrenConfig *cfg);
DWORD config_frequency_to_ms(IndexFrequency freq);
const wchar_t *config_frequency_label(IndexFrequency freq);
const char *config_frequency_key(IndexFrequency freq);
IndexFrequency config_frequency_from_key(const char *key);

#endif
