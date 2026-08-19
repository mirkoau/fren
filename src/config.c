#include "config.h"
#include "cJSON.h"
#include <shlobj.h>
#include <stdio.h>
#include <string.h>

static const struct {
    const char    *key;
    const wchar_t *label;
    DWORD          ms;
} FREQ_TABLE[FREQ_COUNT] = {
    {"every_5_minutes",  L"Every 5 minutes",  300000},
    {"every_15_minutes", L"Every 15 minutes", 900000},
    {"every_30_minutes", L"Every 30 minutes", 1800000},
    {"every_hour",       L"Every hour",       3600000},
    {"every_4_hours",    L"Every 4 hours",    14400000},
    {"on_startup",       L"On start-up",      0},
};

void config_defaults(FrenConfig *cfg)
{
    cfg->open_on_startup = false;
    cfg->show_tray_icon = true;
    cfg->block_on_fullscreen = true;
    cfg->index_steam = true;
    cfg->index_program_files = true;
    cfg->index_system_shortcuts = true;
    cfg->show_popular = true;
    cfg->sound_effects = true;
    cfg->index_frequency = FREQ_ON_STARTUP;
    cfg->indexed_dir_count = 0;
    memset(cfg->indexed_directories, 0, sizeof(cfg->indexed_directories));
    cfg->color_theme = COLOR_THEME_GLASS;
    cfg->shape_theme = SHAPE_THEME_DEFAULT;
}

bool config_get_path(wchar_t *buf, int buf_len)
{
    wchar_t appdata[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata)))
        return false;
    _snwprintf(buf, buf_len, L"%s\\fren\\config.json", appdata);
    return true;
}

DWORD config_frequency_to_ms(IndexFrequency freq)
{
    if (freq >= 0 && freq < FREQ_COUNT) return FREQ_TABLE[freq].ms;
    return FREQ_TABLE[0].ms;
}

const wchar_t *config_frequency_label(IndexFrequency freq)
{
    if (freq >= 0 && freq < FREQ_COUNT) return FREQ_TABLE[freq].label;
    return FREQ_TABLE[0].label;
}

const char *config_frequency_key(IndexFrequency freq)
{
    if (freq >= 0 && freq < FREQ_COUNT) return FREQ_TABLE[freq].key;
    return FREQ_TABLE[0].key;
}

IndexFrequency config_frequency_from_key(const char *key)
{
    for (int i = 0; i < FREQ_COUNT; i++) {
        if (strcmp(key, FREQ_TABLE[i].key) == 0) return (IndexFrequency)i;
    }
    return FREQ_EVERY_5_MIN;
}

bool config_save(const FrenConfig *cfg)
{
    wchar_t path[MAX_PATH];
    if (!config_get_path(path, MAX_PATH)) return false;

    wchar_t dir[MAX_PATH];
    wcscpy(dir, path);
    wchar_t *last_slash = wcsrchr(dir, L'\\');
    if (last_slash) {
        *last_slash = L'\0';
        CreateDirectoryW(dir, NULL);
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "open_on_startup", cfg->open_on_startup);
    cJSON_AddBoolToObject(root, "show_tray_icon", cfg->show_tray_icon);
    cJSON_AddBoolToObject(root, "block_on_fullscreen", cfg->block_on_fullscreen);
    cJSON_AddBoolToObject(root, "index_steam", cfg->index_steam);
    cJSON_AddBoolToObject(root, "index_program_files", cfg->index_program_files);
    cJSON_AddBoolToObject(root, "index_system_shortcuts", cfg->index_system_shortcuts);
    cJSON_AddBoolToObject(root, "show_popular", cfg->show_popular);
    cJSON_AddBoolToObject(root, "sound_effects", cfg->sound_effects);
    cJSON_AddStringToObject(root, "index_frequency",
                            config_frequency_key(cfg->index_frequency));
    cJSON_AddStringToObject(root, "color_theme",
                            theme_color_key(cfg->color_theme));
    cJSON_AddStringToObject(root, "shape_theme",
                            theme_shape_key(cfg->shape_theme));

    cJSON *dirs = cJSON_AddArrayToObject(root, "indexed_directories");
    for (int i = 0; i < cfg->indexed_dir_count; i++) {
        char utf8[MAX_PATH * 3];
        WideCharToMultiByte(CP_UTF8, 0, cfg->indexed_directories[i], -1,
                            utf8, sizeof(utf8), NULL, NULL);
        cJSON_AddItemToArray(dirs, cJSON_CreateString(utf8));
    }

    char *json_str = cJSON_Print(root);
    cJSON_Delete(root);
    if (!json_str) return false;

    FILE *f = _wfopen(path, L"w");
    if (!f) { free(json_str); return false; }
    fputs(json_str, f);
    fclose(f);
    free(json_str);
    return true;
}

bool config_load(FrenConfig *cfg)
{
    config_defaults(cfg);

    wchar_t path[MAX_PATH];
    if (!config_get_path(path, MAX_PATH)) return false;

    FILE *f = _wfopen(path, L"r");
    if (!f) return false;

    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);

    char *buf = (char *)malloc(len + 1);
    if (!buf) { fclose(f); return false; }
    fread(buf, 1, len, f);
    buf[len] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return false;

    cJSON *item;

    item = cJSON_GetObjectItem(root, "open_on_startup");
    if (cJSON_IsBool(item)) cfg->open_on_startup = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "show_tray_icon");
    if (cJSON_IsBool(item)) cfg->show_tray_icon = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "block_on_fullscreen");
    if (cJSON_IsBool(item)) cfg->block_on_fullscreen = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "index_steam");
    if (cJSON_IsBool(item)) cfg->index_steam = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "index_program_files");
    if (cJSON_IsBool(item)) cfg->index_program_files = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "index_system_shortcuts");
    if (cJSON_IsBool(item)) cfg->index_system_shortcuts = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "show_popular");
    if (cJSON_IsBool(item)) cfg->show_popular = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "sound_effects");
    if (cJSON_IsBool(item)) cfg->sound_effects = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "index_frequency");
    if (cJSON_IsString(item))
        cfg->index_frequency = config_frequency_from_key(item->valuestring);

    item = cJSON_GetObjectItem(root, "color_theme");
    if (cJSON_IsString(item))
        cfg->color_theme = theme_color_from_key(item->valuestring);

    item = cJSON_GetObjectItem(root, "shape_theme");
    if (cJSON_IsString(item))
        cfg->shape_theme = theme_shape_from_key(item->valuestring);

    cJSON *dirs = cJSON_GetObjectItem(root, "indexed_directories");
    if (cJSON_IsArray(dirs)) {
        int count = cJSON_GetArraySize(dirs);
        if (count > MAX_INDEXED_DIRS) count = MAX_INDEXED_DIRS;
        cfg->indexed_dir_count = count;
        for (int i = 0; i < count; i++) {
            cJSON *d = cJSON_GetArrayItem(dirs, i);
            if (cJSON_IsString(d)) {
                MultiByteToWideChar(CP_UTF8, 0, d->valuestring, -1,
                                    cfg->indexed_directories[i], MAX_PATH);
            }
        }
    }

    cJSON_Delete(root);
    return true;
}
