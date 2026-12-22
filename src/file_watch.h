#ifndef FREN_FILE_WATCH_H
#define FREN_FILE_WATCH_H

#include <windows.h>
#include <stdbool.h>
#include "file_store.h"

/* Pure part: applies one change notification to the store. `action` is a
 * FILE_ACTION_* value, relpath is relative to the watched root record (backslash
 * separated). `flags` (FILE_REC_DIR / HIDDEN / SYSTEM) describe the new entry for
 * ADDED / RENAMED_NEW_NAME; the watcher thread gets them from GetFileAttributesW.
 * ADDED creates missing intermediate directories. REMOVED / RENAMED_OLD_NAME mark
 * the record and its whole subtree deleted. MODIFIED, paths through skipped
 * directories ($Recycle.Bin etc.) and unknown actions are ignored.
 * *rec_out (optional) receives the added/existing record for ADDED/RENAMED_NEW_NAME,
 * else FS_NONE - a renamed directory needs file_crawl_subtree() on it.
 * Returns true if the store changed. Caller holds the write lock. */
bool fs_apply_event(FileStore *fs, uint32_t root_rec, DWORD action, const wchar_t *relpath,
                    uint16_t flags, uint32_t *rec_out);

uint16_t file_watch_flags_from_attrs(DWORD attrs);

/* Thin ReadDirectoryChangesW wrapper (one overlapped, recursive watch per root). */
#define FILE_WATCH_BUF_BYTES (64 * 1024)
#define FILE_WATCH_OVERFLOW  (-2)
#define FILE_WATCH_ERROR     (-1)

typedef struct FileWatch {
    HANDLE     dir;
    HANDLE     event;
    OVERLAPPED ov;
    bool       pending;
    DWORD      filter;
    DWORD      buf[FILE_WATCH_BUF_BYTES / sizeof(DWORD)];   /* DWORD-aligned */
} FileWatch;

typedef void (*FileWatchCb)(void *ctx, DWORD action, const wchar_t *relpath);

/* `filter`: FILE_NOTIFY_CHANGE_* bits. */
bool file_watch_open(FileWatch *w, const wchar_t *root, DWORD filter);
#define FILE_WATCH_NAMES (FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME)
/* Waits up to timeout_ms for changes, delivering each through cb. Returns the number
 * of events (0 on timeout), FILE_WATCH_OVERFLOW when notifications were lost (caller
 * must re-crawl the root) or FILE_WATCH_ERROR. */
int  file_watch_wait(FileWatch *w, DWORD timeout_ms, FileWatchCb cb, void *ctx);
void file_watch_close(FileWatch *w);

#endif
