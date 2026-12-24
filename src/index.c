#include "indexer.h"
#include <stdlib.h>
#include <string.h>

bool index_reserve(Index *ix, int cap)
{
    if (cap <= ix->cap) return true;
    IndexEntry *e = (IndexEntry *)realloc(ix->entries, (size_t)cap * sizeof(IndexEntry));
    if (!e) return false;
    memset(e + ix->cap, 0, (size_t)(cap - ix->cap) * sizeof(IndexEntry));
    ix->entries = e;
    ix->cap = cap;
    return true;
}

void index_free(Index *ix)
{
    if (!ix) return;
    free(ix->entries);
    free(ix->keys);
    free(ix->path_slots);
    free(ix);
}

void index_finalize(Index *ix)
{
    free(ix->keys);
    free(ix->path_slots);
    ix->keys = NULL;
    ix->path_slots = NULL;
    ix->path_size = 0;
    if (ix->count == 0) return;

    ix->keys = (SearchKey *)malloc((size_t)ix->count * sizeof(SearchKey));
    ix->path_slots = (int *)malloc((size_t)pathmap_size(ix->count) * sizeof(int));
    if (!ix->keys || !ix->path_slots) { ix->count = 0; return; }
    for (int i = 0; i < ix->count; i++)
        search_key_build(&ix->entries[i], &ix->keys[i]);
    pathmap_build(ix->entries, ix->count, ix->path_slots, &ix->path_size);
}
