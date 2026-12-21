#ifndef STEAM_H
#define STEAM_H

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include "segments.h"

struct DedupSet;

/* Return true if Steam is installed. Populates out_install_path with the
 * Steam installation directory (no trailing backslash) on success. */
bool steam_detect(wchar_t *out_install_path, size_t cap);

typedef struct {
    wchar_t path[MAX_PATH];
} SteamLibrary;

/* Pure: extracts the library folders (no trailing backslash, no duplicates) from the
 * text of a libraryfolders.vdf. Returns the count written to libs (<= max_libs). */
int steam_parse_library_folders(const char *buf, size_t size,
                                SteamLibrary *libs, int max_libs);

/* Pure: reads appid / name / installdir from the text of an appmanifest_*.acf.
 * Returns true iff a non-zero appid and a name were found (installdir may be ""). */
bool steam_parse_manifest(const char *buf, size_t size, unsigned *out_appid,
                          wchar_t *out_name, size_t name_cap,
                          wchar_t *out_installdir, size_t installdir_cap);

/* Writes up to `cap` Steam library folder paths (no trailing backslash) to out
 * and returns how many. Games live in <path>\steamapps. */
int steam_library_paths(const wchar_t *steam_install_path,
                        wchar_t (*out)[MAX_PATH], int cap);

/* Enumerate installed Steam games across all library folders and append them
 * to idx. Each entry gets an INDEX_TYPE_APP type with a steam://rungameid/<id>
 * launch URI and a 48-ish-pixel HICON (from librarycache, or a steam.exe
 * fallback). Safe no-op if steam_install_path is empty. The dedup set may
 * be NULL; if non-NULL, each game's launch URI is registered to prevent
 * later indexer sources from adding a duplicate for the same Steam game. */
void steam_scan_games(Segment *idx, const wchar_t *steam_install_path,
                      struct DedupSet *dedup);

#endif
