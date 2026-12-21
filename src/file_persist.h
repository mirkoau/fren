#ifndef FREN_FILE_PERSIST_H
#define FREN_FILE_PERSIST_H

#include <windows.h>
#include <stdbool.h>
#include "file_store.h"

#define FILE_ROOT_PATH_MAX 1024
#define FILE_PERSIST_MAX_ROOTS 64

typedef struct FileRootMeta {
    wchar_t  path[FILE_ROOT_PATH_MAX];   /* as stored in the root record, e.g. C:\ */
    uint32_t volume_serial;
    uint64_t last_crawl;                 /* FILETIME as 64-bit */
    uint32_t root_rec;                   /* index of the root record in the store */
} FileRootMeta;

typedef uint32_t (*FileSerialFn)(const wchar_t *root_path);

/* Volume serial of the volume holding root_path; 0 if unavailable. */
uint32_t file_persist_volume_serial(const wchar_t *root_path);

/* Writes files.bin atomically (temp file + replace). Deleted records (and roots whose
 * record is deleted) are dropped; root_rec values are remapped in the file. */
bool file_persist_save(const wchar_t *path, const FileStore *fs, const FileRootMeta *roots,
                       int n_roots);

/* Loads files.bin into fs (which must be uninitialised/empty) and the root list.
 * Fail-soft: any problem (missing, truncated, bad checksum, inconsistent) returns
 * false with an empty store and *n_roots == 0. A root whose current volume serial
 * (serial_fn, default file_persist_volume_serial) differs from the stored one has its
 * whole subtree discarded and is dropped from the list. */
bool file_persist_load(const wchar_t *path, FileStore *fs, FileRootMeta *roots, int max_roots,
                       int *n_roots, FileSerialFn serial_fn);

/* The parsing half of file_persist_load, over an in-memory image (8-byte aligned). */
bool file_persist_load_buffer(const uint8_t *buf, size_t len, FileStore *fs, FileRootMeta *roots,
                              int max_roots, int *n_roots, FileSerialFn serial_fn);

#endif
