#ifndef FREN_FILE_SEARCH_H
#define FREN_FILE_SEARCH_H

#include <windows.h>
#include <stdbool.h>
#include "file_store.h"

#define FILE_SEARCH_MIN_QUERY       2
#define FILE_SEARCH_MAX_K           256
#define FILE_SEARCH_ADJUST_TOP      200      /* frecency hook sees at most this many candidates */
#define FILE_SEARCH_MATCH_CAP       200000   /* max rec ids kept for incremental refine */
#define FILE_SEARCH_CHECK_INTERVAL  4096     /* records between staleness checks */

#define FILE_SCORE_EXACT        1000
#define FILE_SCORE_EXACT_NOEXT   950
#define FILE_SCORE_PREFIX        700
#define FILE_SCORE_WORD_START    500
#define FILE_SCORE_SUBSTRING     300
#define FILE_SCORE_PATH_ENDS     700   /* path term that ends exactly at the end of the path */
#define FILE_SCORE_PATH          500
#define FILE_SCORE_DIR_BONUS      50
#define FILE_SCORE_HIDDEN_PENALTY 100
#define FILE_SCORE_DEPTH_PENALTY    2  /* per ancestor, capped at FILE_SCORE_DEPTH_CAP */
#define FILE_SCORE_DEPTH_CAP       60
#define FILE_SCORE_SYSTEM_PCT      65  /* % of the score kept inside a system folder: an exact name
                                        * there ranks below a prefix match elsewhere */

typedef struct FileHit {
    uint32_t rec;
    int      score;
} FileHit;

/* Optional frecency hook: returns the adjusted score. Called only for the best
 * FILE_SEARCH_ADJUST_TOP candidates, so it may do a full-path lookup. */
typedef int (*FileScoreAdjustFn)(void *ctx, const FileStore *fs, uint32_t rec, int score);

/* Ids of every record that matched the last full scan, in scan order. */
typedef struct FileMatchList {
    uint32_t *ids;
    uint32_t  n, cap;
    bool      overflow;   /* more than FILE_SEARCH_MATCH_CAP matched: list unusable */
} FileMatchList;

typedef struct FileSearchOpts {
    FileScoreAdjustFn   adjust;        /* optional */
    void               *adjust_ctx;
    const volatile LONG *gen_ptr;      /* optional: abort (-1) when *gen_ptr != gen */
    LONG                gen;
    const FileMatchList *candidates;   /* optional: scan only these ids (refine) */
    FileMatchList      *matches_out;   /* optional: collect all matching ids */
    uint32_t            begin, end;    /* scan range for chunked/parallel use; 0,0 = all */
} FileSearchOpts;

/* Single-threaded pure search. Writes up to k (<= FILE_SEARCH_MAX_K) hits, best first
 * (score desc, then rec asc), returns the count, or -1 if aborted as stale. Queries
 * shorter than FILE_SEARCH_MIN_QUERY (trimmed) return 0. Caller holds the read lock. */
int file_search_run(const FileStore *fs, const wchar_t *query, FileHit *out, int k,
                    const FileSearchOpts *opts);

/* Applies the adjust hook to hits (re-sorts, truncates to k). file_search_run does
 * this itself; parallel callers merge chunk results (run with adjust = NULL and
 * k = FILE_SEARCH_ADJUST_TOP) and call it once. */
int file_search_adjust(const FileStore *fs, FileHit *hits, int n, int k,
                       FileScoreAdjustFn adjust, void *ctx);

/* Merges two best-first hit arrays into out (best-first, up to k). */
int file_search_merge(const FileHit *a, int na, const FileHit *b, int nb, FileHit *out, int k);

/* True if every record matching `prev` is guaranteed to be a superset of those
 * matching `next` (next extends prev without introducing a path term), so a refine
 * scan over prev's match list gives the same hits as a full scan. */
bool file_query_is_refinement(const wchar_t *prev, const wchar_t *next);

void file_match_list_free(FileMatchList *m);

#endif
