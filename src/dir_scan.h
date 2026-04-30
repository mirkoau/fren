#ifndef FREN_DIR_SCAN_H
#define FREN_DIR_SCAN_H

#include <windows.h>

typedef void (*dir_scan_cb)(const wchar_t *full_path, void *user);

/* Recursively walk `dir`, invoking `cb` for every regular file found.
 * `max_depth < 0` means unbounded. `max_depth == 0` means only the files
 * directly in `dir`. Filtering by extension belongs in the callback. */
void dir_scan_recursive(const wchar_t *dir, int max_depth,
                        dir_scan_cb cb, void *user);

#endif
