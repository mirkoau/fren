#ifndef CONFIG_H
#define CONFIG_H

#include <windows.h>
#include <stdbool.h>
#include "theme.h"

#define MAX_INDEXED_DIRS 64
#define FREQ_COUNT 6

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
    bool sound_effects;
    IndexFrequency index_frequency;
    wchar_t indexed_directories[MAX_INDEXED_DIRS][MAX_PATH];
    int indexed_dir_count;
    ColorThemeId color_theme;
    ShapeThemeId shape_theme;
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
