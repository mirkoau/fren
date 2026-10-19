#include "json_io.h"
#include "file_util.h"
#include "strconv.h"

#include <stdlib.h>
#include <string.h>

cJSON *json_read_file(const wchar_t *path)
{
    char *buf = file_read_all(path, NULL);
    if (!buf) return NULL;
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    return root;
}

bool json_write_file(cJSON *root, const wchar_t *path, bool pretty)
{
    if (!root) return false;
    char *json_str = pretty ? cJSON_Print(root) : cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return false;

    bool ok = file_write_atomic(path, json_str, strlen(json_str));
    free(json_str);
    return ok;
}

void json_add_wstring(cJSON *obj, const char *key, const wchar_t *w)
{
    char *u = utf8_from_wide(w);
    if (u) { cJSON_AddStringToObject(obj, key, u); free(u); }
}

bool json_get_wstring(const cJSON *obj, const char *key, wchar_t *out, int cch)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsString(item)) return false;
    wide_from_utf8_buf(item->valuestring, out, cch);
    return true;
}
