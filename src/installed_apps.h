#ifndef FREN_INSTALLED_APPS_H
#define FREN_INSTALLED_APPS_H

#include <windows.h>
#include <stdbool.h>
#include "segments.h"

struct DedupSet;

typedef struct {
    const wchar_t *display_name;
    const wchar_t *parent_key_name;
    const wchar_t *parent_display_name;
    const wchar_t *release_type;
    const wchar_t *uninstall_string;
    int system_component;
} UninstallEntry;

/* Pure: decides whether this Uninstall entry represents a launchable app. */
bool installed_apps_should_include(const UninstallEntry *e);

/* Pure: parses a DisplayIcon value (expands env vars, strips surrounding
   quotes, strips ",<index>" suffix, validates .exe extension) into
   `out_exe` (size out_cap wchars). Returns true iff out_exe looks like
   a real .exe path. */
bool installed_apps_parse_display_icon(const wchar_t *raw,
                                       wchar_t *out_exe, size_t out_cap);

/* Pure: true if the basename looks like an uninstaller/installer/updater/
   crash handler — never a valid launch target for an Uninstall row. */
bool installed_apps_is_junk_exe(const wchar_t *path);

/* Scans HKLM (64+32) and HKCU Uninstall hives and appends surviving
   entries to idx. */
void installed_apps_scan(Segment *idx, struct DedupSet *dedup);

#endif
