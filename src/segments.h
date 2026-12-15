#ifndef FREN_SEGMENTS_H
#define FREN_SEGMENTS_H

#include "indexer.h"   /* Index, IndexEntry, MAX_INDEX_ENTRIES */
#include <stdbool.h>

/* One scan source = one segment, so a single source can be rescanned without
 * touching the others. Enum order IS the source priority: on a duplicate
 * (same launch path, or same app display name) the earlier source wins. */
typedef enum {
    SRC_START_MENU,
    SRC_INDEXED_DIRS,
    SRC_STEAM,
    SRC_UWP,
    SRC_APP_PATHS,        /* filled by app_paths.c (task 1.4); empty until then */
    SRC_UNINSTALL,
    SRC_PROGRAM_FILES,
    SRC_SYSTEM_SHORTCUTS,
    SRC_COUNT
} ScanSource;

/* Growable array of entries produced by one scanner. Scanners dedupe within
 * their own source only (own DedupSet); merge_segments dedupes across sources. */
typedef struct {
    IndexEntry *entries;
    int         count;
    int         cap;
} Segment;

void segment_init(Segment *s);
void segment_clear(Segment *s);   /* count = 0, keeps the allocation */
void segment_free(Segment *s);

/* Appends a zeroed entry and returns it, or NULL when the segment already
 * holds MAX_INDEX_ENTRIES or allocation fails. The pointer is valid until the
 * next push. */
IndexEntry *segment_push(Segment *s);

/* Builds a fresh heap Index (caller frees) from the segments in priority order:
 * apps dedupe by path+display name, files by path alone, first source wins;
 * the result is capped at MAX_INDEX_ENTRIES and finalized (keys, path map).
 * Pure CPU - never does I/O. Returns NULL on allocation failure. */
Index *merge_segments(const Segment segs[SRC_COUNT]);

#endif
