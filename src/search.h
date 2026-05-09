#ifndef SEARCH_H
#define SEARCH_H

#include <windows.h>

#define INDEX_TYPE_APP     0
#define INDEX_TYPE_FILE    1
#define INDEX_TYPE_BUILTIN 2

#define MAX_RESULTS 6

typedef struct IndexEntry {
    wchar_t name[260];
    wchar_t path[MAX_PATH];
    wchar_t company[128];
    wchar_t description[256];
    int type;
    HICON icon;
} IndexEntry;

typedef struct {
    int index;
    int score;
    int base_score;
} SearchResult;

/* Forward declare usage data (defined in usage.h) */
typedef struct UsageData UsageData;

/* Forward declare query memory (defined in query_memory.h) */
typedef struct QueryMemory QueryMemory;
typedef struct AliasData   AliasData;

/* Damerau-Levenshtein edit distance (case-insensitive), capped at max_dist */
int edit_distance(const wchar_t *a, int alen, const wchar_t *b, int blen, int max_dist);

/* Score a query against a name only (backward compat for tests) */
int search_score(const wchar_t *query, const wchar_t *name);

/* Score a query against a full index entry (name + metadata) */
int search_score_full(const wchar_t *query, const IndexEntry *entry);

/* Search with usage boost and optional query-conditioned pin memory.
 * `usage`, `query_memory`, and `aliases` may be NULL. */
int search_query(const wchar_t *query,
                 const IndexEntry *entries, int entry_count,
                 const UsageData *usage,
                 const QueryMemory *query_memory,
                 const AliasData *aliases,
                 SearchResult *results);

/* Depth penalty applied inside search_query before the usage multiplier.
   Returns 0 for depths 0–3, else (depth - 3) * 15. Depth = count of '\' in path. */
int path_depth_penalty(const wchar_t *path);

#endif
