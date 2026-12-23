#ifndef FREN_RESULT_MERGE_H
#define FREN_RESULT_MERGE_H

#include <stdbool.h>
#include "search.h"
#include "file_result.h"

typedef enum { MERGED_APP = 0, MERGED_FILE = 1, MERGED_CONTENT = 2 } MergedKind;

/* One output row: `src` indexes the apps[] or files[] array passed to merge_results. */
typedef struct MergedRow {
    MergedKind kind;
    int        src;
    bool       named;          /* MERGED_CONTENT: also found by its file name */
} MergedRow;

/* What the dedup rule compares: the launch path and icon source of an app row
 * (NULL/empty for sentinel rows). Parallel to the apps[] array. */
typedef struct MergeAppInfo {
    const wchar_t *path;
    const wchar_t *icon_src;
    bool is_file;              /* a plain file from an indexed folder: belongs with the files */
} MergeAppInfo;

#define MERGE_MAX      (MAX_RESULTS + FILE_RESULT_MAX)      /* rows of merge_results */
#define MERGE_ROWS_MAX (MERGE_MAX + MAX_RESULTS)            /* rows of merge_sections */

#define FILE_EXACT_SCORE 950   /* file scores at/above this (exact name) outrank loose apps */

/* Interleaves the app tier and the file tier into at most max_rows (<= MERGE_MAX) rows:
 *  1. pins, the calc row and apps with base_score >= SCORE_WORD_BOUNDARY first (input order);
 *  2. then file results scoring >= FILE_EXACT_SCORE;
 *  3. then the remaining apps and files by score (an app's base_score; apps win ties);
 *  4. a file whose path equals an app's path or icon_src (case-insensitive) is dropped.
 * `apps` are in rank order; `files` are best first. Returns the row count. */
int merge_results(const SearchResult *apps, const MergeAppInfo *app_info, int n_apps,
                  const FileResult *files, int n_files,
                  int max_rows, MergedRow *out);

typedef struct {
    int apps, files;    /* rows of each section */
    int best;           /* the row that ranks first over both */
} MergedSections;

/* The rows of the two sections of the list, apps first and then files, from the ranking of
 * merge_results. Files found by name and by their text (docs[], best first) take turns, so the
 * first few rows show both. A document that was also found by name keeps that place but shows
 * as a text match; one that is an app row isn't repeated. `out` holds MERGE_ROWS_MAX. */
MergedSections merge_sections(const SearchResult *apps, const MergeAppInfo *app_info, int n_apps,
                              const FileResult *files, int n_files,
                              const wchar_t *const *docs, int n_docs, MergedRow *out);

/* Rule 5: where the highlight goes after a merge. `found_index` is the new position of
 * the previously highlighted item (-1 if it is gone). Until the user moves the
 * highlight (`touched`) it is on the `best` row; afterwards it follows the item, or
 * keeps its index clamped to the new row count. */
int merge_selection_after(bool touched, int best, int found_index, int old_selected, int n_rows);

#endif
