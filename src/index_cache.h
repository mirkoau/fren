#ifndef FREN_INDEX_CACHE_H
#define FREN_INDEX_CACHE_H

#include "indexer.h"   /* Index, IndexEntry, MAX_INDEX_ENTRIES */
#include <stdbool.h>

/* Persist the launcher Index to %APPDATA%\fren\index.json so the next cold
   start has full search results immediately, before the background rebuild
   finishes. Icons are NOT persisted (HICONs aren't serializable); loaded
   entries get icon == NULL and are rehydrated lazily by the UI. Owned by the
   indexer thread; not thread-safe. */

/* Load index.json into *idx (resets idx->count first, sets every icon NULL).
   Returns true iff a valid snapshot with >= 1 entry was loaded. Fail-soft:
   missing / corrupt / version-mismatch leaves idx->count == 0 and returns
   false. */
bool index_cache_load(Index *idx);
bool index_cache_load_from(Index *idx, const wchar_t *json_path);

/* Serialize *idx to index.json (creating %APPDATA%\fren if needed). Silent on
   failure — a failed write must never break the launcher. */
void index_cache_save(const Index *idx);
void index_cache_save_to(const Index *idx, const wchar_t *json_path);

#endif
