#include "segments.h"
#include "dedup.h"
#include <stdlib.h>
#include <string.h>

#define SEGMENT_START_CAP 256

void segment_init(Segment *s)
{
    memset(s, 0, sizeof(*s));
}

void segment_clear(Segment *s)
{
    s->count = 0;
}

void segment_free(Segment *s)
{
    free(s->entries);
    memset(s, 0, sizeof(*s));
}

IndexEntry *segment_push(Segment *s)
{
    if (s->count >= MAX_INDEX_ENTRIES) return NULL;
    if (s->count == s->cap) {
        int ncap = s->cap ? s->cap * 2 : SEGMENT_START_CAP;
        if (ncap > MAX_INDEX_ENTRIES) ncap = MAX_INDEX_ENTRIES;
        IndexEntry *grown = (IndexEntry *)realloc(s->entries, (size_t)ncap * sizeof(IndexEntry));
        if (!grown) return NULL;
        s->entries = grown;
        s->cap = ncap;
    }
    IndexEntry *e = &s->entries[s->count++];
    memset(e, 0, sizeof(*e));
    return e;
}

Index *merge_segments(const Segment segs[SRC_COUNT])
{
    /* Index is tens of MB: heap only. */
    Index *ix = (Index *)calloc(1, sizeof(Index));
    DedupSet *dedup = dedup_create();
    if (!ix || !dedup) {
        free(ix);
        if (dedup) dedup_destroy(dedup);
        return NULL;
    }

    for (int src = 0; src < SRC_COUNT; src++) {
        const Segment *seg = &segs[src];
        for (int i = 0; i < seg->count && ix->count < MAX_INDEX_ENTRIES; i++) {
            const IndexEntry *e = &seg->entries[i];
            /* Apps collapse on display name across sources (the higher-priority
             * source wins); files keep path-only dedup so same-named files in
             * different dirs remain distinct. */
            bool keep = (e->type == INDEX_TYPE_APP)
                ? dedup_try_insert_named(dedup, e->path, e->name)
                : dedup_try_insert(dedup, e->path);
            if (!keep) continue;
            ix->entries[ix->count++] = *e;
        }
    }

    dedup_destroy(dedup);
    index_finalize(ix);
    return ix;
}
