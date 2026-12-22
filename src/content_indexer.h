#ifndef FREN_CONTENT_INDEXER_H
#define FREN_CONTENT_INDEXER_H

#include <windows.h>
#include <stdbool.h>
#include "config.h"
#include "content_db.h"

/* Keeps content.db in step with the chosen folders, on one background thread: scans them,
 * watches them, and has changed files read by the extraction worker. All functions are for
 * the UI thread unless noted. */

typedef enum { CI_OFF, CI_SCANNING, CI_INDEXING, CI_IDLE, CI_PAUSED } ContentState;

typedef struct {
    ContentState state;
    int  done, total;       /* files of the current batch */
    ContentStats stats;
    bool first_run;         /* there is no complete index yet */
    bool pdf_missing;       /* this Windows can't read PDFs */
} ContentStatus;

void content_indexer_start(const FrenConfig *cfg);
void content_indexer_stop(void);                            /* within about 2 s */
void content_indexer_status(ContentStatus *out);            /* any thread */
void content_indexer_rebuild(void);
bool content_indexer_delete_index(void);                    /* only while stopped */
/* False while the file's folder is unavailable, such as on an unplugged drive. Any thread. */
bool content_indexer_path_available(const wchar_t *path);
/* The file may have changed or gone: look soon. Any thread. */
void content_indexer_queue_check(const wchar_t *path);
bool content_indexer_db_path(wchar_t *out, size_t cch);

#ifdef FREN_TESTS
void content_indexer_set_timing(DWORD quiet_ms, DWORD max_ms, DWORD retry_ms);
int  content_indexer_extractions(void);
void content_indexer_lose_events(void);     /* pretend the next notifications overflowed */
#endif

#endif
