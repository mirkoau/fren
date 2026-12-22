#ifndef FREN_CONTENT_SCAN_H
#define FREN_CONTENT_SCAN_H

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include "config.h"

/* Which files text search reads: walks the chosen folders and applies the skip rules. */

typedef struct {
    const wchar_t (*roots)[MAX_PATH];      int root_count;      /* from content_collapse_roots */
    const wchar_t (*excludes)[MAX_PATH];   int exclude_count;
} ContentScope;

/* The configured folders, normalized, without duplicates and folders inside another. */
int  content_collapse_roots(const FrenConfig *cfg, wchar_t out[][MAX_PATH]);
bool content_path_under(const wchar_t *path, const wchar_t *folder);   /* or equal; any case */

bool content_file_wanted(const wchar_t *path, DWORD attrs, uint64_t size);
bool content_dir_wanted(const wchar_t *dir, DWORD attrs, const ContentScope *s);
/* Whether a walk would reach this file or folder; for change notifications. */
bool content_path_in_scope(const wchar_t *path, const ContentScope *s);

/* Calls cb for every wanted file below `dir`, whose own name isn't checked. False if a
 * folder couldn't be listed (the rest is still visited), cb returned false, or on cancel. */
bool content_scan(const wchar_t *dir, const ContentScope *s, volatile LONG *cancel,
                  bool (*cb)(void *ctx, const wchar_t *path, uint64_t size, int64_t mtime), void *ctx);

#endif
