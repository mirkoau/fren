#ifndef FREN_FILE_STORE_H
#define FREN_FILE_STORE_H

#include <stdint.h>
#include <stdbool.h>
#include <wchar.h>

#define FILE_REC_DIR     0x0001
#define FILE_REC_DELETED 0x0002
#define FILE_REC_HIDDEN  0x0004
#define FILE_REC_SYSTEM  0x0008

#define FS_NONE UINT32_MAX   /* "no record" / parent of a root */

/* Invariant: a record's parent index is always lower than its own (roots excepted),
 * so subtree walks and persistence validation are single forward passes. */
typedef struct FileRec {
    uint32_t parent;     /* index of parent dir record; FS_NONE for a root */
    uint32_t name_off;   /* offset into name pool (wchar_t units) */
    uint16_t name_len;
    uint16_t flags;
    uint32_t ext_hash;   /* hash of the folded extension, 0 if none */
} FileRec;               /* 16 bytes */

typedef struct FileStore {
    FileRec  *recs;   uint32_t count, cap;
    wchar_t  *names;  uint32_t names_len, names_cap;   /* original-case, not NUL-terminated */
    wchar_t  *folded;                                  /* parallel pool, same offsets */
    uint32_t  live;                                    /* count minus deleted */
    uint32_t *map;    uint32_t map_cap, map_used;      /* (parent, folded name) -> rec+1 */
    uint32_t  generation;                              /* bumped by compact / re-crawl swaps */
} FileStore;

void     fs_init(FileStore *fs);
void     fs_free(FileStore *fs);

/* Returns the new record index, or FS_NONE on bad args / OOM. */
uint32_t fs_add(FileStore *fs, uint32_t parent, const wchar_t *name, int len, uint16_t flags);

/* Releases growth slack in recs/name pools (call once after a bulk build/swap). */
void     fs_trim(FileStore *fs);

/* Marks one record deleted (idempotent). */
void     fs_mark_deleted(FileStore *fs, uint32_t rec);
/* Marks rec and every descendant deleted. O(count - rec). */
void     fs_mark_subtree_deleted(FileStore *fs, uint32_t rec);

/* Renames/moves a live record in place (children keep pointing at it). new_parent must
 * be an existing record with a lower index than rec (the parent < child invariant);
 * returns false otherwise, leaving the record untouched. */
bool     fs_rename(FileStore *fs, uint32_t rec, uint32_t new_parent, const wchar_t *name, int len);

/* Writes `root\a\b\name` (no extra separator after a root ending in '\').
 * Returns length, or -1 if it doesn't fit in cap (incl. terminator). */
int      fs_full_path(const FileStore *fs, uint32_t rec, wchar_t *out, int cap);

/* Case/accent-insensitive lookup of a live child; FS_NONE if absent. */
uint32_t fs_find_child(const FileStore *fs, uint32_t parent, const wchar_t *name, int len);

bool     fs_needs_compact(const FileStore *fs);   /* deleted > 25% of count */
/* Drops deleted records and remaps ids; invalidates outstanding rec ids and bumps
 * generation. Callers must hold the write lock. */
void     fs_compact(FileStore *fs);

/* Appends all of src into dst. src's roots get `new_root_parent` as their parent
 * (FS_NONE keeps them roots). Returns the dst index of src's rec 0, FS_NONE on OOM. */
uint32_t fs_append_store(FileStore *dst, const FileStore *src, uint32_t new_root_parent);

/* Builds a store from raw arrays (persistence). Validates the structure;
 * returns false (fs left empty) if recs/names are inconsistent. */
bool     fs_init_from_raw(FileStore *fs, const FileRec *recs, uint32_t count,
                          const wchar_t *names, uint32_t names_len);

static inline const wchar_t *fs_name(const FileStore *fs, uint32_t rec)
{
    return fs->names + fs->recs[rec].name_off;
}

static inline const wchar_t *fs_folded_name(const FileStore *fs, uint32_t rec)
{
    return fs->folded + fs->recs[rec].name_off;
}

#endif
