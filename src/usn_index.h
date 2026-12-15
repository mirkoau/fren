#ifndef FREN_USN_INDEX_H
#define FREN_USN_INDEX_H

#include <stdint.h>
#include <stdbool.h>
#include "file_store.h"
#include "usn_parse.h"

/* One NTFS volume's file index keyed by file reference number (FRN): a FileStore plus a
 * parallel FRN-per-record array and an FRN -> record hash. Pure data structure (no I/O)
 * so the service's logic can be unit-tested with synthetic USN records. Not thread-safe:
 * the service guards it with a lock. */

typedef struct UsnPending {
    uint64_t frn, parent;
    uint32_t attrs;
    uint32_t name_off;
    uint16_t name_len;
} UsnPending;

typedef struct UsnIndex {
    FileStore fs;
    uint64_t *frns;   uint32_t frns_cap;          /* FRN of fs.recs[i] */
    uint32_t *fm;     uint32_t fm_cap, fm_used;   /* frn -> rec+1, open addressed */
    uint32_t  root_rec;
    bool      needs_reenum;                       /* an event couldn't be applied: re-enumerate */

    /* enumeration scratch (records arrive in MFT order, parents may come after children) */
    UsnPending *pend;  uint32_t pend_n, pend_cap;
    wchar_t    *pend_names;  uint32_t pn_len, pn_cap;
} UsnIndex;

typedef enum UsnApplyResult {
    USN_APPLY_IGNORED,       /* nothing to do (already known, rename-old half, unknown delete) */
    USN_APPLY_ADDED,
    USN_APPLY_REMOVED,
    USN_APPLY_RENAMED,
    USN_APPLY_REENUM         /* can't be applied incrementally; ix->needs_reenum is set */
} UsnApplyResult;

void usn_index_init(UsnIndex *ix);
void usn_index_free(UsnIndex *ix);

/* Starts a fresh index for one volume: record 0 is the root directory (`root_name` such
 * as L"C:\\", `root_frn` the FRN of the root directory). Drops any previous contents. */
bool usn_index_begin(UsnIndex *ix, const wchar_t *root_name, uint64_t root_frn);

/* Feeds one record from FSCTL_ENUM_USN_DATA. Order doesn't matter. */
bool usn_index_enum_add(UsnIndex *ix, const UsnRec *r);

/* Builds the store from everything fed so far (parents before children; entries whose
 * parent is unknown or cyclic hang off the root) and frees the scratch. */
bool usn_index_enum_finish(UsnIndex *ix);

/* Applies one journal record (CREATE / DELETE / RENAME_NEW; RENAME_OLD alone is ignored). */
UsnApplyResult usn_index_apply(UsnIndex *ix, const UsnRec *r);

/* Live record for an FRN, or FS_NONE. */
uint32_t usn_index_find(const UsnIndex *ix, uint64_t frn);

/* Compacts the store when more than 25% is deleted and rebuilds the FRN map.
 * Callers must hold the write lock. Returns true if it compacted. */
bool usn_index_compact(UsnIndex *ix);

/* Moves src into dst (dst's old contents are freed). */
void usn_index_move(UsnIndex *dst, UsnIndex *src);

#endif
