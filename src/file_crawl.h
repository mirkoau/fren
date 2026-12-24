#ifndef FREN_FILE_CRAWL_H
#define FREN_FILE_CRAWL_H

#include <windows.h>
#include <stdbool.h>
#include "file_store.h"

typedef struct FileCrawlOpts {
    volatile LONG *cancel;        /* optional: nonzero aborts the crawl */
    volatile LONG *files_seen;    /* optional: progress counter (records added) */
    const wchar_t *const *exclude; /* optional: full directory paths to skip */
    int            n_exclude;
    int            threads;       /* 0 = min(4, cores) */
} FileCrawlOpts;

/* Crawls `root` (e.g. L"C:\\" or L"D:\\data") into store as a new root record
 * (name = normalized root, no \\?\ prefix). Per-top-level-dir jobs run on a thread
 * pool into private stores that are then appended. The caller owns locking: pass a
 * private/scratch store and swap it in. Returns false if the root can't be opened
 * or the crawl was cancelled (store may hold partial data - discard it). */
bool file_crawl_root(FileStore *store, const wchar_t *root, const FileCrawlOpts *opts,
                     uint32_t *root_rec_out);

/* Serially crawls the contents of an existing directory record whose absolute path
 * is dir_path (used to re-crawl a renamed directory). */
bool file_crawl_subtree(FileStore *store, uint32_t dir_rec, const wchar_t *dir_path,
                        const FileCrawlOpts *opts);

/* True for directory names that are never indexed ($Recycle.Bin, System Volume
 * Information, node_modules, Windows\WinSxS, Windows\Installer). parent_name may be NULL. */
bool file_crawl_skip_name(const wchar_t *name, const wchar_t *parent_name);
/* True if any part of a full path is node_modules. */
bool file_crawl_skip_path(const wchar_t *path);

#endif
