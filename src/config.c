#include "config.h"
#include "file_util.h"
#include "json_io.h"
#include "strconv.h"
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>

#define CONFIG_FILE L"config.json"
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

/* The user's real folders, wherever OneDrive or they moved them. */
static void default_content_roots(FrenConfig *cfg)
{
    const KNOWNFOLDERID *const IDS[] = { &FOLDERID_Documents, &FOLDERID_Desktop, &FOLDERID_Downloads };
    memset(cfg->content_roots, 0, sizeof(cfg->content_roots));
    cfg->content_root_count = 0;
    for (int i = 0; i < 3; i++) {
        wchar_t *p = NULL;
        if (SUCCEEDED(SHGetKnownFolderPath(IDS[i], KF_FLAG_DONT_VERIFY, NULL, &p)) && *p && wcslen(p) < MAX_PATH)
            wcscpy(cfg->content_roots[cfg->content_root_count++], p);
        CoTaskMemFree(p);
    }
}

void config_defaults(FrenConfig *cfg)
{
    cfg->open_on_startup = false;
    cfg->show_tray_icon = true;
    cfg->block_on_fullscreen = true;
    cfg->index_steam = true;
    cfg->index_program_files = true;
    cfg->index_system_shortcuts = true;
    cfg->show_popular = true;
    cfg->max_results = SHOWN_RESULTS_DEFAULT;
    cfg->sound_effects = true;
    cfg->index_frequency = FREQ_EVERY_4_HOURS;   /* safety net; the watcher does the real work */
    cfg->indexed_dir_count = 0;
    memset(cfg->indexed_directories, 0, sizeof(cfg->indexed_directories));
    cfg->color_theme = COLOR_THEME_GLASS;
    cfg->shape_theme = SHAPE_THEME_DEFAULT;
    cfg->index_files = true;
    cfg->file_root_count = 0;
    memset(cfg->file_roots, 0, sizeof(cfg->file_roots));
    cfg->file_exclude_count = 0;
    memset(cfg->file_excludes, 0, sizeof(cfg->file_excludes));
    cfg->file_include_hidden = false;
    cfg->use_everything = true;
    cfg->content_search = false;
    cfg->content_mixed = false;
    default_content_roots(cfg);
    cfg->content_preview_before = PREVIEW_BEFORE_DEFAULT;
    cfg->content_preview_after = PREVIEW_AFTER_DEFAULT;
}

static int preview_chars(cJSON *root, const char *key, int fallback)
{
    cJSON *item = cJSON_GetObjectItem(root, key);
    if (!cJSON_IsNumber(item)) return fallback;
    int v = item->valueint;
    return v < PREVIEW_CHARS_MIN ? PREVIEW_CHARS_MIN : v > PREVIEW_CHARS_MAX ? PREVIEW_CHARS_MAX : v;
}

static void save_path_list(cJSON *root, const char *key, const wchar_t *paths, int count)
{
    cJSON *arr = cJSON_AddArrayToObject(root, key);
    for (int i = 0; i < count; i++) {
        char *u = utf8_from_wide(paths + (size_t)i * MAX_PATH);
        if (u) { cJSON_AddItemToArray(arr, cJSON_CreateString(u)); free(u); }
    }
}

/* Keeps only non-empty strings that fit a slot (a cut-off path would name a different folder). */
static int load_path_list(cJSON *root, const char *key, wchar_t *paths, int max)
{
    cJSON *arr = cJSON_GetObjectItem(root, key);
    int count = 0;
    if (!cJSON_IsArray(arr)) return -1;
    cJSON *d;
    cJSON_ArrayForEach(d, arr) {
        if (count >= max) break;
        if (!cJSON_IsString(d) || !d->valuestring[0]) continue;
        wchar_t *slot = paths + (size_t)count * MAX_PATH;
        if (wide_from_utf8_exact(d->valuestring, slot, MAX_PATH) && slot[0])
            count++;
    }
    return count;
}

bool config_get_path(wchar_t *buf, int buf_len)
{
    return file_data_path(CONFIG_FILE, buf, (size_t)buf_len);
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

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "open_on_startup", cfg->open_on_startup);
    cJSON_AddBoolToObject(root, "show_tray_icon", cfg->show_tray_icon);
    cJSON_AddBoolToObject(root, "block_on_fullscreen", cfg->block_on_fullscreen);
    cJSON_AddBoolToObject(root, "index_steam", cfg->index_steam);
    cJSON_AddBoolToObject(root, "index_program_files", cfg->index_program_files);
    cJSON_AddBoolToObject(root, "index_system_shortcuts", cfg->index_system_shortcuts);
    cJSON_AddBoolToObject(root, "show_popular", cfg->show_popular);
    cJSON_AddNumberToObject(root, "max_results", cfg->max_results);
    cJSON_AddBoolToObject(root, "sound_effects", cfg->sound_effects);
    cJSON_AddStringToObject(root, "index_frequency",
                            config_frequency_key(cfg->index_frequency));
    cJSON_AddStringToObject(root, "color_theme",
                            theme_color_key(cfg->color_theme));
    cJSON_AddStringToObject(root, "shape_theme",
                            theme_shape_key(cfg->shape_theme));

    cJSON *dirs = cJSON_AddArrayToObject(root, "indexed_directories");
    for (int i = 0; i < cfg->indexed_dir_count; i++) {
        char *u = utf8_from_wide(cfg->indexed_directories[i]);
        if (u) { cJSON_AddItemToArray(dirs, cJSON_CreateString(u)); free(u); }
    }

    cJSON_AddBoolToObject(root, "index_files", cfg->index_files);
    save_path_list(root, "file_roots", cfg->file_roots[0], cfg->file_root_count);
    save_path_list(root, "file_excludes", cfg->file_excludes[0], cfg->file_exclude_count);
    cJSON_AddBoolToObject(root, "content_search", cfg->content_search);
    cJSON_AddBoolToObject(root, "content_mixed", cfg->content_mixed);
    save_path_list(root, "content_roots", cfg->content_roots[0], cfg->content_root_count);
    cJSON_AddNumberToObject(root, "content_preview_before", cfg->content_preview_before);
    cJSON_AddNumberToObject(root, "content_preview_after", cfg->content_preview_after);
    cJSON_AddBoolToObject(root, "file_include_hidden", cfg->file_include_hidden);
    cJSON_AddBoolToObject(root, "use_everything", cfg->use_everything);

    return json_write_file(root, path, true);
}

bool config_load(FrenConfig *cfg)
{
    config_defaults(cfg);

    wchar_t path[MAX_PATH];
    if (!config_get_path(path, MAX_PATH)) return false;

    cJSON *root = json_read_file(path);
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

    item = cJSON_GetObjectItem(root, "max_results");
    if (cJSON_IsNumber(item)) {
        int v = item->valueint;
        cfg->max_results = v < SHOWN_RESULTS_MIN ? SHOWN_RESULTS_MIN
                         : v > SHOWN_RESULTS_MAX ? SHOWN_RESULTS_MAX : v;
    }

    item = cJSON_GetObjectItem(root, "sound_effects");
    if (cJSON_IsBool(item)) cfg->sound_effects = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "index_frequency");
    if (cJSON_IsString(item))
        cfg->index_frequency = config_frequency_from_key(item->valuestring);
    if (cfg->index_frequency < FREQ_EVERY_HOUR)   /* shorter ones are no longer offered */
        cfg->index_frequency = FREQ_EVERY_HOUR;

    item = cJSON_GetObjectItem(root, "color_theme");
    if (cJSON_IsString(item))
        cfg->color_theme = theme_color_from_key(item->valuestring);

    item = cJSON_GetObjectItem(root, "shape_theme");
    if (cJSON_IsString(item))
        cfg->shape_theme = theme_shape_from_key(item->valuestring);

    cJSON *dirs = cJSON_GetObjectItem(root, "indexed_directories");
    if (cJSON_IsArray(dirs)) {
        /* Only keep non-empty strings: an empty slot would be scanned as
           "\*", i.e. the root of the current drive. */
        int count = 0;
        cJSON *d;
        cJSON_ArrayForEach(d, dirs) {
            if (count >= MAX_INDEXED_DIRS) break;
            if (!cJSON_IsString(d) || !d->valuestring[0]) continue;
            wchar_t *slot = cfg->indexed_directories[count];
            if (wide_from_utf8_exact(d->valuestring, slot, MAX_PATH) && slot[0])
                count++;
        }
        cfg->indexed_dir_count = count;
    }

    item = cJSON_GetObjectItem(root, "index_files");
    if (cJSON_IsBool(item)) cfg->index_files = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "file_include_hidden");
    if (cJSON_IsBool(item)) cfg->file_include_hidden = cJSON_IsTrue(item);

    item = cJSON_GetObjectItem(root, "use_everything");
    if (cJSON_IsBool(item)) cfg->use_everything = cJSON_IsTrue(item);

    int n = load_path_list(root, "file_roots", cfg->file_roots[0], MAX_FILE_ROOTS);
    if (n >= 0) cfg->file_root_count = n;
    n = load_path_list(root, "file_excludes", cfg->file_excludes[0], MAX_FILE_EXCLUDES);
    if (n >= 0) cfg->file_exclude_count = n;

    item = cJSON_GetObjectItem(root, "content_search");
    if (cJSON_IsBool(item)) cfg->content_search = cJSON_IsTrue(item);
    item = cJSON_GetObjectItem(root, "content_mixed");
    if (cJSON_IsBool(item)) cfg->content_mixed = cJSON_IsTrue(item);
    n = load_path_list(root, "content_roots", cfg->content_roots[0], MAX_CONTENT_ROOTS);
    if (n >= 0) cfg->content_root_count = n;   /* no key: the default folders */
    cfg->content_preview_before = preview_chars(root, "content_preview_before", PREVIEW_BEFORE_DEFAULT);
    cfg->content_preview_after = preview_chars(root, "content_preview_after", PREVIEW_AFTER_DEFAULT);

    cJSON_Delete(root);
    return true;
}
