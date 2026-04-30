#ifndef INDEXER_H
#define INDEXER_H

#include <windows.h>
#include "search.h"
#include "config.h"

#define MAX_INDEX_ENTRIES 16384

typedef struct {
    IndexEntry entries[MAX_INDEX_ENTRIES];
    int count;
} Index;

typedef struct {
    Index index;
    SRWLOCK lock;
    HANDLE thread;
    HANDLE wake_event;
    volatile BOOL running;
    FrenConfig config;
} Indexer;

void indexer_init(Indexer *idx);
void indexer_start(Indexer *idx, const FrenConfig *cfg);
void indexer_reindex(Indexer *idx);
void indexer_update_config(Indexer *idx, const FrenConfig *cfg);
void indexer_stop(Indexer *idx);
const Index *indexer_lock_read(Indexer *idx);
void indexer_unlock_read(Indexer *idx);

#endif
