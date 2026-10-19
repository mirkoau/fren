#ifndef FREN_QUERY_MEMORY_H
#define FREN_QUERY_MEMORY_H

#include <windows.h>
#include "usage.h"   /* MAX_LAUNCH_HISTORY */

#define MAX_QUERY_MEMORY_ENTRIES 4096
#define MAX_PIN_QUERY_LEN        256   /* matches MAX_QUERY_LEN in window.h */
#define MAX_QUERY_PINS           6     /* matches MAX_RESULTS in search.h */

typedef struct {
    wchar_t   query[MAX_PIN_QUERY_LEN];
    wchar_t   path[MAX_PATH];
    ULONGLONG timestamps[MAX_LAUNCH_HISTORY];
    int       count;
} QueryMemoryEntry;

typedef struct QueryMemory {
    QueryMemoryEntry entries[MAX_QUERY_MEMORY_ENTRIES];
    int              count;
    SRWLOCK          lock;
} QueryMemory;

typedef struct {
    const wchar_t *path;
    double         strength;
} QueryPin;

void query_memory_init(QueryMemory *qm);
void query_memory_load(QueryMemory *qm);
void query_memory_load_from(QueryMemory *qm, const wchar_t *json_path);
void query_memory_save(const QueryMemory *qm);

void query_memory_record(QueryMemory *qm, const wchar_t *query, const wchar_t *path);
void query_memory_record_at(QueryMemory *qm, const wchar_t *query,
                            const wchar_t *path, ULONGLONG now_unix);

/* Find pins whose recorded query has `query` as a case-insensitive prefix.
 * Records with no launch inside the frecency warm window are skipped (pins
 * lapse). For each distinct path, takes the max pin_strength across matching
 * records; when more than out_cap paths match, the strongest are kept.
 * Returns count written. Results are NOT sorted. */
int query_memory_lookup(const QueryMemory *qm,
                        const wchar_t *query,
                        ULONGLONG now_unix,
                        QueryPin *out, int out_cap);

#endif /* FREN_QUERY_MEMORY_H */
