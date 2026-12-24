#ifndef INDEXER_H
#define INDEXER_H

#include <windows.h>
#include "search.h"
#include "config.h"

#define MAX_INDEX_ENTRIES 16384
_Static_assert(MAX_INDEX_ENTRIES <= SEARCH_MAX_CANDIDATES,
               "search_query must be able to rank every index entry");

/* Zero-initialised = empty. Each array is as long as this index needs, not the maximum. */
typedef struct {
    IndexEntry *entries;
    SearchKey  *keys;        /* parallel to entries; built by index_finalize */
    int *path_slots;         /* pathmap_build table, size path_size */
    int path_size;
    int count, cap;          /* entries used / allocated */
} Index;

/* Room for `cap` entries in total; new ones are zeroed. False on OOM, index unchanged. */
bool index_reserve(Index *ix, int cap);
void index_free(Index *ix);   /* the arrays and the heap Index itself; NULL is fine */

/* Derived data (search keys, path map) for entries [0, count). Call after a build and
 * after loading a snapshot, once the entries are complete (PE metadata filled).
 * Leaves the index empty if memory runs out. */
void index_finalize(Index *ix);

typedef struct {
    Index *index;   /* heap; never NULL after indexer_init */
    SRWLOCK lock;
    HANDLE thread;
    HANDLE wake_event;
    volatile BOOL running;
    /* Written by the UI thread (indexer_update_config), read by the indexer
     * thread at the start of each build — guarded by config_lock. */
    SRWLOCK config_lock;
    FrenConfig config;
    /* Posted notify_msg after each swap so the UI can drop entry positions
     * that now refer to a different index. Guarded by `lock`. */
    HWND notify_hwnd;
    UINT notify_msg;
} Indexer;

void indexer_init(Indexer *idx);
void indexer_start(Indexer *idx, const FrenConfig *cfg);
void indexer_reindex(Indexer *idx);
void indexer_update_config(Indexer *idx, const FrenConfig *cfg);
void indexer_set_notify(Indexer *idx, HWND hwnd, UINT msg);
void indexer_stop(Indexer *idx);
const Index *indexer_lock_read(Indexer *idx);
void indexer_unlock_read(Indexer *idx);

#endif
