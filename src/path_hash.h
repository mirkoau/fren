#ifndef FREN_PATH_HASH_H
#define FREN_PATH_HASH_H

#include <wctype.h>

/* Case-insensitive FNV-1a of a path: the key for every path-keyed hash table
 * (blocklist set, index path map). Matches _wcsicmp equality for ASCII and the
 * towlower folding the rest of the app uses. */
static inline unsigned path_hash_i(const wchar_t *path)
{
    unsigned h = 2166136261u;
    for (; *path; path++) {
        h ^= (unsigned)towlower(*path);
        h *= 16777619u;
    }
    return h;
}

#endif
