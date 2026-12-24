#ifndef SEARCH_H
#define SEARCH_H

#include <windows.h>
#include <stdint.h>
#include <stdbool.h>

#define INDEX_TYPE_APP     0
#define INDEX_TYPE_FILE    1
#define INDEX_TYPE_BUILTIN 2

#define MAX_RESULTS 20   /* most apps, and most documents, in the list */

/* Upper bound on index size; MAX_INDEX_ENTRIES must not exceed it
 * (static-asserted in indexer.h). */
#define SEARCH_MAX_CANDIDATES 16384

/* Word-boundary scoring tier. Shared because window.c gates the autocomplete
 * ghost on it: a top result must reach at least this tier (by base_score) for
 * its ghost text to be a trustworthy prefix completion. The rest of the tier
 * ladder is private to search.c. */
#define SCORE_WORD_BOUNDARY 800

/* Provenance of an index entry. The four "declared launchable" scanners
 * (Start Menu, Steam, UWP, Uninstall registry) and user-configured indexed
 * dirs are TRUSTED; only the Program Files catch-all walk is SPECULATIVE.
 * TRUSTED == 0 so every zero-initialized construction site is trusted by
 * default and only program_files.c must opt into SPECULATIVE. */
typedef enum {
    ENTRY_SOURCE_TRUSTED     = 0,
    ENTRY_SOURCE_SPECULATIVE = 1,
} EntrySource;

typedef struct IndexEntry {
    wchar_t name[260];
    wchar_t path[MAX_PATH];
    wchar_t company[128];
    wchar_t description[256];
    /* Target exe base name for shortcuts ("Code" for Visual Studio Code); a
     * fallback match key scored at 3/4 of a name match. Empty when unset. */
    wchar_t alt_name[64];
    int type;
    EntrySource source;
    /* Optional override the UI extracts the icon from when it differs from
     * `path` (empty = use `path`). May be an `icon:<dll>,<idx>` or
     * ICON_SRC_WINDOWS_LOGO pseudo-path — see icon_util.h. */
    wchar_t icon_src[MAX_PATH];
} IndexEntry;

/* Per-entry folded strings and word structure, computed once at index time so
 * the per-keystroke scan never re-folds anything. Built by search_key_build
 * and stored in a parallel array (Index.keys). All strings are fold_char'd. */
#define SEARCH_KEY_MAX_WORDS 32

typedef struct SearchKey {
    wchar_t  name[260];
    wchar_t  company[128];
    wchar_t  description[256];
    wchar_t  alt_name[64];                      /* folded IndexEntry.alt_name */
    uint16_t name_len, company_len, description_len, alt_len;
    uint8_t  word_count;                        /* <= SEARCH_KEY_MAX_WORDS */
    uint16_t word_start[SEARCH_KEY_MAX_WORDS];  /* offsets into name (u16: names reach 259 chars) */
    wchar_t  initials[SEARCH_KEY_MAX_WORDS + 1];/* folded first char of each word, NUL-terminated */
    uint64_t char_mask;                         /* bloom of the name's folded chars: bit (c & 63) */
    uint64_t boundary_bits[5];
    uint64_t alt_boundary_bits;                 /* same, for alt_name (<= 63 chars) */                  /* bit i set = is_word_boundary(name, i), exact for any name length */
} SearchKey;

void search_key_build(const IndexEntry *e, SearchKey *out);

/* Rows that are not real index entries use a negative SearchResult.index. */
#define SETTINGS_SENTINEL  -1   /* built-in "fren Settings" row */
#define CALC_SENTINEL      -2   /* math-evaluator answer row, pinned on top */
#define FILE_SENTINEL      -3   /* file-tier row; data lives in the window's ResultTarget */
#define CONTENT_SENTINEL   -4   /* text match; ResultTarget.doc is its place in the window's content */

typedef struct {
    int index;
    int score;
    int base_score;
    bool pinned;   /* resolved from a query-memory pin (set by search_query) */
} SearchResult;

/* Forward declare usage data (defined in usage.h) */
typedef struct UsageData UsageData;

/* Forward declare query memory (defined in query_memory.h) */
typedef struct QueryMemory QueryMemory;
typedef struct AliasData   AliasData;

/* Forward declare blocklist (defined in blocklist.h) */
typedef struct BlockList   BlockList;

/* Damerau-Levenshtein edit distance (case-insensitive), capped at max_dist */
int edit_distance(const wchar_t *a, int alen, const wchar_t *b, int blen, int max_dist);

/* Score a query against a name only (backward compat for tests) */
int search_score(const wchar_t *query, const wchar_t *name);

/* Score a query against a full index entry (name + metadata) */
int search_score_full(const wchar_t *query, const IndexEntry *entry);

/* `keys` is parallel to `entries` (Index.keys). Search with usage boost and optional query-conditioned pin memory.
 * `usage`, `query_memory`, `aliases`, and `blocklist` may be NULL. Entries whose
 * path is in `blocklist` are skipped entirely (never scored, never pinned). */
int search_query(const wchar_t *query,
                 const IndexEntry *entries, const SearchKey *keys,
                 const int *path_slots, int path_size, int entry_count,
                 const UsageData *usage,
                 const QueryMemory *query_memory,
                 const AliasData *aliases,
                 const BlockList *blocklist,
                 SearchResult *results);

/* Open-addressed case-insensitive path -> entry map (slots hold index + 1,
 * 0 = empty). `slots` must have room for the pow2 size written to *size_out
 * (>= 2 * count, min 16). Built by index_finalize; search_query uses it to
 * resolve pins without a linear scan (NULL slots = linear fallback). */
int  pathmap_size(int count);   /* slots pathmap_build needs */
void pathmap_build(const IndexEntry *entries, int count, int *slots, int *size_out);

/* Depth penalty applied inside search_query before the usage multiplier.
   Returns 0 for depths 0–3, else (depth - 3) * 15. Depth = count of '\' in path. */
int path_depth_penalty(const wchar_t *path);

#endif
