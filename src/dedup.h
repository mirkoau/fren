#ifndef FREN_DEDUP_H
#define FREN_DEDUP_H

#include <windows.h>
#include <stdbool.h>

/* Canonical-path hash set used by the indexer to avoid adding
   the same launch target from multiple sources. */
typedef struct DedupSet DedupSet;

DedupSet *dedup_create(void);
void      dedup_destroy(DedupSet *set);

/* Canonicalizes `path` (GetFullPathNameW, lowercase, trim trailing
   whitespace, strip ",<index>" suffix) then attempts to insert.
   Returns true if the path was newly inserted, false if it was
   already present. At capacity (>=75% full) returns true without
   storing — callers can still add their entry, dedup is best-effort. */
bool      dedup_try_insert(DedupSet *set, const wchar_t *path);

#endif
