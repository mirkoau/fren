#ifndef FREN_INDEX_CACHE_H
#define FREN_INDEX_CACHE_H

#include "indexer.h"   /* Index, IndexEntry, MAX_INDEX_ENTRIES */
#include <stdbool.h>

/* Persist the launcher Index to %APPDATA%\fren\index.bin so the next cold
   start has full search results immediately, before the background rebuild
   finishes. No icon data is stored (the UI extracts icons lazily from path /
   icon_src). Owned by the indexer thread; not thread-safe.

   Binary format (little-endian): "FRNI", u32 version, u32 count, u64 FNV-1a
   content hash of the record bytes, then `count` records of
   { u8 type, u8 source, u16 name_len, path_len, company_len, desc_len,
     icon_src_len } followed by those UTF-16 strings (no NUL). */

/* Load index.bin into *idx (resets idx->count first and finalizes the derived
   search data). Returns true iff a valid snapshot with >= 1 entry was loaded.
   Fail-soft: missing / corrupt / version-mismatch / out-of-range lengths /
   bad hash leaves idx->count == 0 and returns false. If index.bin is absent
   but a legacy index.json exists, that is loaded once instead (the next save
   writes index.bin and deletes the JSON). */
bool index_cache_load(Index *idx);
bool index_cache_load_from(Index *idx, const wchar_t *bin_path);

/* The pure halves of the above (no I/O): serialize returns a heap buffer (caller
   frees) or NULL on OOM; load_buffer returns true iff the image is well-formed (it
   may hold 0 entries), else leaves idx->count == 0. */
unsigned char *index_cache_serialize(const Index *idx, size_t *len_out);
bool index_cache_load_buffer(Index *idx, const unsigned char *data, size_t len);

/* Legacy JSON snapshot loader (versions 1-2), used for the one-time migration. */
bool index_cache_load_json_from(Index *idx, const wchar_t *json_path);

/* Serialize *idx to index.bin (creating %APPDATA%\fren if needed). Silent on
   failure — a failed write must never break the launcher. Skips the write when
   the content hash equals that of the last snapshot saved/loaded at this path
   and the file still exists. save_to returns true iff the file was written. */
void index_cache_save(const Index *idx);
bool index_cache_save_to(const Index *idx, const wchar_t *bin_path);

#endif
