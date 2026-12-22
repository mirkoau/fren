#ifndef FREN_CONTENT_SEARCH_H
#define FREN_CONTENT_SEARCH_H

#include <windows.h>
#include "content_result.h"

typedef struct UsageData UsageData;

/* The search thread of text search. Each answer is posted to `hwnd` as `msg` (wParam = gen,
 * lParam = heap ContentResultSet *, which the UI frees with content_result_free). */
void content_search_start(HWND hwnd, UINT msg, const UsageData *usage);
void content_search_stop(void);
/* The latest submission wins; an older one that is running is interrupted and never posted.
 * `rest` is the query without its '?'. Gives at most `limit` documents. */
void content_search_submit(const wchar_t *rest, uint32_t gen, int limit, int min_alnum);

#ifdef FREN_TESTS
void content_search_hold(HANDLE until);   /* queries wait for this event before they start */
#endif

#endif
