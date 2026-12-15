#ifndef FREN_FOLD_H
#define FREN_FOLD_H

#include <wchar.h>

/* Lowercase + strip Latin-1 accents. Applied identically to query and candidate. */
wchar_t fold_char(wchar_t c);

/* Fold `len` chars of src into dst (dst may equal src). Does not terminate. */
void fold_chars(wchar_t *dst, const wchar_t *src, int len);

#endif
