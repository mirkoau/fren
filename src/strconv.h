#ifndef FREN_STRCONV_H
#define FREN_STRCONV_H

#include <stdbool.h>
#include <wchar.h>

/* Heap-allocated UTF-8 copy of `w` (caller frees), or NULL on failure. */
char *utf8_from_wide(const wchar_t *w);

/* Convert UTF-8 `s` into `out` (cch wide chars), truncating if it doesn't
 * fit (never splitting a surrogate pair). NULL or unconvertible input yields
 * an empty string. */
void wide_from_utf8_buf(const char *s, wchar_t *out, int cch);

/* Like wide_from_utf8_buf, but an over-long value is rejected rather than
 * truncated: `out` is left empty and false is returned. For values where a
 * cut-off copy would be wrong (alias keys/targets, directory paths). */
bool wide_from_utf8_exact(const char *s, wchar_t *out, int cch);

#endif
