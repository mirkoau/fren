#include "indexer.h"

void index_finalize(Index *ix)
{
    for (int i = 0; i < ix->count; i++)
        search_key_build(&ix->entries[i], &ix->keys[i]);
}
