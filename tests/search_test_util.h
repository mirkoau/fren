#ifndef FREN_SEARCH_TEST_UTIL_H
#define FREN_SEARCH_TEST_UTIL_H

#include <stdlib.h>
#include "search.h"

/* search_query for tests that hand-build a bare IndexEntry array: derives the
 * parallel SearchKey array on the fly. */
static inline int search_query_ek(const wchar_t *query,
                                  const IndexEntry *entries, int entry_count,
                                  const UsageData *usage,
                                  const QueryMemory *query_memory,
                                  const AliasData *aliases,
                                  const BlockList *blocklist,
                                  SearchResult *results)
{
    SearchKey *keys = (SearchKey *)calloc((size_t)entry_count + 1, sizeof(SearchKey));
    if (!keys) return 0;
    for (int i = 0; i < entry_count; i++) search_key_build(&entries[i], &keys[i]);
    int n = search_query(query, entries, keys, NULL, 0, entry_count, usage, query_memory,
                         aliases, blocklist, results);
    free(keys);
    return n;
}

#endif
