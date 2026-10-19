#ifndef FREN_JSON_IO_H
#define FREN_JSON_IO_H

#include <windows.h>
#include <stdbool.h>
#include "cJSON.h"

/* Read and parse a JSON file; NULL if missing, unreadable, or malformed.
 * Caller cJSON_Delete()s the result. */
cJSON *json_read_file(const wchar_t *path);

/* Serialize `root` and write it atomically to `path`. Always consumes
 * (deletes) `root`. `pretty` selects indented output for hand-edited files. */
bool json_write_file(cJSON *root, const wchar_t *path, bool pretty);

/* Add `w` to `obj` under `key` as a UTF-8 string; skipped if conversion
 * fails (loaders treat a missing key as absent). */
void json_add_wstring(cJSON *obj, const char *key, const wchar_t *w);

/* Copy obj[key] into `out` if it is a string; returns false (leaving `out`
 * untouched) when the key is missing or not a string. */
bool json_get_wstring(const cJSON *obj, const char *key, wchar_t *out, int cch);

#endif
