#ifndef FREN_UWP_APPS_H
#define FREN_UWP_APPS_H

#include <windows.h>
#include <stdbool.h>
#include "segments.h"

struct DedupSet;

/* Heuristic: a UWP parsing name contains '!' separating the
   package family name from the app id ("<PFN>!<AppId>"). */
bool uwp_is_parsing_name(const wchar_t *parsing_name);

/* Prepends "shell:AppsFolder\" to the parsing name, null-terminating
   within out_cap. Safe with out_cap small enough to truncate. */
void uwp_build_launch_uri(const wchar_t *parsing_name,
                          wchar_t *out, size_t out_cap);

/* Enumerates the shell AppsFolder namespace and appends UWP entries. */
void uwp_apps_scan(Segment *idx, struct DedupSet *dedup);

#endif
