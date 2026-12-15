#ifndef FREN_FILE_SEARCH_WORKER_H
#define FREN_FILE_SEARCH_WORKER_H

#include <windows.h>
#include <stdbool.h>
#include "file_result.h"

typedef struct UsageData UsageData;

/* Incremented per submit; scans compare it against the value they started with
 * and abort when a newer query has arrived. */
extern volatile LONG g_file_query_gen;

/* Starts the search thread plus a small scan pool (once). Results are posted to
 * `hwnd` as `msg` (wParam = gen, lParam = heap FileResultSet*, UI frees it). */
void file_search_worker_start(HWND hwnd, UINT msg, const UsageData *usage);
void file_search_worker_stop(void);

/* Latest submission wins; older unstarted ones are dropped and a running scan is
 * aborted. Queries shorter than FILE_SEARCH_MIN_QUERY post an empty set. */
void file_search_submit(const wchar_t *query, uint32_t gen);

/* Hidden/system files are always indexed; this only filters them at search time. */
void file_search_set_include_hidden(bool include);

/* Test hook: store size from which scans fan out to the pool. */
void file_search_worker_set_parallel_min(uint32_t records);

#endif
