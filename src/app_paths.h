#ifndef FREN_APP_PATHS_H
#define FREN_APP_PATHS_H

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>
#include "segments.h"

struct DedupSet;

/* Registry "App Paths" source: HKLM (64- and 32-bit views) and HKCU
 * SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\<exe>, whose default
 * value is the exe's full path. Finds launchable apps (browsers, Office, tools)
 * that have no Start Menu shortcut. Appends TRUSTED INDEX_TYPE_APP entries to
 * `seg` (name = PE FileDescription, else the key name without ".exe"). */
void app_paths_scan(Segment *seg, struct DedupSet *dedup);

/* Cleans a raw App Paths default value into a bare path: expands %VARS%, strips
 * surrounding quotes and anything after the closing quote (arguments). Returns
 * false for an empty/unusable value or a too-small buffer. Pure; no file check. */
bool app_paths_clean_value(const wchar_t *raw, wchar_t *out, size_t out_cap);

#endif
