#ifndef FREN_FILE_UTIL_H
#define FREN_FILE_UTIL_H

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

/* Write `len` bytes to `path` via a sibling temp file + rename, so a crash or
 * kill mid-write leaves the previous file intact instead of a truncated one.
 * Returns false (and leaves `path` untouched) on any failure. */
bool file_write_atomic(const wchar_t *path, const char *data, size_t len);

/* Read a whole file into a NUL-terminated heap buffer (caller frees); the
 * byte count (excluding the terminator) goes to *out_len if non-NULL.
 * Returns NULL if the file is missing, empty, unreadable, or over 256 MB. */
char *file_read_all(const wchar_t *path, size_t *out_len);

/* Build %APPDATA%\fren\<name> into `out`, creating the fren directory if
 * it doesn't exist yet so callers can save straight to the result. */
bool file_data_path(const wchar_t *name, wchar_t *out, size_t cch);

/* Same for %LOCALAPPDATA%\fren\<name>: large, rebuildable files that shouldn't roam. */
bool file_local_data_path(const wchar_t *name, wchar_t *out, size_t cch);

#ifdef FREN_TESTS
/* Test builds only (not compiled into fren.exe): file_data_path and
 * file_local_data_path build <dir>\<name>,
 * and fails until this has been called. It never resolves %APPDATA% there, so tests
 * can't reach the user's real data. `dir` must exist. */
void file_data_set_dir(const wchar_t *dir);
#endif

#endif
