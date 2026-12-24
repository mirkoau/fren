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

#define FS_NAME_MAX   1024               /* longest name (a root's is a path), in wchar_t */
#define FS_NAME_BYTES (3 * FS_NAME_MAX)  /* the same, stored */

/* Invariant: a record's parent index is always lower than its own (roots excepted),
 * so subtree walks and persistence validation are single forward passes. */
typedef struct FileRec {
    uint32_t parent;     /* index of parent dir record; FS_NONE for a root */
    uint32_t name_off;   /* byte offset into its part's name pool */
    uint16_t name_len;   /* bytes */
    uint16_t flags;
    uint32_t mask;       /* fs_char_mask of the folded name: lets a search skip the name itself */
} FileRec;               /* 16 bytes, also the on-disk form */

/* Two parts with one numbering. The base [0, base_count) is an immutable files.bin image,
 * normally a read-only file mapping: Windows reads its pages when a search needs them and can
 * drop them again. Everything added since is in the heap tail. Only base_dead says which base
 * records are gone. Names are stored once, original case, one to three bytes per UTF-16 unit
 * (surrogates separately, so any NTFS name survives), and folded when compared. */
typedef struct FileStore {
    const FileRec  *base;
    const uint8_t  *base_names;
    const uint32_t *base_map;  uint32_t base_map_cap;     /* (parent, folded name) -> rec+1 */
    uint8_t        *base_dead;                            /* one bit per record */
    uint32_t        base_count;
    void           *base_mem;  bool base_mapped;          /* what fs_free releases */

    FileRec  *recs;   uint32_t cap;                       /* tail: record i is recs[i - base_count] */
    uint8_t  *names;  uint32_t names_len, names_cap;
    uint32_t *map;    uint32_t map_cap, map_used;         /* tail only; built by the first lookup */

    uint32_t  count;                                      /* both parts */
    uint32_t  live;                                       /* count minus deleted */
    uint32_t  generation;                                 /* bumped when records are renumbered */
} FileStore;

void     fs_init(FileStore *fs);
void     fs_free(FileStore *fs);

/* Returns the new record index, or FS_NONE on bad args / OOM. */
uint32_t fs_add(FileStore *fs, uint32_t parent, const wchar_t *name, int len, uint16_t flags);

/* Releases growth slack in the tail (call once after a bulk build). */
void     fs_trim(FileStore *fs);

/* Marks one record deleted (idempotent). */
void     fs_mark_deleted(FileStore *fs, uint32_t rec);
/* Marks rec and every descendant deleted. O(count - rec). */
void     fs_mark_subtree_deleted(FileStore *fs, uint32_t rec);

/* Writes `root\a\b\name` (no extra separator after a root ending in '\').
 * Returns length, or -1 if it doesn't fit in cap (incl. terminator). */
int      fs_full_path(const FileStore *fs, uint32_t rec, wchar_t *out, int cap);

/* Case/accent-insensitive lookup of a live child; FS_NONE if absent. */
uint32_t fs_find_child(FileStore *fs, uint32_t parent, const wchar_t *name, int len);

bool     fs_needs_compact(const FileStore *fs);   /* deleted > 25% of count */
/* Rebuilds the store on the heap without its deleted records; renumbers and bumps
 * generation. Only for when files.bin can't be rewritten. Callers must hold the write lock. */
void     fs_compact(FileStore *fs);

/* Appends all of src (heap only, no base) into dst. src's roots get `new_root_parent` as
 * their parent (FS_NONE keeps them roots). Returns the dst index of src's rec 0, FS_NONE on
 * OOM. */
uint32_t fs_append_store(FileStore *dst, const FileStore *src, uint32_t new_root_parent);

/* Name -> stored bytes (out holds 3 * len) and back. Decoding never reads past n and writes
 * at most n characters, whatever the bytes are. */
int      fs_encode_name(const wchar_t *name, int len, uint8_t *out);
int      fs_decode_name(const uint8_t *b, int n, wchar_t *out);
int      fs_decode_folded(const uint8_t *b, int n, wchar_t *out);

/* One bit per letter, four for digits, one for other ASCII except '.', one for the rest: a
 * name can only contain a term if its mask has all the term's bits. Takes folded text. */
uint32_t fs_char_mask(const wchar_t *folded, int len);

/* The lookup table files.bin stores for its records: slots needed, and one insertion. */
uint32_t fs_map_size(uint32_t count);
void     fs_map_insert(uint32_t *map, uint32_t cap, uint32_t parent, const uint8_t *name, int name_len,
                       uint32_t rec);

static inline bool fs_deleted(const FileStore *fs, uint32_t rec)
{
    return rec < fs->base_count ? (fs->base_dead[rec >> 3] >> (rec & 7) & 1) != 0
                                : (fs->recs[rec - fs->base_count].flags & FILE_REC_DELETED) != 0;
}

/* The record itself. A base record's flags never say "deleted": see fs_flags. */
static inline const FileRec *fs_rec(const FileStore *fs, uint32_t rec)
{
    return rec < fs->base_count ? &fs->base[rec] : &fs->recs[rec - fs->base_count];
}

static inline uint16_t fs_flags(const FileStore *fs, uint32_t rec)
{
    return (uint16_t)(fs_rec(fs, rec)->flags | (fs_deleted(fs, rec) ? FILE_REC_DELETED : 0));
}

static inline const uint8_t *fs_name_bytes(const FileStore *fs, uint32_t rec)
{
    return (rec < fs->base_count ? fs->base_names : fs->names) + fs_rec(fs, rec)->name_off;
}

/* The name, cut to fit and terminated. Returns its length. */
int fs_name(const FileStore *fs, uint32_t rec, wchar_t *out, int cap);

#endif
