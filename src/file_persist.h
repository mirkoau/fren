#ifndef FREN_FILE_PERSIST_H
#define FREN_FILE_PERSIST_H

#include <windows.h>
#include <stdbool.h>
#include "file_store.h"

#define FILE_ROOT_PATH_MAX FS_NAME_MAX
#define FILE_PERSIST_MAX_ROOTS 64

typedef struct FileRootMeta {
    wchar_t  path[FILE_ROOT_PATH_MAX];   /* as stored in the root record, e.g. C:\ */
    uint32_t volume_serial;
    uint64_t last_crawl;                 /* FILETIME as 64-bit */
    uint32_t root_rec;                   /* index of the root record in the store */
} FileRootMeta;

typedef uint32_t (*FileSerialFn)(const wchar_t *root_path);

/* Windows can't replace a file while it is mapped, so the image alternates between two
 * files, <path>.0 and <path>.1. A sequence number says which is newer. */
typedef struct FileImage {
    int      slot;   /* the file a loaded store is mapped from; -1 = none yet */
    uint64_t seq;
} FileImage;

/* Volume serial of the volume holding root_path; 0 if unavailable. */
uint32_t file_persist_volume_serial(const wchar_t *root_path);

/* The file name of a slot. */
void file_persist_slot_path(const wchar_t *path, int slot, wchar_t *out, int cap);

/* Writes fs without its deleted records to the slot `img` doesn't use and opens the result as
 * `out`, whose base it is; root_rec values and `img` are updated to match. Roots whose record
 * is deleted are left out (*n_roots shrinks). On failure nothing changes and `out` is empty.
 * The caller then frees fs and calls file_persist_drop_others. Reads fs without a lock: call
 * it on the only thread that changes the store. */
bool file_persist_rewrite(const wchar_t *path, const FileStore *fs, FileRootMeta *roots, int *n_roots,
                          FileImage *img, FileStore *out);

/* Deletes the image file that is not `img` (and the single file of older versions). */
void file_persist_drop_others(const wchar_t *path, const FileImage *img);

/* Opens the newest intact image into fs (which must be uninitialised/empty) and the root list.
 * Fail-soft: any problem (missing, truncated, bad checksum, inconsistent) returns false with
 * an empty store, *n_roots == 0 and img = none. A root whose current volume serial (serial_fn,
 * default file_persist_volume_serial) differs from the stored one has its whole subtree marked
 * deleted and is dropped from the list. */
bool file_persist_load(const wchar_t *path, FileStore *fs, FileRootMeta *roots, int max_roots,
                       int *n_roots, FileImage *img, FileSerialFn serial_fn);

/* The parsing half of file_persist_load, over an in-memory image (8-byte aligned). On success
 * the store refers to buf; it does not own it. */
bool file_persist_load_buffer(const uint8_t *buf, size_t len, FileStore *fs, FileRootMeta *roots,
                              int max_roots, int *n_roots, uint64_t *seq, FileSerialFn serial_fn);

/* The checksum a valid image ends with: covers the len bytes before it (a multiple of 8). */
uint64_t file_persist_checksum(const uint8_t *data, size_t len);

#endif
