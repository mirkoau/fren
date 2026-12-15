#ifndef FREN_FILE_INDEXER_H
#define FREN_FILE_INDEXER_H

#include <windows.h>
#include <stdbool.h>
#include "file_store.h"
#include "config.h"

#define FILE_INDEXER_MAX_ROOTS    8
#define FILE_INDEXER_MAX_EXCLUDES 32

typedef struct FileIndexerOpts {
    wchar_t roots[FILE_INDEXER_MAX_ROOTS][MAX_PATH];        /* root_count == 0: every fixed drive */
    int     root_count;
    wchar_t excludes[FILE_INDEXER_MAX_EXCLUDES][MAX_PATH];
    int     exclude_count;
    wchar_t state_path[MAX_PATH];   /* files.bin override (tests); empty = %APPDATA%\fren\files.bin */
} FileIndexerOpts;

/* Fills roots with the DRIVE_FIXED drives ("C:\"); returns the count. */
int file_indexer_fixed_drives(wchar_t roots[][MAX_PATH], int max);

/* Spawns the file_indexer thread: load files.bin -> start watchers -> background
 * re-crawl of every root -> save. Restart = stop + start. */
void file_indexer_start(const FileIndexerOpts *opts);
void file_indexer_stop(void);
/* Maps config.file_roots / file_excludes (empty roots = every fixed drive) and starts. */
void file_indexer_start_from_config(const FrenConfig *cfg);

/* Shared access to the store for searching. Never do I/O while holding it. *epoch_out
 * changes whenever the store is modified (events applied, crawl swapped in). */
const FileStore *file_indexer_lock_read(uint32_t *epoch_out);
void             file_indexer_unlock_read(void);

/* "Indexed N files": live records, plus the running crawl count for a root not yet indexed. */
uint32_t file_indexer_file_count(void);
bool     file_indexer_is_crawling(void);

#endif
