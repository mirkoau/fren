#ifndef FREN_CONTENT_RESULT_H
#define FREN_CONTENT_RESULT_H

#include <windows.h>
#include "content_match.h"
#include "extract.h"
#include "search.h"

/* A found document with everything needed to browse and preview it without the disk. */
typedef struct {
    wchar_t path[MAX_PATH], name[260];
    DocFormat format;
    DocText doc;
    ContentMatch *matches;      /* ascending, not overlapping */
    int  match_count, current;
    bool capped;                /* there are more matches */
    bool browsed;               /* the user has stepped through them */
} ContentDoc;

typedef struct {
    uint32_t gen;
    int  count;
    bool failed;
    ContentDoc docs[MAX_RESULTS];
} ContentResultSet;

void content_doc_free(ContentDoc *d);
void content_result_free(ContentResultSet *s);   /* and s itself */

int  content_browse(int current, int count, int steps);   /* wraps around */
void content_counter_text(const ContentDoc *d, wchar_t *out, size_t cch);   /* 17 matches; browsed: 3 / 17 */
void content_progress_text(int done, int total, wchar_t *out, size_t cch);
void content_number_text(int n, wchar_t out[16]);   /* 12,345 */
void content_stats_text(int indexed, int skipped, int64_t bytes, wchar_t *out, size_t cch);

#endif
