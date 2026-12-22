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
} MergedRow;

/* What the dedup rule compares: the launch path and icon source of an app row
 * (NULL/empty for sentinel rows). Parallel to the apps[] array. */
typedef struct MergeAppInfo {
    const wchar_t *path;
    const wchar_t *icon_src;
} MergeAppInfo;

#define FILE_EXACT_SCORE 950   /* file scores at/above this (exact name) outrank loose apps */

/* Interleaves the app tier and the file tier into at most max_rows (<= MAX_RESULTS) rows:
 *  1. pins, the calc row and apps with base_score >= SCORE_WORD_BOUNDARY first (input order);
 *  2. then file results scoring >= FILE_EXACT_SCORE;
 *  3. then the remaining apps and files by score (an app's base_score; apps win ties);
 *  4. a file whose path equals an app's path or icon_src (case-insensitive) is dropped.
 * `apps` are in rank order; `files` are best first. Returns the row count. */
int merge_results(const SearchResult *apps, const MergeAppInfo *app_info, int n_apps,
                  const FileResult *files, int n_files,
                  int max_rows, MergedRow *out);

/* Adds text matches (best first) to the n rows of merge_results: they fill the rows left
 * over; if there are none, the best one takes the last row unless keep[] says otherwise.
 * paths[i] is what row i opens (NULL for none); a file already listed isn't repeated.
 * Returns the new row count. */
int merge_content(MergedRow *rows, int n, const bool *keep, const wchar_t *const *paths,
                  const wchar_t *const *content_paths, int n_content, int max_rows);

/* Rule 5: where the highlight goes after a merge. `found_index` is the new position of
 * the previously highlighted item (-1 if it is gone). Until the user moves the
 * highlight (`touched`) it stays on the top row; afterwards it follows the item, or
 * keeps its index clamped to the new row count. */
int merge_selection_after(bool touched, int found_index, int old_selected, int n_rows);

#endif
